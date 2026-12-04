#include "pch.h"
#include "DemoDlg.h"

namespace {

const UINT_PTR kRefreshTimer = 1;
const DWORD kRefreshMs = 100;
const UINT kRunButton[SC_COUNT] = { IDC_FLOOD_RUN, IDC_SLOW_RUN, IDC_SENT_RUN, IDC_IDLE_RUN, IDC_SELF_RUN };

}  // namespace

BEGIN_MESSAGE_MAP(CDemoDlg, CDialog)
    ON_WM_CLOSE()
    ON_WM_DESTROY()
    ON_WM_TIMER()
    ON_BN_CLICKED(IDC_FLOOD_RUN, &CDemoDlg::OnFloodRun)
    ON_BN_CLICKED(IDC_BURST_SEND, &CDemoDlg::OnBurstSend)
    ON_BN_CLICKED(IDC_SLOW_RUN, &CDemoDlg::OnSlowRun)
    ON_BN_CLICKED(IDC_SENT_RUN, &CDemoDlg::OnSentRun)
    ON_BN_CLICKED(IDC_IDLE_RUN, &CDemoDlg::OnIdleRun)
    ON_BN_CLICKED(IDC_SELF_RUN, &CDemoDlg::OnSelfRun)
    ON_BN_CLICKED(IDC_STOP_ALL, &CDemoDlg::OnStopAll)
    ON_BN_CLICKED(IDC_RESET, &CDemoDlg::OnReset)
END_MESSAGE_MAP()

CDemoDlg::CDemoDlg()
    : m_duration(10), m_selfCount(50), m_lastRefresh(0), m_latShown(0), m_rateTick(0), m_ratePosted(0),
      m_rateProcessed(0), m_postRate(0.0), m_procRate(0.0), m_prevFail(0), m_failEpisode(false),
      m_failEpisodeStart(0), m_lastFailTick(0), m_drainLogged(false)
{
    for (int i = 0; i < SC_COUNT; i++) m_prevOn[i] = false;
}

BOOL CDemoDlg::OnInitDialog()
{
    CDialog::OnInitDialog();

    SetDlgItemInt(IDC_FLOOD_RATE, 3000, FALSE);
    SetDlgItemText(IDC_FLOOD_COST, L"1.0");
    SetDlgItemInt(IDC_FLOOD_THREADS, 3, FALSE);
    SetDlgItemInt(IDC_FLOOD_KINDS, 3, FALSE);
    SetDlgItemInt(IDC_BURST_COUNT, 15000, FALSE);
    SetDlgItemInt(IDC_SLOW_MS, 300, FALSE);
    SetDlgItemInt(IDC_SLOW_PERIOD, 500, FALSE);
    for (int i = 0; i < SLOW_HOW_COUNT; i++) SendDlgItemMessage(IDC_SLOW_HOW, CB_ADDSTRING, 0, (LPARAM)DemoSlowHowName(i));
    SendDlgItemMessage(IDC_SLOW_HOW, CB_SETCURSEL, SLOW_SLEEP, 0);
    SetDlgItemInt(IDC_SENT_MS, 100, FALSE);
    SetDlgItemInt(IDC_SENT_PERIOD, 150, FALSE);
    SetDlgItemInt(IDC_IDLE_MS, 150, FALSE);
    SetDlgItemInt(IDC_SELF_COUNT, 50, FALSE);
    SetDlgItemInt(IDC_DURATION, 10, FALSE);

    m_events.SubclassDlgItem(IDC_EVENTS, this);

    CRect rc;
    GetDlgItem(IDC_DASH_FRAME)->GetWindowRect(&rc);
    ScreenToClient(&rc);
    m_dash.CreateDash(this, rc, IDC_DASH);
    return TRUE;
}

void CDemoDlg::OnTargetReady()
{
    CString info;
    info.Format(L"PID %u · 대상 스레드 %u · %d비트   —   mqm에서 「mqm 데모 - 대상 창」을 골라 연결하세요.",
                ::GetCurrentProcessId(), g_demo.targetTid, (int)(sizeof(void*) * 8));
    SetDlgItemText(IDC_PIDINFO, info);

    Log(L"준비됨. 메시지는 아래 「대상 창」으로 보냅니다.");
    Log(L"이 조작판은 다른 스레드라 대상 창이 멈춰도 계속 움직입니다.", true);

    DWORD now = ::GetTickCount();
    m_lastRefresh = m_rateTick = now;
    SetTimer(kRefreshTimer, kRefreshMs, NULL);
    RefreshUi();
}

