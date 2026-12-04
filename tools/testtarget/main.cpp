// testtarget - mqm 확인용 대상 프로그램. 큐가 밀리는 대표적인 상황을 일부러 만든다.
//
//   testtarget [시나리오] [초]
//     flood    : 워커 스레드가 WM_APP+1을 몰아서 post (건당 처리는 짧음)
//     slow     : WM_APP+2를 500ms마다 post, 핸들러가 300ms 걸림
//     sent     : 워커 스레드가 SendMessage(WM_APP+3), 핸들러가 30ms 걸림
//     sentslow : 같은 일을 하되 핸들러가 200ms 걸림
//     idle     : 메시지와 무관하게 펌프 밖에서 시간을 씀 (PeekMessage 루프 사이 150ms)
//     overflow : 큐 한도(10,000)를 넘겨 post
//     bench    : 메시지 1건당 비용을 잰다 (mqm을 붙였을 때의 부담 측정용). 세 번째 인자 = 결과 파일
//     jam      : 처리(건당 1ms)보다 빨리 서로 다른 메시지 셋을 계속 post해 큐가 한도까지 밀린다.
//                세 번째 인자 = 실제로 큐에 밀린 수를 0.2초마다 적을 파일 (mqm의 추정값과 비교용)
//     mix      : flood + slow + sent
//     phases   : 원인이 다른 문제를 차례로 일으킨다 (그래프의 원인 판정 확인용, 33초).
//                3초 뒤 폭주 4초(8초 동안 빠짐) -> 느린 처리 5초 -> Sent 끼어들기 5초 -> 펌프 밖 작업 4초
//     block    : UI 스레드가 여러 방식으로 차례로 붙잡힌다 (멈춘 방식 판정 확인용, 방식마다 4초, 26초).
//                임계 영역 -> 뮤텍스 -> 다른 스레드로 SendMessage -> 이벤트 대기 -> Sleep -> CPU 계산
//                block-cs, block-mutex, block-send, block-event, block-sleep, block-cpu : 그중 하나만 계속
//     deadlock : 3초 뒤 UI 스레드와 워커 스레드가 임계 영역 둘을 엇갈려 쥐어 영영 멈춘다
//   시나리오를 주지 않으면 메뉴에서 고른다. 초를 주면 그 시간 뒤에 스스로 끝난다.
#include <windows.h>
#include <shellapi.h>
#include <stdlib.h>
#include <wchar.h>

#define WM_FLOOD    (WM_APP + 1)
#define WM_SLOW     (WM_APP + 2)
#define WM_SENT     (WM_APP + 3)
#define WM_OVERFLOW (WM_APP + 4)
#define WM_JAM      (WM_APP + 5)   // +5, +6, +7 세 가지를 4:2:1로 보낸다
#define WM_BENCH    (WM_APP + 8)   // post로 보내는 벤치마크 메시지
#define WM_BENCH2   (WM_APP + 9)   // 같은 스레드에서 SendMessage로 보내는 벤치마크 메시지

#define WM_BLOCK    (WM_APP + 10)  // wParam = 붙잡히는 방식 (BLOCK_*)
#define WM_PEERWORK (WM_APP + 11)  // UI 스레드가 다른 스레드의 창으로 SendMessage하는 메시지

enum { ID_FLOOD = 101, ID_SLOW, ID_SENT, ID_IDLE, ID_OVERFLOW, ID_STOP, ID_EXIT, ID_BLOCK, ID_DEADLOCK };
enum { BLOCK_CS, BLOCK_MUTEX, BLOCK_SEND, BLOCK_EVENT, BLOCK_SLEEP, BLOCK_CPU, BLOCK_KINDS };
#define BLOCK_MS 400
#define TIMER_PAINT 2

static HWND g_hwnd;
static volatile LONG g_flood, g_slow, g_sent, g_idle, g_quit;
static volatile LONG g_nFlood, g_nSlow, g_nSent, g_nOverflow, g_nPostFail;
static LARGE_INTEGER g_freq;
static double g_sentMs = 30.0, g_idleMs = 150.0;
static volatile LONG g_jam, g_jamOn = 1, g_jamPosted[3], g_jamDone[3], g_jamFail;
static wchar_t g_jamFile[MAX_PATH];

