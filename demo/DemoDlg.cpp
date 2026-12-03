#include "pch.h"
#include "DemoDlg.h"

namespace {

const UINT_PTR kBeatTimer = 1;
const UINT kBeatMs = 30;
const DWORD kRefreshMs = 100;
const UINT kRunButton[SC_COUNT] = { IDC_FLOOD_RUN, IDC_SLOW_RUN, IDC_SENT_RUN, IDC_IDLE_RUN };

// CPU를 쓰면서 정해진 시간만큼 머문다. Sleep은 1ms 아래를 맞출 수 없다.
void SpinUs(LONG us)
{
    if (us <= 0) return;
    LARGE_INTEGER freq, start, now;
    ::QueryPerformanceFrequency(&freq);
    ::QueryPerformanceCounter(&start);
    LONGLONG target = start.QuadPart + freq.QuadPart * us / 1000000;
    do {
        ::QueryPerformanceCounter(&now);
    } while (now.QuadPart < target);
}

}  // namespace

BEGIN_MESSAGE_MAP(CDemoDlg, CDialog)
    ON_WM_CLOSE()
    ON_WM_DESTROY()
    ON_WM_TIMER()
    ON_MESSAGE(WM_DEMO_FLOOD, &CDemoDlg::OnFlood)
    ON_MESSAGE(WM_DEMO_SLOW, &CDemoDlg::OnSlow)
    ON_MESSAGE(WM_DEMO_SENT, &CDemoDlg::OnSent)
    ON_BN_CLICKED(IDC_FLOOD_RUN, &CDemoDlg::OnFloodRun)
    ON_BN_CLICKED(IDC_BURST_SEND, &CDemoDlg::OnBurstSend)
    ON_BN_CLICKED(IDC_SLOW_RUN, &CDemoDlg::OnSlowRun)
    ON_BN_CLICKED(IDC_SENT_RUN, &CDemoDlg::OnSentRun)
    ON_BN_CLICKED(IDC_IDLE_RUN, &CDemoDlg::OnIdleRun)
    ON_BN_CLICKED(IDC_STOP_ALL, &CDemoDlg::OnStopAll)
    ON_BN_CLICKED(IDC_RESET, &CDemoDlg::OnReset)
END_MESSAGE_MAP()

CDemoDlg::CDemoDlg()
    : m_duration(10), m_lastRefresh(0), m_lastBeat(0), m_beat(0), m_latWindowMax(0), m_latWindowAny(false),
      m_latShown(0), m_latMax(0), m_rateTick(0), m_ratePosted(0), m_rateProcessed(0), m_postRate(0.0),
      m_procRate(0.0), m_prevFail(0), m_failEpisode(false), m_failEpisodeStart(0), m_lastFailTick(0),
      m_drainLogged(false)
{
    for (int i = 0; i < SC_COUNT; i++) m_prevOn[i] = false;
}

BOOL CDemoDlg::OnInitDialog()
{
    CDialog::OnInitDialog();
    g_demo.hwnd = GetSafeHwnd();

    SetDlgItemInt(IDC_FLOOD_RATE, 3000, FALSE);
    SetDlgItemText(IDC_FLOOD_COST, L"1.0");
    SetDlgItemInt(IDC_BURST_COUNT, 15000, FALSE);
    SetDlgItemInt(IDC_SLOW_MS, 300, FALSE);
    SetDlgItemInt(IDC_SLOW_PERIOD, 500, FALSE);
    SetDlgItemInt(IDC_SENT_MS, 30, FALSE);
    SetDlgItemInt(IDC_SENT_PERIOD, 50, FALSE);
    SetDlgItemInt(IDC_IDLE_MS, 150, FALSE);
    SetDlgItemInt(IDC_DURATION, 10, FALSE);

    m_events.SubclassDlgItem(IDC_EVENTS, this);

    CRect rc;
    GetDlgItem(IDC_DASH_FRAME)->GetWindowRect(&rc);
    ScreenToClient(&rc);
    m_dash.CreateDash(this, rc, IDC_DASH);

    CString info;
    info.Format(L"PID %u · UI 스레드 %u · %d비트   —   mqm에서 이 창을 대상으로 연결한 뒤 시나리오를 시작하세요.",
                ::GetCurrentProcessId(), ::GetCurrentThreadId(), (int)(sizeof(void*) * 8));
    SetDlgItemText(IDC_PIDINFO, info);

    Log(L"준비됨. 폭주 중에는 버튼이 눌리지 않습니다 - ESC를 누르면 모두 정지합니다.");

    DWORD now = ::GetTickCount();
    m_lastBeat = m_lastRefresh = m_rateTick = now;
    SetTimer(kBeatTimer, kBeatMs, NULL);
    RefreshUi();
    return TRUE;
}

