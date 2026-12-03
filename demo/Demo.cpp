#include "pch.h"
#include "Demo.h"
#include "DemoDlg.h"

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
    default:       return L"";
    }
}

bool DemoPostFlood()
{
    if (::PostMessageW(g_demo.hwnd, WM_DEMO_FLOOD, 0, (LPARAM)::GetTickCount())) {
        InterlockedIncrement64(&g_demo.posted);
        return true;
    }
    InterlockedExchange(&g_demo.lastError, (LONG)::GetLastError());
    InterlockedIncrement64(&g_demo.postFail);
    return false;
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

void DemoStopAll(StopReason why)
{
    for (int i = 0; i < SC_COUNT; i++) {
        if (g_demo.on[i]) DemoStop((Scenario)i, why);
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
}

namespace {

bool IsOurForeground()
{
    HWND fg = ::GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(fg, &pid);
    return pid == ::GetCurrentProcessId();
}

// 폭주와 느린 핸들러 메시지를 보내고, 자동 정지와 ESC를 처리한다.
DWORD WINAPI ProducerThread(LPVOID)
{
    LARGE_INTEGER freq, prev, now;
    ::QueryPerformanceFrequency(&freq);
    ::QueryPerformanceCounter(&prev);
    double owed = 0.0;
    DWORD nextSlow = ::GetTickCount();
    bool escDown = false;

    while (!g_demo.quit) {
        ::Sleep(5);
        ::QueryPerformanceCounter(&now);
        double dt = (double)(now.QuadPart - prev.QuadPart) / (double)freq.QuadPart;
        prev = now;
        DWORD tick = ::GetTickCount();

        // UI 스레드가 밀려 있으면 키 입력이 처리되지 않으므로 여기서 직접 확인한다.
        bool esc = (::GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0 && IsOurForeground();
        if (esc && !escDown) DemoStopAll(STOP_ESC);
        escDown = esc;

        for (int i = 0; i < SC_COUNT; i++) {
            LONG stopAt = g_demo.stopAt[i];
            if (g_demo.on[i] && stopAt != 0 && (LONG)(tick - (DWORD)stopAt) >= 0) DemoStop((Scenario)i, STOP_AUTO);
        }

        if (g_demo.on[SC_FLOOD]) {
            owed += dt * (double)g_demo.floodRate;
            int n = (int)owed;
            owed -= (double)n;
            for (int k = 0; k < n && !g_demo.quit; k++) DemoPostFlood();
        } else {
            owed = 0.0;
        }

        if (g_demo.on[SC_SLOW]) {
            if ((LONG)(tick - nextSlow) >= 0) {
                ::PostMessageW(g_demo.hwnd, WM_DEMO_SLOW, 0, (LPARAM)tick);
                LONG period = g_demo.slowPeriodMs;
                nextSlow = tick + (DWORD)(period > 0 ? period : 1);
            }
        } else {
            nextSlow = tick;
        }
    }
    return 0;
}

// 다른 스레드에서 SendMessage를 보낸다. UI 스레드는 큐에 쌓인 메시지보다 이것을 먼저 처리한다.
DWORD WINAPI SentThread(LPVOID)
{
    while (!g_demo.quit) {
        if (g_demo.on[SC_SENT]) {
            DWORD_PTR result = 0;
            ::SendMessageTimeoutW(g_demo.hwnd, WM_DEMO_SENT, 0, 0, SMTO_NORMAL, 5000, &result);
            LONG period = g_demo.sentPeriodMs;
            ::Sleep((DWORD)(period > 0 ? period : 1));
        } else {
            ::Sleep(20);
        }
    }
    return 0;
}

}  // namespace

CDemoApp::CDemoApp()
{
    m_threads[0] = m_threads[1] = NULL;
}

BOOL CDemoApp::InitInstance()
{
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    CWinApp::InitInstance();

    // 모달이 아닌 대화 상자를 메인 창으로 쓴다. 그래야 CWinApp의 메시지 루프와 OnIdle이 돈다.
    CDemoDlg* dlg = new CDemoDlg;  // 창이 파괴될 때 스스로 삭제된다
    if (!dlg->Create(IDD_DEMO)) return FALSE;
    m_pMainWnd = dlg;
    g_demo.hwnd = dlg->GetSafeHwnd();
    dlg->ShowWindow(m_nCmdShow);
    dlg->UpdateWindow();

    m_threads[0] = ::CreateThread(NULL, 0, ProducerThread, NULL, 0, NULL);
    m_threads[1] = ::CreateThread(NULL, 0, SentThread, NULL, 0, NULL);

    // mqmdemo flood|burst|slow|sent|idle : 시작하자마자 해당 시나리오를 실행한다.
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    if (argv && argc >= 2) dlg->RunScenario(argv[1]);
    if (argv) ::LocalFree(argv);
    return TRUE;
}

int CDemoApp::ExitInstance()
{
    InterlockedExchange(&g_demo.quit, 1);
    for (int i = 0; i < 2; i++) {
        if (m_threads[i]) {
            ::WaitForSingleObject(m_threads[i], 1000);
            ::CloseHandle(m_threads[i]);
            m_threads[i] = NULL;
        }
    }
    return CWinApp::ExitInstance();
}

// ⑤ 펌프 밖 작업: 메시지를 처리하고 큐가 비면 MFC가 OnIdle을 부른다. 여기서 시간을 쓰면 그동안
// 들어온 메시지는 기다려야 하지만, 어떤 메시지 처리기에도 그 시간이 잡히지 않는다.
BOOL CDemoApp::OnIdle(LONG lCount)
{
    BOOL more = CWinApp::OnIdle(lCount);
    if (lCount == 0 && g_demo.on[SC_IDLE]) {
        LONG ms = g_demo.idleMs;
        if (ms > 0) ::Sleep((DWORD)ms);
        InterlockedIncrement64(&g_demo.idleDone);
    }
    return more;
}