static void Spin(double ms)  // CPU를 쓰면서 지정한 시간만큼 머문다
{
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    for (;;) {
        QueryPerformanceCounter(&b);
        if ((double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)g_freq.QuadPart >= ms) break;
    }
}

#if defined(_MSC_VER)
#define NOINLINE __declspec(noinline)
#else
#define NOINLINE __attribute__((noinline))
#endif

// ---- UI 스레드가 붙잡히는 여러 방식 ----
static volatile LONG g_block;            // 0 = 끔, 1 = 방식을 차례로 바꿈, 2 + n = 방식 n만
static volatile LONG g_nBlock, g_deadlock;
static CRITICAL_SECTION g_cs, g_csA, g_csB;
static HANDLE g_mutex, g_event, g_peerReady;
static HWND g_peerWnd;

// 워커 쪽: 락을 쥔 채로 하는 일. 스택에서 구분되도록 함수를 나눈다.
NOINLINE static void WorkerHoldsCriticalSection()
{
    EnterCriticalSection(&g_cs);
    PostMessageW(g_hwnd, WM_BLOCK, BLOCK_CS, 0);
    Spin(BLOCK_MS);                      // 락을 쥐고 계산 중
    LeaveCriticalSection(&g_cs);
}

NOINLINE static void WorkerHoldsMutex()
{
    WaitForSingleObject(g_mutex, INFINITE);
    PostMessageW(g_hwnd, WM_BLOCK, BLOCK_MUTEX, 0);
    Sleep(BLOCK_MS);                     // 락을 쥐고 자는 중
    ReleaseMutex(g_mutex);
}

NOINLINE static void WorkerSignalsLater()
{
    PostMessageW(g_hwnd, WM_BLOCK, BLOCK_EVENT, 0);
    Sleep(BLOCK_MS);
    SetEvent(g_event);
}

static DWORD WINAPI BlockThread(LPVOID)
{
    DWORD start = 0;
    while (!g_quit) {
        LONG mode = g_block;
        if (!mode) {
            start = 0;
            Sleep(50);
            continue;
        }
        if (!start) start = GetTickCount();
        int kind = mode >= 2 ? (int)(mode - 2) : (int)(((GetTickCount() - start) / 4000) % BLOCK_KINDS);
        switch (kind) {
        case BLOCK_CS:    WorkerHoldsCriticalSection(); break;
        case BLOCK_MUTEX: WorkerHoldsMutex(); break;
        case BLOCK_EVENT: WorkerSignalsLater(); break;
        default:
            PostMessageW(g_hwnd, WM_BLOCK, (WPARAM)kind, 0);
            Sleep(BLOCK_MS);
            break;
        }
        Sleep(300);
    }
    return 0;
}

// 다른 스레드의 창: UI 스레드가 여기로 SendMessage하면 처리하는 동안 UI 스레드가 기다린다.
NOINLINE static void PeerSlowWork()
{
    Sleep(BLOCK_MS);
}

static LRESULT CALLBACK PeerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_PEERWORK) {
        PeerSlowWork();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI PeerThread(LPVOID)
{
    g_peerWnd = CreateWindowW(L"MqmTestPeer", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, GetModuleHandleW(NULL), NULL);
    SetEvent(g_peerReady);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) DispatchMessageW(&msg);
    return 0;
}

// UI 쪽: 붙잡히는 곳. 지연 지점이 방식마다 따로 잡히도록 함수를 나눈다.
NOINLINE static void WaitOnCriticalSection()
{
    EnterCriticalSection(&g_cs);
    LeaveCriticalSection(&g_cs);
}

NOINLINE static void WaitOnMutex()
{
    if (WaitForSingleObject(g_mutex, INFINITE) == WAIT_OBJECT_0) ReleaseMutex(g_mutex);
}

NOINLINE static void WaitOnOtherThreadWindow()
{
    SendMessageW(g_peerWnd, WM_PEERWORK, 0, 0);
}

NOINLINE static void WaitOnEvent()
{
    WaitForSingleObject(g_event, 2000);
}