void CDemoDlg::PostNcDestroy()
{
    delete this;
}

void CDemoDlg::OnClose()
{
    DestroyWindow();
}

void CDemoDlg::OnDestroy()
{
    KillTimer(kBeatTimer);
    InterlockedExchange(&g_demo.quit, 1);
    CDialog::OnDestroy();
}

// ---------------------------------------------------------------------------------------------
// 메시지 처리기
// ---------------------------------------------------------------------------------------------
void CDemoDlg::NoteLatency(LPARAM postedTick)
{
    DWORD lat = ::GetTickCount() - (DWORD)postedTick;
    if (lat > 0x7FFFFFFF) lat = 0;
    if (lat > m_latWindowMax) m_latWindowMax = lat;
    if (lat > m_latMax) m_latMax = lat;
    m_latWindowAny = true;
}

LRESULT CDemoDlg::OnFlood(WPARAM, LPARAM lParam)
{
    NoteLatency(lParam);
    if (!g_demo.drain) SpinUs(g_demo.floodCostUs);
    InterlockedIncrement64(&g_demo.processed);
    MaybeRefresh();
    return 0;
}

LRESULT CDemoDlg::OnSlow(WPARAM, LPARAM lParam)
{
    NoteLatency(lParam);
    if (!g_demo.drain) {
        LONG ms = g_demo.slowMs;
        if (ms > 0) ::Sleep((DWORD)ms);
    }
    InterlockedIncrement64(&g_demo.slowDone);
    MaybeRefresh();
    return 0;
}

LRESULT CDemoDlg::OnSent(WPARAM, LPARAM)
{
    if (!g_demo.drain) {
        LONG ms = g_demo.sentMs;
        if (ms > 0) ::Sleep((DWORD)ms);
    }
    InterlockedIncrement64(&g_demo.sentDone);
    return 0;
}

void CDemoDlg::OnTimer(UINT_PTR nIDEvent)
{
    if (nIDEvent == kBeatTimer) {
        m_beat++;
        m_lastBeat = ::GetTickCount();
        MaybeRefresh();
        return;
    }
    CDialog::OnTimer(nIDEvent);
}

// ---------------------------------------------------------------------------------------------
// 시나리오 조작
// ---------------------------------------------------------------------------------------------
int CDemoDlg::ReadInt(UINT id, int lo, int hi)
{
    BOOL ok = FALSE;
    UINT raw = GetDlgItemInt(id, &ok, FALSE);
    int v = ok ? (raw > (UINT)hi ? hi : (int)raw) : lo;
    if (v < lo) v = lo;
    if (!ok || (UINT)v != raw) SetDlgItemInt(id, (UINT)v, FALSE);
    return v;
}

