#include "pch.h"
#include "TargetWnd.h"
#include "DashWnd.h"

namespace {

const UINT_PTR kBeatTimer = 1;
const UINT kBeatMs = 30;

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

// ③ 느린 핸들러가 멈추는 곳. mqm의 지연 지점에 방식마다 따로 잡히도록 함수를 나눈다.
__declspec(noinline) void ComputeBusy(LONG ms)
{
    SpinUs(ms * 1000);
}

__declspec(noinline) void WaitForCriticalSection()
{
    ::EnterCriticalSection(&g_demo.slowCs);
    ::LeaveCriticalSection(&g_demo.slowCs);
}

__declspec(noinline) void WaitForMutex(LONG ms)
{
    DWORD r = ::WaitForSingleObject(g_demo.slowMutex, (DWORD)ms * 2 + 2000);
    if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) ::ReleaseMutex(g_demo.slowMutex);
}

__declspec(noinline) void WaitForEvent(LONG ms)
{
    ::WaitForSingleObject(g_demo.slowEvent, (DWORD)ms * 2 + 2000);
}

__declspec(noinline) void AskOtherThreadWindow(LONG ms)
{
    DWORD_PTR result = 0;
    if (g_demo.hwndPeer)
        ::SendMessageTimeoutW(g_demo.hwndPeer, WM_DEMO_PEER, (WPARAM)ms, 0, SMTO_NORMAL, (UINT)ms * 2 + 2000, &result);
}