NOINLINE static void WaitBySleep()
{
    Sleep(BLOCK_MS);
}

NOINLINE static void BusyCompute()
{
    Spin(BLOCK_MS);
}

// 교착: 워커는 B를 쥐고 A를, UI 스레드는 A를 쥐고 B를 기다린다.
static DWORD WINAPI DeadlockThread(LPVOID)
{
    Sleep(3000);
    EnterCriticalSection(&g_csB);
    PostMessageW(g_hwnd, WM_BLOCK, BLOCK_KINDS, 0);
    while (!g_deadlock) Sleep(1);        // UI 스레드가 A를 쥘 때까지
    EnterCriticalSection(&g_csA);        // 돌아오지 않는다
    LeaveCriticalSection(&g_csA);
    LeaveCriticalSection(&g_csB);
    return 0;
}

NOINLINE static void DeadlockOnUiThread()
{
    EnterCriticalSection(&g_csA);
    g_deadlock = 1;
    Sleep(50);                           // 워커가 A를 기다리기 시작할 틈
    EnterCriticalSection(&g_csB);        // 돌아오지 않는다
    LeaveCriticalSection(&g_csB);
    LeaveCriticalSection(&g_csA);
}

static DWORD WINAPI FloodThread(LPVOID)
{
    while (!g_quit) {
        if (g_flood) {
            for (int i = 0; i < 2000 && !g_quit; i++) {
                if (!PostMessageW(g_hwnd, WM_FLOOD, (WPARAM)i, 0)) InterlockedIncrement(&g_nPostFail);
            }
            Sleep(1000);
        } else {
            Sleep(50);
        }
    }
    return 0;
}

static DWORD WINAPI SlowThread(LPVOID)
{
    while (!g_quit) {
        if (g_slow) PostMessageW(g_hwnd, WM_SLOW, 0, 0);
        Sleep(500);
    }
    return 0;
}

static DWORD WINAPI SentThread(LPVOID)
{
    while (!g_quit) {
        if (g_sent) SendMessageTimeoutW(g_hwnd, WM_SENT, 0, 0, SMTO_NORMAL, 2000, NULL);
        Sleep(20);
    }
    return 0;
}

// 처리 속도(초당 1,000건)의 세 배로 post한다.
static DWORD WINAPI JamThread(LPVOID)
{
    static const int kind[7] = { 0, 0, 0, 0, 1, 1, 2 };
    int n = 0;
    while (!g_quit) {
        for (int i = 0; i < 30 && !g_quit && g_jamOn; i++, n++) {
            int k = kind[n % 7];
            if (PostMessageW(g_hwnd, WM_JAM + k, 0, 0)) InterlockedIncrement(&g_jamPosted[k]);
            else InterlockedIncrement(&g_jamFail);
        }
        Sleep(10);
    }
    return 0;
}

// 원인이 다른 문제를 차례로 일으킨다.
static DWORD WINAPI PhaseThread(LPVOID)
{
    Sleep(3000);
    g_jamOn = 1;                 // 폭주: 처리(초당 1,000건)의 세 배로 4초 -> 8,000건쯤 쌓이고 8초 동안 빠진다
    Sleep(4000);
    g_jamOn = 0;
    Sleep(10000);
    g_slow = 1;                  // 느린 처리: 300ms짜리를 500ms마다
    Sleep(5000);
    g_slow = 0;
    Sleep(1000);
    g_sentMs = 300.0;            // Sent 끼어들기: 다른 스레드가 보낸 메시지 처리에 300ms씩
    g_sent = 1;
    Sleep(5000);
    g_sent = 0;
    Sleep(1000);
    g_idleMs = 350.0;            // 펌프 밖 작업: 메시지 사이에 350ms씩
    g_idle = 1;
    Sleep(4000);
    g_idle = 0;
    return 0;
}