void CDemoDlg::ReadParams()
{
    InterlockedExchange(&g_demo.floodRate, ReadInt(IDC_FLOOD_RATE, 1, 200000));

    CString text;
    GetDlgItemText(IDC_FLOOD_COST, text);
    double ms = _wtof(text);
    if (ms < 0.0) ms = 0.0;
    if (ms > 1000.0) ms = 1000.0;
    InterlockedExchange(&g_demo.floodCostUs, (LONG)(ms * 1000.0 + 0.5));

    InterlockedExchange(&g_demo.slowMs, ReadInt(IDC_SLOW_MS, 1, 10000));
    InterlockedExchange(&g_demo.slowPeriodMs, ReadInt(IDC_SLOW_PERIOD, 10, 60000));
    InterlockedExchange(&g_demo.sentMs, ReadInt(IDC_SENT_MS, 1, 5000));
    InterlockedExchange(&g_demo.sentPeriodMs, ReadInt(IDC_SENT_PERIOD, 1, 60000));
    InterlockedExchange(&g_demo.idleMs, ReadInt(IDC_IDLE_MS, 1, 5000));
    m_duration = ReadInt(IDC_DURATION, 0, 3600);
}

void CDemoDlg::Toggle(Scenario sc)
{
    if (IsDlgButtonChecked(kRunButton[sc]) != BST_CHECKED) {
        DemoStop(sc, STOP_USER);  // 기록은 RefreshUi가 상태 변화를 보고 남긴다
        RefreshUi();
        return;
    }

    ReadParams();
    CString text, tail;
    switch (sc) {
    case SC_FLOOD: {
        LONG costUs = g_demo.floodCostUs;
        CString capacity(L"제한 없음");
        if (costUs > 0) capacity.Format(L"초당 최대 %s건", (LPCWSTR)CDashWnd::Comma(1000000 / costUs));
        text.Format(L"%s 시작 - 초당 %s건 보냄, 건당 %.3g ms 처리 (처리 능력: %s)", DemoScenarioName(sc),
                    (LPCWSTR)CDashWnd::Comma(g_demo.floodRate), costUs / 1000.0, (LPCWSTR)capacity);
        break;
    }
    case SC_SLOW:
        text.Format(L"%s 시작 - %d ms마다 한 건, 처리에 %d ms", DemoScenarioName(sc), (int)g_demo.slowPeriodMs,
                    (int)g_demo.slowMs);
        break;
    case SC_SENT:
        text.Format(L"%s 시작 - 다른 스레드가 %d ms마다 SendMessage, 처리에 %d ms", DemoScenarioName(sc),
                    (int)g_demo.sentPeriodMs, (int)g_demo.sentMs);
        break;
    default:
        text.Format(L"%s 시작 - 큐가 빌 때마다 OnIdle에서 %d ms 소비", DemoScenarioName(sc), (int)g_demo.idleMs);
        break;
    }
    if (m_duration > 0) tail.Format(L", %d초 뒤 자동 정지", m_duration);
    Log(text + tail);

    m_prevOn[sc] = true;
    SetDlgItemText(kRunButton[sc], L"정지");
    DemoStart(sc, m_duration);
}

void CDemoDlg::OnFloodRun() { Toggle(SC_FLOOD); }
void CDemoDlg::OnSlowRun() { Toggle(SC_SLOW); }
void CDemoDlg::OnSentRun() { Toggle(SC_SENT); }
void CDemoDlg::OnIdleRun() { Toggle(SC_IDLE); }

void CDemoDlg::OnBurstSend()
{
    ReadParams();
    int count = ReadInt(IDC_BURST_COUNT, 1, 1000000);
    InterlockedExchange(&g_demo.drain, 0);

    LONG64 ok = 0, fail = 0;
    for (int i = 0; i < count; i++) {
        if (DemoPostFlood()) ok++;
        else fail++;
    }
    CString text;
    text.Format(L"② 한꺼번에 %s건 보냄 → 성공 %s건, 실패 %s건", (LPCWSTR)CDashWnd::Comma(count),
                (LPCWSTR)CDashWnd::Comma(ok), (LPCWSTR)CDashWnd::Comma(fail));
    Log(text);
    RefreshUi();
}

void CDemoDlg::OnStopAll()
{
    DemoStopAll(STOP_USER);
    RefreshUi();
}