void CDemoDlg::PostNcDestroy()
{
    delete this;
}

void CDemoDlg::OnCancel()
{
    DemoStopAll();
    RefreshUi();
}

void CDemoDlg::OnClose()
{
    DestroyWindow();
}

void CDemoDlg::OnDestroy()
{
    KillTimer(kRefreshTimer);
    DemoStopAll();
    CDialog::OnDestroy();
}

void CDemoDlg::OnTimer(UINT_PTR nIDEvent)
{
    if (nIDEvent == kRefreshTimer) {
        RefreshUi();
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
    InterlockedExchange(&g_demo.floodRate, ReadInt(IDC_FLOOD_RATE, 1, 500000));
    InterlockedExchange(&g_demo.floodThreads, ReadInt(IDC_FLOOD_THREADS, 1, DEMO_FLOOD_THREADS));
    InterlockedExchange(&g_demo.floodKinds, ReadInt(IDC_FLOOD_KINDS, 1, DEMO_FLOOD_KINDS));

    CString text;
    GetDlgItemText(IDC_FLOOD_COST, text);
    double ms = _wtof(text);
    if (ms < 0.0) ms = 0.0;
    if (ms > 1000.0) ms = 1000.0;
    InterlockedExchange(&g_demo.floodCostUs, (LONG)(ms * 1000.0 + 0.5));

    InterlockedExchange(&g_demo.slowMs, ReadInt(IDC_SLOW_MS, 1, 10000));
    InterlockedExchange(&g_demo.slowPeriodMs, ReadInt(IDC_SLOW_PERIOD, 10, 60000));
    {
        LRESULT how = SendDlgItemMessage(IDC_SLOW_HOW, CB_GETCURSEL, 0, 0);
        InterlockedExchange(&g_demo.slowHow, (how >= 0 && how < SLOW_HOW_COUNT) ? (LONG)how : SLOW_SLEEP);
    }
    InterlockedExchange(&g_demo.sentMs, ReadInt(IDC_SENT_MS, 1, 5000));
    InterlockedExchange(&g_demo.sentPeriodMs, ReadInt(IDC_SENT_PERIOD, 1, 60000));
    InterlockedExchange(&g_demo.idleMs, ReadInt(IDC_IDLE_MS, 1, 5000));
    m_selfCount = ReadInt(IDC_SELF_COUNT, 1, 5000);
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
    LONG costUs = g_demo.floodCostUs;
    CString capacity(L"처리 시간 0 → 보내는 대로 처리");
    if (costUs > 0)
        capacity.Format(L"건당 %.3g ms 처리 → 초당 %s건이 한계 (꺼내는 시간이 더해져 실제로는 조금 적음)", costUs / 1000.0,
                        (LPCWSTR)CDashWnd::Comma(1000000 / costUs));

    CString text, detail;
    switch (sc) {
    case SC_FLOOD: {
        int threads = (int)g_demo.floodThreads, kinds = (int)g_demo.floodKinds;
        text.Format(L"%s 시작 - 스레드 %d개가 초당 %s건 post, 메시지 %d종", DemoScenarioName(sc), threads,
                    (LPCWSTR)CDashWnd::Comma(g_demo.floodRate), kinds);
        Log(text);
        Log(capacity, true);
        if (costUs > 0) {
            // 부하 = 보내는 속도 x 건당 처리 시간. 100%면 UI 스레드가 쉴 틈이 없고, 넘으면 큐가 쌓인다.
            CString load;
            load.Format(L"부하 %.0f%% (속도 x 건당 처리 시간) - 100%%를 넘으면 큐가 계속 쌓입니다.",
                        (double)g_demo.floodRate * (double)costUs / 10000.0);
            Log(load, true);
        }
        if (threads > 1) {
            detail = L"스레드별 비율:";
            for (int i = 0; i < threads; i++) {
                CString one;
                one.Format(L" %d%%(WM_APP+%d)", (int)(DemoFloodShare(i, threads) * 100.0 + 0.5), 1 + i % kinds);
                detail += one;
            }
            Log(detail, true);
        }
        if (kinds >= 4) Log(L"WM_APP+4는 PostThreadMessage로 보냅니다 (창이 없는 스레드 메시지).", true);
        break;
    }
    case SC_SLOW:
        text.Format(L"%s 시작 - %d ms마다 한 건, 처리에 %d ms", DemoScenarioName(sc), (int)g_demo.slowPeriodMs,
                    (int)g_demo.slowMs);
        Log(text);
        text.Format(L"멈추는 방식: %s", DemoSlowHowName((int)g_demo.slowHow));
        Log(text, true);
        break;
    case SC_SENT:
        text.Format(L"%s 시작 - %d ms마다 SendMessage, 처리에 %d ms", DemoScenarioName(sc),
                    (int)g_demo.sentPeriodMs, (int)g_demo.sentMs);
        Log(text);
        break;
    case SC_IDLE:
        text.Format(L"%s 시작 - 큐가 빌 때마다 OnIdle에서 %d ms 소비", DemoScenarioName(sc), (int)g_demo.idleMs);
        Log(text);
        break;
    default:
        text.Format(L"%s 시작 - %d건이 처리될 때마다 자신에게 다시 post", DemoScenarioName(sc), m_selfCount);
        Log(text);
        Log(capacity, true);
        Log(L"밀린 수는 적지만 큐가 비지 않아 타이머와 그리기가 멈춥니다.", true);
        break;
    }
    if (m_duration > 0) {
        detail.Format(L"%d초 뒤 자동 정지", m_duration);
        Log(detail, true);
    }

    m_prevOn[sc] = true;
    SetDlgItemText(kRunButton[sc], L"정지");
    DemoStart(sc, m_duration);

    if (sc == SC_SELF) {
        // post는 대상 스레드가 직접 해야 하므로 SendMessage로 시작만 시킨다.
        DWORD_PTR result = 0;
        ::SendMessageTimeoutW(g_demo.hwndTarget, WM_DEMO_KICK, (WPARAM)m_selfCount, 0, SMTO_NORMAL, 3000, &result);
    }
}

void CDemoDlg::OnFloodRun() { Toggle(SC_FLOOD); }
void CDemoDlg::OnSlowRun() { Toggle(SC_SLOW); }
void CDemoDlg::OnSentRun() { Toggle(SC_SENT); }
void CDemoDlg::OnIdleRun() { Toggle(SC_IDLE); }
void CDemoDlg::OnSelfRun() { Toggle(SC_SELF); }

void CDemoDlg::OnBurstSend()
{
    ReadParams();
    int count = ReadInt(IDC_BURST_COUNT, 1, 1000000);
    InterlockedExchange(&g_demo.drain, 0);

    LONG64 ok = 0, fail = 0;
    for (int i = 0; i < count; i++) {
        if (DemoPostFlood(0)) ok++;
        else fail++;
    }
    CString text;
    text.Format(L"② 한꺼번에 %s건 post → 성공 %s건, 실패 %s건", (LPCWSTR)CDashWnd::Comma(count),
                (LPCWSTR)CDashWnd::Comma(ok), (LPCWSTR)CDashWnd::Comma(fail));
    Log(text);
    RefreshUi();
}

void CDemoDlg::OnStopAll()
{
    DemoStopAll();
    RefreshUi();
}

void CDemoDlg::OnReset()
{
    DemoResetCounters();
    m_latShown = 0;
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
    if (!_wcsicmp(name, L"self")) { CheckDlgButton(IDC_SELF_RUN, BST_CHECKED); Toggle(SC_SELF); }
    // ③을 멈추는 방식을 골라서 실행
    static const struct { LPCWSTR name; int how; } kHow[] = {
        { L"cpu", SLOW_CPU }, { L"lock", SLOW_CS }, { L"mutex", SLOW_MUTEX }, { L"event", SLOW_EVENT }, { L"sendwait", SLOW_SEND },
    };
    for (size_t i = 0; i < sizeof(kHow) / sizeof(kHow[0]); i++) {
        if (_wcsicmp(name, kHow[i].name)) continue;
        SendDlgItemMessage(IDC_SLOW_HOW, CB_SETCURSEL, (WPARAM)kHow[i].how, 0);
        CheckDlgButton(IDC_SLOW_RUN, BST_CHECKED);
        Toggle(SC_SLOW);
    }
}

// ---------------------------------------------------------------------------------------------
// 현황 갱신
// ---------------------------------------------------------------------------------------------
void CDemoDlg::Log(const CString& text, bool continued)
{
    if (!m_events.GetSafeHwnd()) return;
    CString line;
    if (continued) {
        line = L"                 " + text;
    } else {
        SYSTEMTIME st;
        ::GetLocalTime(&st);
        line.Format(L"[%02d:%02d:%02d] %s", st.wHour, st.wMinute, st.wSecond, (LPCWSTR)text);
    }
    m_events.AddString(line);
    int count = m_events.GetCount();
    while (count > 500) {
        m_events.DeleteString(0);
        count--;
    }
    m_events.SetTopIndex(count - 1);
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

    // 대기 시간: 지난 갱신 뒤로 처리한 메시지가 있으면 그중 최대, 없으면 큐가 비었을 때 0
    LONG latWindow = InterlockedExchange(&g_demo.latWindowMax, 0);
    if (InterlockedExchange(&g_demo.latWindowAny, 0)) m_latShown = (DWORD)latWindow;
    else if (backlog == 0) m_latShown = 0;

    // PostMessage 실패 시작과 끝
    LONG64 failDelta = fail - m_prevFail;
    if (failDelta < 0) failDelta = 0;
    if (failDelta > 0) {
        if (!m_failEpisode) {
            m_failEpisode = true;
            m_failEpisodeStart = m_prevFail;
            DWORD err = (DWORD)g_demo.lastError;
            Log(L"PostMessage가 FALSE를 반환하기 시작");
            CString text;
            text.Format(L"GetLastError() = %u%s", err,
                        err == ERROR_NOT_ENOUGH_QUOTA ? L" (ERROR_NOT_ENOUGH_QUOTA: 큐 한도 초과)" : L"");
            Log(text, true);
        }
        m_lastFailTick = now;
    } else if (m_failEpisode && now - m_lastFailTick >= 1000) {
        m_failEpisode = false;
        CString text;
        text.Format(L"PostMessage 실패 멈춤 - %s건이 큐에 들어가지 못하고 사라짐",
                    (LPCWSTR)CDashWnd::Comma(fail - m_failEpisodeStart));
        Log(text);
    }
    m_prevFail = fail;

    // 시나리오 상태 변화 (자동 정지는 작업 스레드가 처리하므로 여기서 알아챈다)
    for (int i = 0; i < SC_COUNT; i++) {
        bool on = g_demo.on[i] != 0;
        if (on == m_prevOn[i]) continue;
        m_prevOn[i] = on;
        CheckDlgButton(kRunButton[i], on ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemText(kRunButton[i], on ? L"정지" : L"시작");
        if (!on) {
            const wchar_t* why = g_demo.stopReason[i] == STOP_AUTO ? L"자동 정지" : L"정지";
            CString text;
            if ((i == SC_FLOOD || i == SC_SELF) && backlog > 0)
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
                text.Format(L"모두 정지 - 남은 %s건을 처리 시간 없이 비우는 중", (LPCWSTR)CDashWnd::Comma(backlog));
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
    d.maxLatencyMs = (DWORD)g_demo.latMax;
    d.lastError = (DWORD)g_demo.lastError;
    d.timerGapMs = now - (DWORD)g_demo.lastBeatTick;
    if (d.timerGapMs > 0x7FFFFFFF) d.timerGapMs = 0;
    d.beat = g_demo.beat;
    d.slowDone = DemoRead(&g_demo.slowDone);
    d.sentDone = DemoRead(&g_demo.sentDone);
    d.idleDone = DemoRead(&g_demo.idleDone);
    d.draining = g_demo.drain != 0 && backlog > 0;
    m_dash.SetData(d);

    DashSample s;
    s.backlog = backlog > 0x7FFFFFFF ? 0x7FFFFFFF : (LONG)backlog;
    s.latencyMs = m_latShown;
    s.fails = failDelta > 0x7FFFFFFF ? 0x7FFFFFFF : (LONG)failDelta;
    int repeat = (int)((elapsed + kRefreshMs / 2) / kRefreshMs);
    if (repeat < 1) repeat = 1;
    if (repeat > 100) repeat = 100;
    m_dash.Push(s, repeat);
    m_dash.Invalidate(FALSE);
}