// 실제로 큐에 밀려 있는 수(보낸 수 - 처리한 수)를 시각과 함께 파일에 적는다.
static DWORD WINAPI JamLogThread(LPVOID)
{
    HANDLE out = CreateFileW(g_jamFile, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) return 0;
    while (!g_quit) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        LONG q[3];
        for (int k = 0; k < 3; k++) q[k] = g_jamPosted[k] - g_jamDone[k];
        char line[200];
        int n = wsprintfA(line, "%02d:%02d:%02d.%03d total=%d a5=%d a6=%d a7=%d fail=%d\r\n", st.wHour, st.wMinute,
                          st.wSecond, st.wMilliseconds, (int)(q[0] + q[1] + q[2]), (int)q[0], (int)q[1], (int)q[2],
                          (int)g_jamFail);
        DWORD done = 0;
        WriteFile(out, line, (DWORD)n, &done, NULL);
        Sleep(200);
    }
    CloseHandle(out);
    return 0;
}

// 큐가 밀려 있으면 타이머 메시지가 오지 않으므로 종료는 별도 스레드가 맡는다.
static DWORD WINAPI ExitThread_(LPVOID p)
{
    Sleep((DWORD)(UINT_PTR)p * 1000);
    ExitProcess(0);
    return 0;
}

static void PostOverflow()
{
    for (int i = 0; i < 15000; i++) {
        if (!PostMessageW(g_hwnd, WM_OVERFLOW, (WPARAM)i, 0)) InterlockedIncrement(&g_nPostFail);
    }
}

static int g_benchSeen;

static double NowUs()
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000000.0 / (double)freq.QuadPart;
}