void CDemoDlg::OnReset()
{
    DemoResetCounters();
    m_latWindowMax = m_latShown = m_latMax = 0;
    m_latWindowAny = false;
    m_prevFail = 0;
    m_failEpisode = false;
    m_rateTick = ::GetTickCount();
    m_ratePosted = DemoRead(&g_demo.posted);
    m_rateProcessed = 0;
    m_postRate = m_procRate = 0.0;
    m_dash.ClearHistory();
    Log(L"집계 초기화");
    RefreshUi();
}

void CDemoDlg::RunScenario(LPCWSTR name)
{
    if (!name) return;
    bool mix = !_wcsicmp(name, L"mix");
    if (!_wcsicmp(name, L"burst")) {
        OnBurstSend();
        return;
    }
    if (mix || !_wcsicmp(name, L"flood")) { CheckDlgButton(IDC_FLOOD_RUN, BST_CHECKED); Toggle(SC_FLOOD); }
    if (mix || !_wcsicmp(name, L"slow")) { CheckDlgButton(IDC_SLOW_RUN, BST_CHECKED); Toggle(SC_SLOW); }
    if (mix || !_wcsicmp(name, L"sent")) { CheckDlgButton(IDC_SENT_RUN, BST_CHECKED); Toggle(SC_SENT); }
    if (!_wcsicmp(name, L"idle")) { CheckDlgButton(IDC_IDLE_RUN, BST_CHECKED); Toggle(SC_IDLE); }
}

// ---------------------------------------------------------------------------------------------
// 현황 갱신
// ---------------------------------------------------------------------------------------------
void CDemoDlg::Log(const CString& text)
{
    if (!m_events.GetSafeHwnd()) return;
    SYSTEMTIME st;
    ::GetLocalTime(&st);
    CString line;
    line.Format(L"[%02d:%02d:%02d] %s", st.wHour, st.wMinute, st.wSecond, (LPCWSTR)text);
    m_events.AddString(line);
    int count = m_events.GetCount();
    while (count > 500) {
        m_events.DeleteString(0);
        count--;
    }
    m_events.SetTopIndex(count - 1);
}

// 큐가 밀려 있으면 WM_TIMER와 WM_PAINT가 오지 않는다. 그래서 타이머뿐 아니라 메시지 처리기에서도
// 이 함수를 불러, 밀려 있는 동안에도 현황판이 갱신되게 한다.
void CDemoDlg::MaybeRefresh()
{
    if (::GetTickCount() - m_lastRefresh >= kRefreshMs) RefreshUi();
}