void RaiseMax(volatile LONG* target, LONG value)
{
    LONG cur = *target;
    while (value > cur) {
        LONG seen = InterlockedCompareExchange(target, value, cur);
        if (seen == cur) break;
        cur = seen;
    }
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// 대상 창
// ---------------------------------------------------------------------------------------------
BEGIN_MESSAGE_MAP(CTargetWnd, CWnd)
    ON_WM_PAINT()
    ON_WM_ERASEBKGND()
    ON_WM_TIMER()
    ON_MESSAGE(WM_DEMO_FLOOD, &CTargetWnd::OnFlood)
    ON_MESSAGE(WM_DEMO_FLOOD + 1, &CTargetWnd::OnFlood)
    ON_MESSAGE(WM_DEMO_FLOOD + 2, &CTargetWnd::OnFlood)
    ON_MESSAGE(WM_DEMO_SLOW, &CTargetWnd::OnSlow)
    ON_MESSAGE(WM_DEMO_SENT, &CTargetWnd::OnSent)
    ON_MESSAGE(WM_DEMO_SELF, &CTargetWnd::OnSelf)
    ON_MESSAGE(WM_DEMO_KICK, &CTargetWnd::OnKick)
END_MESSAGE_MAP()

CTargetWnd::CTargetWnd() : m_dpi(96)
{
}

BOOL CTargetWnd::CreateTarget(const RECT& rc)
{
    WNDCLASS wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = ::DefWindowProc;
    wc.hInstance = AfxGetInstanceHandle();
    wc.hCursor = ::LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = ::LoadIcon(NULL, IDI_APPLICATION);
    wc.lpszClassName = DEMO_TARGET_CLASS;
    if (!AfxRegisterClass(&wc)) return FALSE;

    // 닫기 버튼은 두지 않는다. 끝내려면 조작판을 닫는다.
    if (!CreateEx(0, DEMO_TARGET_CLASS, L"mqm 데모 - 대상 창 (mqm은 이 창에 연결)", WS_OVERLAPPED | WS_CAPTION,
                  rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, NULL, NULL))
        return FALSE;

    CClientDC dc(this);
    m_dpi = dc.GetDeviceCaps(LOGPIXELSY);
    if (m_dpi <= 0) m_dpi = 96;
    NONCLIENTMETRICS ncm;
    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfo(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) m_font.CreateFontIndirect(&ncm.lfMessageFont);
    else m_font.CreateStockObject(DEFAULT_GUI_FONT);

    InterlockedExchange(&g_demo.lastBeatTick, (LONG)::GetTickCount());
    SetTimer(kBeatTimer, kBeatMs, NULL);
    return TRUE;
}

void CTargetWnd::PostNcDestroy()
{
    delete this;
}

namespace {

void NoteLatency(LPARAM postedTick)
{
    DWORD lat = ::GetTickCount() - (DWORD)postedTick;
    if (lat > 0x7FFFFFFF) lat = 0;
    RaiseMax(&g_demo.latWindowMax, (LONG)lat);
    RaiseMax(&g_demo.latMax, (LONG)lat);
    InterlockedExchange(&g_demo.latWindowAny, 1);
}

}  // namespace

void DemoHandleFlood(LPARAM postedTick)
{
    NoteLatency(postedTick);
    if (!g_demo.drain) SpinUs(g_demo.floodCostUs);
    InterlockedIncrement64(&g_demo.processed);
}

LRESULT CTargetWnd::OnFlood(WPARAM, LPARAM lParam)
{
    DemoHandleFlood(lParam);
    return 0;
}

// ⑥ 처리하면서 자기 자신에게 다시 post한다. 큐가 비는 순간이 없으므로, 밀린 수는 적어도
// 우선순위가 낮은 WM_TIMER와 WM_PAINT는 오지 않는다.
LRESULT CTargetWnd::OnSelf(WPARAM, LPARAM lParam)
{
    DemoHandleFlood(lParam);
    if (g_demo.on[SC_SELF] && !g_demo.drain) DemoPostSelf();
    return 0;
}

LRESULT CTargetWnd::OnKick(WPARAM wParam, LPARAM)
{
    for (WPARAM i = 0; i < wParam; i++) DemoPostSelf();
    return 0;
}

LRESULT CTargetWnd::OnSlow(WPARAM wParam, LPARAM lParam)
{
    NoteLatency(lParam);
    LONG ms = g_demo.slowMs;
    if (!g_demo.drain && ms > 0) {
        switch ((int)wParam) {
        case SLOW_CPU:   ComputeBusy(ms); break;
        case SLOW_CS:    WaitForCriticalSection(); break;
        case SLOW_MUTEX: WaitForMutex(ms); break;
        case SLOW_EVENT: WaitForEvent(ms); break;
        case SLOW_SEND:  AskOtherThreadWindow(ms); break;
        default:         ::Sleep((DWORD)ms); break;
        }
    }
    InterlockedIncrement64(&g_demo.slowDone);
    return 0;
}

LRESULT CTargetWnd::OnSent(WPARAM, LPARAM)
{
    if (!g_demo.drain) {
        LONG ms = g_demo.sentMs;
        if (ms > 0) ::Sleep((DWORD)ms);
    }
    InterlockedIncrement64(&g_demo.sentDone);
    return 0;
}

// 타이머와 그리기는 우선순위가 가장 낮아서 큐에 다른 메시지가 남아 있으면 오지 않는다.
// 그래서 큐가 밀리면 이 창의 점이 멈춘다.
void CTargetWnd::OnTimer(UINT_PTR nIDEvent)
{
    if (nIDEvent == kBeatTimer) {
        InterlockedIncrement(&g_demo.beat);
        InterlockedExchange(&g_demo.lastBeatTick, (LONG)::GetTickCount());
        Invalidate(FALSE);
        return;
    }
    CWnd::OnTimer(nIDEvent);
}

BOOL CTargetWnd::OnEraseBkgnd(CDC*)
{
    return TRUE;
}

void CTargetWnd::OnPaint()
{
    CPaintDC dc(this);
    CRect rc;
    GetClientRect(&rc);
    if (rc.Width() <= 0 || rc.Height() <= 0) return;
    CDC mem;
    if (!mem.CreateCompatibleDC(&dc)) return;
    CBitmap bmp;
    if (!bmp.CreateCompatibleBitmap(&dc, rc.Width(), rc.Height())) return;
    CBitmap* oldBmp = mem.SelectObject(&bmp);
    Draw(mem, rc);
    dc.BitBlt(0, 0, rc.Width(), rc.Height(), &mem, 0, 0, SRCCOPY);
    mem.SelectObject(oldBmp);
}

void CTargetWnd::Draw(CDC& dc, const CRect& rc)
{
    const COLORREF kText = RGB(32, 36, 40), kSub = RGB(96, 104, 112), kLine = RGB(214, 220, 226);
    const COLORREF kDot = RGB(52, 150, 84);
    int pad = ::MulDiv(12, m_dpi, 96);
    int dotR = ::MulDiv(6, m_dpi, 96);

    dc.FillSolidRect(&rc, RGB(255, 255, 255));
    dc.SetBkMode(TRANSPARENT);
    CFont* oldFont = dc.SelectObject(&m_font);
    TEXTMETRIC tm;
    dc.GetTextMetrics(&tm);
    int lh = tm.tmHeight + ::MulDiv(4, m_dpi, 96);

    CString line;
    line.Format(L"시나리오의 메시지는 모두 이 창(UI 스레드 %u)으로 옵니다.", ::GetCurrentThreadId());
    dc.SetTextColor(kText);
    dc.TextOut(pad, pad, line);
    dc.SetTextColor(kSub);
    dc.TextOut(pad, pad + lh, CString(L"아래 점은 WM_TIMER를 받을 때마다 움직입니다. 큐가 밀리면 멈춥니다."));
    line.Format(L"처리한 메시지: %s건", (LPCWSTR)CDashWnd::Comma(DemoRead(&g_demo.processed)));
    dc.TextOut(pad, pad + lh * 2, line);

    int left = pad + dotR, right = rc.right - pad - dotR;
    int y = pad + lh * 3 + dotR + ::MulDiv(8, m_dpi, 96);
    dc.FillSolidRect(left, y, right - left, 1, kLine);
    if (right > left) {
        const int period = 120;
        int phase = (int)(g_demo.beat % period);
        if (phase < 0) phase += period;
        int k = phase < period / 2 ? phase : period - phase;  // 왕복
        int x = left + (right - left) * k / (period / 2);
        CBrush dot(kDot);
        CPen pen(PS_SOLID, 1, kDot);
        CBrush* ob = dc.SelectObject(&dot);
        CPen* op = dc.SelectObject(&pen);
        dc.Ellipse(x - dotR, y - dotR, x + dotR, y + dotR);
        dc.SelectObject(op);
        dc.SelectObject(ob);
    }
    dc.SelectObject(oldFont);
}

// ---------------------------------------------------------------------------------------------
// 대상 창의 UI 스레드
// ---------------------------------------------------------------------------------------------
IMPLEMENT_DYNCREATE(CTargetThread, CWinThread)

BEGIN_MESSAGE_MAP(CTargetThread, CWinThread)
    ON_THREAD_MESSAGE(WM_DEMO_FLOOD + 3, &CTargetThread::OnThreadFlood)
END_MESSAGE_MAP()

// PostThreadMessage로 온 폭주 메시지 (hwnd가 없어 창이 아니라 스레드가 받는다)
void CTargetThread::OnThreadFlood(WPARAM, LPARAM lParam)
{
    DemoHandleFlood(lParam);
}

BOOL CTargetThread::InitInstance()
{
    CTargetWnd* wnd = new CTargetWnd;  // 창이 파괴될 때 스스로 삭제된다
    if (!wnd->CreateTarget(g_demo.targetRect)) {
        ::SetEvent(g_demo.targetReady);
        return FALSE;
    }
    m_pMainWnd = wnd;  // 이 창이 파괴되면 스레드의 메시지 루프도 끝난다
    g_demo.targetTid = ::GetCurrentThreadId();
    g_demo.hwndTarget = wnd->GetSafeHwnd();
    wnd->ShowWindow(SW_SHOWNOACTIVATE);
    wnd->UpdateWindow();
    ::SetEvent(g_demo.targetReady);
    return TRUE;
}

// ⑤ 펌프 밖 작업: 메시지를 처리하고 큐가 비면 MFC가 OnIdle을 부른다. 여기서 시간을 쓰면 그동안
// 들어온 메시지는 기다려야 하지만, 어떤 메시지 처리기에도 그 시간이 잡히지 않는다.
BOOL CTargetThread::OnIdle(LONG lCount)
{
    BOOL more = CWinThread::OnIdle(lCount);
    if (lCount == 0 && g_demo.on[SC_IDLE]) {
        LONG ms = g_demo.idleMs;
        if (ms > 0) ::Sleep((DWORD)ms);
        InterlockedIncrement64(&g_demo.idleDone);
    }
    return more;
}
