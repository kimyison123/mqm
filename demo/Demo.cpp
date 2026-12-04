#include "pch.h"
#include "Demo.h"
#include "DemoDlg.h"
#include "TargetWnd.h"

DemoState g_demo;
CDemoApp theApp;

LONG64 DemoRead(volatile LONG64* v)
{
    return InterlockedCompareExchange64(v, 0, 0);
}

const wchar_t* DemoScenarioName(Scenario sc)
{
    switch (sc) {
    case SC_FLOOD: return L"① 폭주";
    case SC_SLOW:  return L"③ 느린 핸들러";
    case SC_SENT:  return L"④ Sent 끼어들기";
    case SC_IDLE:  return L"⑤ 펌프 밖 작업";
    case SC_SELF:  return L"⑥ 자기 자신에게 post";
    default:       return L"";
    }
}

const wchar_t* DemoSlowHowName(int how)
{
    switch (how) {
    case SLOW_SLEEP: return L"Sleep - 그냥 기다림";
    case SLOW_CPU:   return L"CPU 계산";
    case SLOW_CS:    return L"임계 영역 - 다른 스레드가 쥐고 있음";
    case SLOW_MUTEX: return L"뮤텍스 - 다른 스레드가 쥐고 있음";
    case SLOW_EVENT: return L"이벤트 - 다른 스레드의 신호를 기다림";
    case SLOW_SEND:  return L"SendMessage - 다른 스레드의 창이 처리 중";
    default:         return L"";
    }
}

namespace {

bool CountPost(BOOL ok)
{
    if (ok) {
        InterlockedIncrement64(&g_demo.posted);
        return true;
    }
    InterlockedExchange(&g_demo.lastError, (LONG)::GetLastError());
    InterlockedIncrement64(&g_demo.postFail);
    return false;
}

}  // namespace

bool DemoPostFlood(int kind)
{
    LPARAM tick = (LPARAM)::GetTickCount();
    // 종류 3은 창이 아니라 스레드로 보낸다 (hwnd가 없는 스레드 메시지). 같은 큐에 들어간다.
    if (kind == 3) return CountPost(::PostThreadMessageW(g_demo.targetTid, WM_DEMO_FLOOD + 3, 0, tick));
    return CountPost(::PostMessageW(g_demo.hwndTarget, WM_DEMO_FLOOD + (UINT)kind, 0, tick));
}

bool DemoPostSelf()
{
    return CountPost(::PostMessageW(g_demo.hwndTarget, WM_DEMO_SELF, 0, (LPARAM)::GetTickCount()));
}

// 스레드마다 보내는 양을 다르게 한다 (4 : 2 : 1 : 1 ...). 누가 가장 많이 보내는지 찾아보라는 뜻이다.
double DemoFloodShare(int index, int threads)
{
    if (threads < 1 || index < 0 || index >= threads) return 0.0;
    double sum = 0.0, mine = 0.0;
    for (int i = 0; i < threads; i++) {
        double w = i == 0 ? 4.0 : (i == 1 ? 2.0 : 1.0);
        sum += w;
        if (i == index) mine = w;
    }
    return mine / sum;
}

void DemoStart(Scenario sc, int durationSec)
{
    LONG stopAt = 0;
    if (durationSec > 0) {
        stopAt = (LONG)(::GetTickCount() + (DWORD)durationSec * 1000);
        if (stopAt == 0) stopAt = 1;
    }
    InterlockedExchange(&g_demo.drain, 0);
    InterlockedExchange(&g_demo.stopAt[sc], stopAt);
    InterlockedExchange(&g_demo.on[sc], 1);
}

void DemoStop(Scenario sc, StopReason why)
{
    InterlockedExchange(&g_demo.stopReason[sc], (LONG)why);
    InterlockedExchange(&g_demo.on[sc], 0);
}

void DemoStopAll()
{
    for (int i = 0; i < SC_COUNT; i++) {
        if (g_demo.on[i]) DemoStop((Scenario)i, STOP_USER);
    }
    InterlockedExchange(&g_demo.drain, 1);
}