void CDemoDlg::RefreshUi()
{
    DWORD now = ::GetTickCount();
    DWORD elapsed = now - m_lastRefresh;
    m_lastRefresh = now;

    LONG64 posted = DemoRead(&g_demo.posted);
    LONG64 processed = DemoRead(&g_demo.processed);
    LONG64 fail = DemoRead(&g_demo.postFail);
    LONG64 backlog = posted - processed;
    if (backlog < 0) backlog = 0;

    // 초당 건수 (0.5초 단위)
    if (now - m_rateTick >= 500) {
        double sec = (now - m_rateTick) / 1000.0;
        m_postRate = (double)(posted - m_ratePosted) / sec;
        m_procRate = (double)(processed - m_rateProcessed) / sec;
        if (m_postRate < 0) m_postRate = 0;
        if (m_procRate < 0) m_procRate = 0;
        m_rateTick = now;
        m_ratePosted = posted;
        m_rateProcessed = processed;
    }

    // 대기 시간: 이번 구간에 처리한 메시지가 있으면 그중 최대, 없으면 큐가 비었을 때 0
    if (m_latWindowAny) m_latShown = m_latWindowMax;
    else if (backlog == 0) m_latShown = 0;
    m_latWindowMax = 0;
    m_latWindowAny = false;

    // PostMessage 실패 시작과 끝
    LONG64 failDelta = fail - m_prevFail;
    if (failDelta < 0) failDelta = 0;
    if (failDelta > 0) {
        if (!m_failEpisode) {
            m_failEpisode = true;
            m_failEpisodeStart = m_prevFail;
            DWORD err = (DWORD)g_demo.lastError;
            CString text;
            text.Format(L"PostMessage가 FALSE를 반환하기 시작 - GetLastError() = %u%s", err,
                        err == ERROR_NOT_ENOUGH_QUOTA ? L" (ERROR_NOT_ENOUGH_QUOTA, 큐 한도 초과)" : L"");
            Log(text);
        }
        m_lastFailTick = now;
    } else if (m_failEpisode && now - m_lastFailTick >= 1000) {
        m_failEpisode = false;
        CString text;
        text.Format(L"PostMessage 실패 멈춤 - 이번에 %s건이 큐에 들어가지 못하고 사라짐",
                    (LPCWSTR)CDashWnd::Comma(fail - m_failEpisodeStart));
        Log(text);
    }
    m_prevFail = fail;

    // 시나리오 상태 변화 (자동 정지와 ESC는 작업 스레드가 처리하므로 여기서 알아챈다)
    for (int i = 0; i < SC_COUNT; i++) {
        bool on = g_demo.on[i] != 0;
        if (on == m_prevOn[i]) continue;
        m_prevOn[i] = on;
        CheckDlgButton(kRunButton[i], on ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemText(kRunButton[i], on ? L"정지" : L"시작");
        if (!on) {
            const wchar_t* why = L"정지";
            if (g_demo.stopReason[i] == STOP_AUTO) why = L"자동 정지";
            else if (g_demo.stopReason[i] == STOP_ESC) why = L"ESC로 정지";
            CString text;
            if (i == SC_FLOOD && backlog > 0)
                text.Format(L"%s %s - 큐에 %s건 남음", DemoScenarioName((Scenario)i), why,
                            (LPCWSTR)CDashWnd::Comma(backlog));
            else
                text.Format(L"%s %s", DemoScenarioName((Scenario)i), why);
            Log(text);
        }
    }

    // 모두 정지 뒤 남은 메시지 비우기
    if (g_demo.drain) {
        if (backlog > 0) {
            if (!m_drainLogged) {
                m_drainLogged = true;
                CString text;
                text.Format(L"남은 %s건을 처리 시간 없이 비우는 중", (LPCWSTR)CDashWnd::Comma(backlog));
                Log(text);
            }
        } else {
            InterlockedExchange(&g_demo.drain, 0);
            if (m_drainLogged) Log(L"큐를 모두 비움");
            m_drainLogged = false;
        }
    }

    DashData d;
    ZeroMemory(&d, sizeof(d));
    d.posted = posted;
    d.processed = processed;
    d.fail = fail;
    d.backlog = backlog;
    d.postRate = m_postRate;
    d.procRate = m_procRate;
    d.latencyMs = m_latShown;
    d.maxLatencyMs = m_latMax;
    d.lastError = (DWORD)g_demo.lastError;
    d.timerGapMs = now - m_lastBeat;
    d.beat = m_beat;
    d.slowDone = DemoRead(&g_demo.slowDone);
    d.sentDone = DemoRead(&g_demo.sentDone);
    d.idleDone = DemoRead(&g_demo.idleDone);
    d.draining = g_demo.drain != 0 && backlog > 0;
    m_dash.SetData(d);

    DashSample s;
    s.backlog = backlog > 0x7FFFFFFF ? 0x7FFFFFFF : (LONG)backlog;
    s.latencyMs = m_latShown;
    s.fails = failDelta > 0x7FFFFFFF ? 0x7FFFFFFF : (LONG)failDelta;
    int repeat = (int)(elapsed / kRefreshMs);
    if (repeat < 1) repeat = 1;
    if (repeat > 100) repeat = 100;
    m_dash.Push(s, repeat);

    m_dash.RedrawNow();
    if (m_events.GetSafeHwnd()) m_events.UpdateWindow();
}