// 벤치마크: 한 바퀴마다 (1) PostMessage 호출 (2) 그 메시지를 꺼내 처리 (3) 같은 스레드 SendMessage의
// 1건당 시간을 재서 파일에 한 줄씩 쓴다. 처리기는 아무 일도 하지 않으므로 값은 거의 전부 Windows와 훅의 몫이다.
static int RunBench(const wchar_t* outPath)
{
    const int kPosts = 5000, kSends = 20000;
    HANDLE out = CreateFileW(outPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    double start = NowUs();
    MSG msg;
    for (;;) {
        double t0 = NowUs();
        for (int i = 0; i < kPosts; i++) PostMessageW(g_hwnd, WM_BENCH, 0, 0);
        double t1 = NowUs();
        g_benchSeen = 0;
        while (g_benchSeen < kPosts) {
            if (GetMessageW(&msg, NULL, 0, 0) <= 0) return 0;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        double t2 = NowUs();
        for (int i = 0; i < kSends; i++) SendMessageW(g_hwnd, WM_BENCH2, 0, 0);
        double t3 = NowUs();

        if (out != INVALID_HANDLE_VALUE) {
            char line[160];
            int n = wsprintfA(line, "t=%d post=%d pump=%d send=%d\r\n", (int)((t0 - start) / 1000.0),
                              (int)((t1 - t0) * 1000.0 / kPosts), (int)((t2 - t1) * 1000.0 / kPosts),
                              (int)((t3 - t2) * 1000.0 / kSends));
            DWORD done = 0;
            WriteFile(out, line, (DWORD)n, &done, NULL);
        }
        // 한 바퀴 사이에는 평소처럼 메시지를 기다린다 (타이머가 깨운다).
        double until = NowUs() + 100000.0;
        while (NowUs() < until) {
            if (GetMessageW(&msg, NULL, 0, 0) <= 0) return 0;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_BENCH:
        g_benchSeen++;
        return 0;
    case WM_BENCH2:
        return 0;
    case WM_FLOOD:
        Spin(0.2);
        InterlockedIncrement(&g_nFlood);
        return 0;
    case WM_SLOW:
        Spin(300.0);
        InterlockedIncrement(&g_nSlow);
        return 0;
    case WM_SENT:
        Spin(g_sentMs);
        InterlockedIncrement(&g_nSent);
        return 0;
    case WM_BLOCK:
        switch ((int)wp) {
        case BLOCK_CS:    WaitOnCriticalSection(); break;
        case BLOCK_MUTEX: WaitOnMutex(); break;
        case BLOCK_SEND:  WaitOnOtherThreadWindow(); break;
        case BLOCK_EVENT: WaitOnEvent(); break;
        case BLOCK_SLEEP: WaitBySleep(); break;
        case BLOCK_CPU:   BusyCompute(); break;
        case BLOCK_KINDS: DeadlockOnUiThread(); break;
        }
        InterlockedIncrement(&g_nBlock);
        return 0;
    case WM_JAM:
    case WM_JAM + 1:
    case WM_JAM + 2:
        Spin(1.0);
        InterlockedIncrement(&g_jamDone[msg - WM_JAM]);
        return 0;
    case WM_OVERFLOW:
        Spin(0.05);
        InterlockedIncrement(&g_nOverflow);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_FLOOD: g_flood = !g_flood; break;
        case ID_SLOW: g_slow = !g_slow; break;
        case ID_SENT: g_sent = !g_sent; break;
        case ID_IDLE: g_idle = !g_idle; break;
        case ID_OVERFLOW: PostOverflow(); break;
        case ID_BLOCK: g_block = !g_block; break;
        case ID_DEADLOCK: CloseHandle(CreateThread(NULL, 0, DeadlockThread, NULL, 0, NULL)); break;
        case ID_STOP: g_flood = g_slow = g_sent = g_idle = g_block = 0; break;
        case ID_EXIT: DestroyWindow(hwnd); break;
        }
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;
    case WM_TIMER:
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        wchar_t line[256];
        int y = 10;
        wsprintfW(line, L"PID %u  TID %u", GetCurrentProcessId(), GetCurrentThreadId());
        TextOutW(dc, 10, y, line, lstrlenW(line)); y += 22;
        wsprintfW(line, L"폭주 %s (처리 %d)   느린 핸들러 %s (처리 %d)", g_flood ? L"ON" : L"off", g_nFlood,
                  g_slow ? L"ON" : L"off", g_nSlow);
        TextOutW(dc, 10, y, line, lstrlenW(line)); y += 22;
        wsprintfW(line, L"Sent %s (처리 %d)   펌프 밖 작업 %s   한도 초과 처리 %d   post 실패 %d",
                  g_sent ? L"ON" : L"off", g_nSent, g_idle ? L"ON" : L"off", g_nOverflow, g_nPostFail);
        TextOutW(dc, 10, y, line, lstrlenW(line)); y += 22;
        wsprintfW(line, L"UI 스레드 붙잡기 %s (처리 %d)", g_block ? L"ON" : L"off", g_nBlock);
        TextOutW(dc, 10, y, line, lstrlenW(line));
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        g_quit = 1;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int show)
{
    QueryPerformanceFrequency(&g_freq);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const wchar_t* scenario = (argv && argc >= 2) ? argv[1] : L"";
    int seconds = (argv && argc >= 3) ? _wtoi(argv[2]) : 0;

    WNDCLASSW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"MqmTestTarget";
    RegisterClassW(&wc);
    wc.lpfnWndProc = PeerProc;
    wc.lpszClassName = L"MqmTestPeer";
    RegisterClassW(&wc);

    InitializeCriticalSection(&g_cs);
    InitializeCriticalSection(&g_csA);
    InitializeCriticalSection(&g_csB);
    g_mutex = CreateMutexW(NULL, FALSE, NULL);
    g_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_peerReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, PeerThread, NULL, 0, NULL));
    WaitForSingleObject(g_peerReady, 5000);

    HMENU menu = CreateMenu();
    HMENU sub = CreatePopupMenu();
    AppendMenuW(sub, MF_STRING, ID_FLOOD, L"폭주: WM_APP+1을 몰아서 post");
    AppendMenuW(sub, MF_STRING, ID_SLOW, L"느린 핸들러: WM_APP+2 처리에 300ms");
    AppendMenuW(sub, MF_STRING, ID_SENT, L"Sent 끼어들기: 다른 스레드가 SendMessage(WM_APP+3)");
    AppendMenuW(sub, MF_STRING, ID_IDLE, L"펌프 밖 작업: 메시지 사이에 150ms");
    AppendMenuW(sub, MF_STRING, ID_OVERFLOW, L"큐 한도 초과: 15,000건 post");
    AppendMenuW(sub, MF_STRING, ID_BLOCK, L"UI 스레드 붙잡기: 임계 영역 · 뮤텍스 · SendMessage · 이벤트 · Sleep · CPU (4초씩)");
    AppendMenuW(sub, MF_STRING, ID_DEADLOCK, L"교착: 3초 뒤 영영 멈춘다");
    AppendMenuW(sub, MF_SEPARATOR, 0, NULL);
    AppendMenuW(sub, MF_STRING, ID_STOP, L"모두 정지");
    AppendMenuW(sub, MF_STRING, ID_EXIT, L"끝내기");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub, L"시나리오");

    g_hwnd = CreateWindowW(L"MqmTestTarget", L"mqm 테스트 대상", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                           640, 200, NULL, menu, hInst, NULL);
    if (!g_hwnd) return 1;
    ShowWindow(g_hwnd, show);
    UpdateWindow(g_hwnd);

    if (!lstrcmpiW(scenario, L"flood") || !lstrcmpiW(scenario, L"mix")) g_flood = 1;
    if (!lstrcmpiW(scenario, L"slow") || !lstrcmpiW(scenario, L"mix")) g_slow = 1;
    if (!lstrcmpiW(scenario, L"sent") || !lstrcmpiW(scenario, L"mix")) g_sent = 1;
    if (!lstrcmpiW(scenario, L"sentslow")) {
        g_sent = 1;
        g_sentMs = 200.0;
    }
    if (!lstrcmpiW(scenario, L"idle")) g_idle = 1;
    {
        static const wchar_t* const kBlock[BLOCK_KINDS] = { L"block-cs", L"block-mutex", L"block-send", L"block-event",
                                                            L"block-sleep", L"block-cpu" };
        if (!lstrcmpiW(scenario, L"block")) g_block = 1;
        for (int k = 0; k < BLOCK_KINDS; k++)
            if (!lstrcmpiW(scenario, kBlock[k])) g_block = 2 + k;
    }
    if (!lstrcmpiW(scenario, L"deadlock")) CloseHandle(CreateThread(NULL, 0, DeadlockThread, NULL, 0, NULL));
    CloseHandle(CreateThread(NULL, 0, BlockThread, NULL, 0, NULL));
    bool overflow = !lstrcmpiW(scenario, L"overflow");
    if (seconds > 0) CloseHandle(CreateThread(NULL, 0, ExitThread_, (LPVOID)(UINT_PTR)seconds, 0, NULL));
    if (!lstrcmpiW(scenario, L"bench")) {
        SetTimer(g_hwnd, TIMER_PAINT, 50, NULL);
        return RunBench(argc >= 4 ? argv[3] : L"bench.txt");
    }
    SetTimer(g_hwnd, TIMER_PAINT, 500, NULL);
    if (!lstrcmpiW(scenario, L"phases")) {
        g_jamOn = 0;
        CloseHandle(CreateThread(NULL, 0, JamThread, NULL, 0, NULL));
        CloseHandle(CreateThread(NULL, 0, PhaseThread, NULL, 0, NULL));
    }
    if (!lstrcmpiW(scenario, L"jam")) {
        lstrcpynW(g_jamFile, argc >= 4 ? argv[3] : L"jam.txt", MAX_PATH);
        CloseHandle(CreateThread(NULL, 0, JamLogThread, NULL, 0, NULL));
        CloseHandle(CreateThread(NULL, 0, JamThread, NULL, 0, NULL));
    }

    HANDLE th[3];
    th[0] = CreateThread(NULL, 0, FloodThread, NULL, 0, NULL);
    th[1] = CreateThread(NULL, 0, SlowThread, NULL, 0, NULL);
    th[2] = CreateThread(NULL, 0, SentThread, NULL, 0, NULL);

    DWORD overflowAt = GetTickCount() + 3000;
    MSG msg;
    for (;;) {
        if (g_idle) {
            // PeekMessage 루프: 메시지가 없을 때 펌프 밖에서 작업한다.
            bool quit = false;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { quit = true; break; }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (quit) break;
            Spin(g_idleMs);
        } else {
            BOOL r = GetMessageW(&msg, NULL, 0, 0);
            if (r <= 0) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (overflow && (LONG)(GetTickCount() - overflowAt) >= 0) {
            overflow = false;
            PostOverflow();
        }
    }
    g_quit = 1;
    WaitForMultipleObjects(3, th, TRUE, 3000);
    return 0;
}