void DemoResetCounters()
{
    // 큐에 남아 있는 건수는 유지해야 "밀린 수"가 맞는다.
    LONG64 backlog = DemoRead(&g_demo.posted) - DemoRead(&g_demo.processed);
    if (backlog < 0) backlog = 0;
    InterlockedExchange64(&g_demo.processed, 0);
    InterlockedExchange64(&g_demo.posted, backlog);
    InterlockedExchange64(&g_demo.postFail, 0);
    InterlockedExchange64(&g_demo.slowDone, 0);
    InterlockedExchange64(&g_demo.sentDone, 0);
    InterlockedExchange64(&g_demo.idleDone, 0);
    InterlockedExchange(&g_demo.lastError, 0);
    InterlockedExchange(&g_demo.latMax, 0);
}

namespace {

// 자동 정지를 처리한다.
DWORD WINAPI ManagerThread(LPVOID)
{
    while (!g_demo.quit) {
        ::Sleep(5);
        DWORD tick = ::GetTickCount();
        for (int i = 0; i < SC_COUNT; i++) {
            LONG stopAt = g_demo.stopAt[i];
            if (g_demo.on[i] && stopAt != 0 && (LONG)(tick - (DWORD)stopAt) >= 0) DemoStop((Scenario)i, STOP_AUTO);
        }
    }
    return 0;
}

// ③에서 락을 쥔 채로 하는 일. 대상 스레드는 이 락이 풀릴 때까지 기다린다.
// mqm이 보여 주는 '막고 있던 스레드'의 호출 스택에 이 함수들이 나온다.
__declspec(noinline) void HoldCriticalSectionWhileComputing(DWORD tick, LONG ms)
{
    ::EnterCriticalSection(&g_demo.slowCs);
    ::PostMessageW(g_demo.hwndTarget, WM_DEMO_SLOW, SLOW_CS, (LPARAM)tick);
    while (!g_demo.quit && (LONG)(::GetTickCount() - tick) < ms) {
        // 락을 쥐고 계산하는 중 (CPU를 쓴다)
    }
    ::LeaveCriticalSection(&g_demo.slowCs);
}

__declspec(noinline) void HoldMutexWhileSleeping(DWORD tick, LONG ms)
{
    ::WaitForSingleObject(g_demo.slowMutex, INFINITE);
    ::PostMessageW(g_demo.hwndTarget, WM_DEMO_SLOW, SLOW_MUTEX, (LPARAM)tick);
    ::Sleep((DWORD)ms);  // 락을 쥐고 다른 것을 기다리는 중
    ::ReleaseMutex(g_demo.slowMutex);
}

__declspec(noinline) void SignalEventLater(DWORD tick, LONG ms)
{
    ::ResetEvent(g_demo.slowEvent);
    ::PostMessageW(g_demo.hwndTarget, WM_DEMO_SLOW, SLOW_EVENT, (LPARAM)tick);
    ::Sleep((DWORD)ms);
    ::SetEvent(g_demo.slowEvent);
}

// 느린 핸들러 메시지를 주기마다 보낸다. 방식에 따라 락을 쥐거나 신호를 늦게 준다.
DWORD WINAPI SlowThread(LPVOID)
{
    DWORD next = ::GetTickCount();
    while (!g_demo.quit) {
        ::Sleep(5);
        DWORD tick = ::GetTickCount();
        if (!g_demo.on[SC_SLOW]) {
            next = tick;
            continue;
        }
        if ((LONG)(tick - next) < 0) continue;
        LONG period = g_demo.slowPeriodMs, ms = g_demo.slowMs, how = g_demo.slowHow;
        next = tick + (DWORD)(period > 0 ? period : 1);
        switch (how) {
        case SLOW_CS:    HoldCriticalSectionWhileComputing(tick, ms); break;
        case SLOW_MUTEX: HoldMutexWhileSleeping(tick, ms); break;
        case SLOW_EVENT: SignalEventLater(tick, ms); break;
        default:         ::PostMessageW(g_demo.hwndTarget, WM_DEMO_SLOW, (WPARAM)how, (LPARAM)tick); break;
        }
    }
    return 0;
}

// 다른 스레드의 창. 대상 스레드가 여기로 SendMessage하면 이 창이 처리를 끝낼 때까지 대상 스레드가 기다린다.
__declspec(noinline) void PeerSlowWork(LONG ms)
{
    ::Sleep((DWORD)ms);
}

LRESULT CALLBACK PeerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_DEMO_PEER) {
        PeerSlowWork((LONG)wParam);
        return 0;
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

DWORD WINAPI PeerThread(LPVOID)
{
    WNDCLASSW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = PeerProc;
    wc.hInstance = ::GetModuleHandleW(NULL);
    wc.lpszClassName = L"MqmDemoPeer";
    ::RegisterClassW(&wc);
    g_demo.hwndPeer = ::CreateWindowW(L"MqmDemoPeer", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    MSG msg;
    while (!g_demo.quit) {
        ::MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
        while (::PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) ::DispatchMessageW(&msg);
    }
    if (g_demo.hwndPeer) ::DestroyWindow(g_demo.hwndPeer);
    g_demo.hwndPeer = NULL;
    return 0;
}

// 폭주 스레드. 미리 DEMO_FLOOD_THREADS개를 만들어 두고, 설정한 수만큼만 보낸다.
// 스레드 index는 메시지 종류 (index % 종류 수)를 맡는다.
DWORD WINAPI FloodThread(LPVOID param)
{
    int index = (int)(INT_PTR)param;
    LARGE_INTEGER freq, prev, now;
    ::QueryPerformanceFrequency(&freq);
    ::QueryPerformanceCounter(&prev);
    double owed = 0.0;

    while (!g_demo.quit) {
        ::Sleep(5);
        ::QueryPerformanceCounter(&now);
        double dt = (double)(now.QuadPart - prev.QuadPart) / (double)freq.QuadPart;
        prev = now;

        int threads = (int)g_demo.floodThreads;
        if (!g_demo.on[SC_FLOOD] || index >= threads) {
            owed = 0.0;
            continue;
        }
        int kinds = (int)g_demo.floodKinds;
        if (kinds < 1) kinds = 1;
        owed += dt * (double)g_demo.floodRate * DemoFloodShare(index, threads);
        int n = (int)owed;
        owed -= (double)n;
        for (int k = 0; k < n && !g_demo.quit; k++) DemoPostFlood(index % kinds);
    }
    return 0;
}

// 다른 스레드에서 SendMessage를 보낸다. 대상 스레드는 큐에 쌓인 메시지보다 이것을 먼저 처리한다.
DWORD WINAPI SentThread(LPVOID)
{
    while (!g_demo.quit) {
        if (g_demo.on[SC_SENT]) {
            DWORD_PTR result = 0;
            ::SendMessageTimeoutW(g_demo.hwndTarget, WM_DEMO_SENT, 0, 0, SMTO_NORMAL, 5000, &result);
            LONG period = g_demo.sentPeriodMs;
            ::Sleep((DWORD)(period > 0 ? period : 1));
        } else {
            ::Sleep(20);
        }
    }
    return 0;
}

}  // namespace

CDemoApp::CDemoApp() : m_target(NULL)
{
    for (int i = 0; i < 2 + DEMO_FLOOD_THREADS; i++) m_threads[i] = NULL;
}

BOOL CDemoApp::InitInstance()
{
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    CWinApp::InitInstance();

    ::InitializeCriticalSection(&g_demo.slowCs);
    g_demo.slowMutex = ::CreateMutexW(NULL, FALSE, NULL);
    g_demo.slowEvent = ::CreateEventW(NULL, TRUE, FALSE, NULL);

    // 조작판: 모달이 아닌 대화 상자를 메인 창으로 쓴다.
    CDemoDlg* dlg = new CDemoDlg;  // 창이 파괴될 때 스스로 삭제된다
    if (!dlg->Create(IDD_DEMO)) return FALSE;
    m_pMainWnd = dlg;

    // 대상 창은 조작판 바로 아래에 둔다. 화면이 낮아 들어가지 않으면 조작판 아래쪽에 겹친다.
    CRect rc, work;
    dlg->GetWindowRect(&rc);
    ::SystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0);
    int dpi = 96;
    {
        CClientDC dc(dlg);
        dpi = dc.GetDeviceCaps(LOGPIXELSY);
        if (dpi <= 0) dpi = 96;
    }
    int w = ::MulDiv(560, dpi, 96), h = ::MulDiv(132, dpi, 96);
    int total = rc.Height() + h;
    int top = rc.top;
    if (total <= work.Height()) {
        // 둘을 합쳐 화면 가운데에 오도록 조작판을 올린다.
        top = work.top + (work.Height() - total) / 2;
        dlg->SetWindowPos(NULL, rc.left, top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    int targetTop = top + rc.Height();
    if (targetTop + h > work.bottom) targetTop = work.bottom - h;
    ::SetRect(&g_demo.targetRect, rc.left, targetTop, rc.left + w, targetTop + h);

    // 대상 창은 자기 UI 스레드에서 만든다. 스레드 객체는 끝날 때 직접 지운다.
    g_demo.targetReady = ::CreateEvent(NULL, TRUE, FALSE, NULL);
    m_target = AfxBeginThread(RUNTIME_CLASS(CTargetThread), THREAD_PRIORITY_NORMAL, 0, CREATE_SUSPENDED);
    if (!m_target) return FALSE;
    m_target->m_bAutoDelete = FALSE;
    m_target->ResumeThread();
    ::WaitForSingleObject(g_demo.targetReady, 10000);
    if (!g_demo.hwndTarget) {
        AfxMessageBox(L"대상 창을 만들지 못했습니다.", MB_ICONERROR);
        return FALSE;
    }

    dlg->OnTargetReady();
    dlg->ShowWindow(m_nCmdShow);
    dlg->UpdateWindow();

    m_threads[0] = ::CreateThread(NULL, 0, ManagerThread, NULL, 0, NULL);
    m_threads[1] = ::CreateThread(NULL, 0, SentThread, NULL, 0, NULL);
    m_threads[2] = ::CreateThread(NULL, 0, SlowThread, NULL, 0, NULL);
    m_threads[3] = ::CreateThread(NULL, 0, PeerThread, NULL, 0, NULL);
    for (int i = 0; i < DEMO_FLOOD_THREADS; i++)
        m_threads[4 + i] = ::CreateThread(NULL, 0, FloodThread, (LPVOID)(INT_PTR)i, 0, NULL);

    // mqmdemo flood|burst|slow|sent|idle|self|mix : 시작하자마자 해당 시나리오를 실행한다.
    // mqmdemo cpu|lock|mutex|event|sendwait : ③ 느린 핸들러를 그 방식으로 실행한다.
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    if (argv && argc >= 2) dlg->RunScenario(argv[1]);
    if (argv) ::LocalFree(argv);
    return TRUE;
}

int CDemoApp::ExitInstance()
{
    // 큐에 남은 메시지를 바로 비우게 하고 대상 창을 닫는다. 보낸 메시지(Sent)는 큐에 쌓인
    // 메시지보다 먼저 처리되므로 큐가 가득 차 있어도 닫을 수 있다.
    InterlockedExchange(&g_demo.quit, 1);
    InterlockedExchange(&g_demo.drain, 1);
    for (int i = 0; i < 4 + DEMO_FLOOD_THREADS; i++) {
        if (m_threads[i]) {
            ::WaitForSingleObject(m_threads[i], 1000);
            ::CloseHandle(m_threads[i]);
            m_threads[i] = NULL;
        }
    }
    if (m_target) {
        DWORD_PTR result = 0;
        if (g_demo.hwndTarget)
            ::SendMessageTimeoutW(g_demo.hwndTarget, WM_CLOSE, 0, 0, SMTO_ABORTIFHUNG, 2000, &result);
        if (::WaitForSingleObject(m_target->m_hThread, 2000) == WAIT_OBJECT_0) delete m_target;
        m_target = NULL;  // 제때 끝나지 않으면 프로세스 종료에 맡긴다
    }
    if (g_demo.targetReady) ::CloseHandle(g_demo.targetReady);
    return CWinApp::ExitInstance();
}
