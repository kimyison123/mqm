// mqmhook.cpp - 대상 프로세스 안에서 동작하는 훅 DLL
//
// 로드 경로: 모니터 exe가 대상 UI 스레드에 WH_GETMESSAGE 훅을 걸면 시스템이 이 DLL을 대상에 올린다.
// 측정 방식:
//   - GetMessage/PeekMessage 인라인 후킹 : 펌프가 다음 메시지를 요청한 시점(직전 메시지의 처리가 끝남)과
//                                          메시지를 꺼낸 시점. 대기 시간 = 현재 틱 - MSG.time
//   - WH_GETMESSAGE 훅                    : DLL을 대상에 올리는 용도. 연결된 뒤에는 모니터가 걷어 낸다
//                                          (메시지마다 커널을 거쳐 불리므로 부담이 크다). 인라인 후킹에 실패했거나
//                                          시스템 내부 루프까지 추적하는 옵션을 켰을 때만 남겨 두고 꺼낸 시점을 받는다.
//   - WH_CALLWNDPROC / WH_CALLWNDPROCRET  : 다른 스레드가 SendMessage로 보낸 메시지의 처리 시간 (옵션, 부담 큼)
//   - PostMessage 계열 인라인 후킹        : 프로세스 내 송신자(스레드, 호출 주소)
//
// 주의: 이 DLL은 대상 프로세스의 일부로 실행된다. MFC를 쓰지 않고, 정적 CRT로 빌드하며,
//       한 번 주입되면 대상이 끝날 때까지 언로드하지 않는다(인라인 훅의 복귀 주소가 DLL 안에 남기 때문).

#include <windows.h>
#include <stdint.h>
#include "../shared/mqm_shared.h"
#include "../third_party/minhook/include/MinHook.h"

#if defined(_MSC_VER)
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)
#define MQM_RETADDR() _ReturnAddress()
#else
#define MQM_RETADDR() __builtin_return_address(0)
#endif

#ifndef ERROR_NOT_ENOUGH_QUOTA
#define ERROR_NOT_ENOUGH_QUOTA 1816L
#endif

// ---------------------------------------------------------------------------------------------
// 전역 상태
// ---------------------------------------------------------------------------------------------
static HMODULE        g_hSelf;
static volatile LONG  g_attached;      // 세션이 살아 있으면 1
static DWORD          g_tid;           // 감시 대상 스레드
static MqmHeader*     g_hdr;           // 한 번 매핑하면 해제하지 않는다
static MqmRecord*     g_ring;
static DWORD          g_mapTid;        // g_hdr가 가리키는 매핑의 대상 스레드
static LONG           g_session;       // 마지막으로 연결한 세션 ID
static volatile LONG64 g_stackSeen[1024];  // 이미 보낸 호출 스택의 키 (세션마다 비운다)
static UINT           g_probeMsg;
static uint64_t       g_gapMinTicks;   // 이보다 짧은 GAP은 기록하지 않는다 (1ms)
static bool           g_mhReady;
static bool           g_pinned;
static uint32_t       g_hookMask;
static uint32_t       g_hookError;
static DWORD          g_lastAttachTry;
static DWORD          g_lastAliveCheck;

// 감시 대상 스레드에서만 건드리는 상태
struct CurMsg {
    bool     active;
    uint16_t depth;
    uint32_t hwnd, message, waitMs, flags;
    uint64_t wParam, lParam, start;
};
struct SentEnt {
    HWND     hwnd;
    UINT     msg;
    uint64_t wParam, lParam, start;
    uint16_t depth;
    uint32_t flags;
};
#define MQM_SENT_STACK 32
static CurMsg   g_cur;
static uint64_t g_gapStart;
static uint64_t g_pumpEnter;     // 지금 들어가 있는 펌프 호출의 시작 시각 (0 = 펌프 호출 안이 아님)
static uint64_t g_stallMinTicks; // 펌프 안 지연으로 기록하는 최소 길이 (1ms)
static uint64_t g_ticksPerMs;
static LONG     g_whDequeues;    // WH_GETMESSAGE 훅이 알려 준 꺼냄 횟수 (인라인 경로와 겹치지 않게 하는 용도)
static LONG     g_dispatchDepth;
static SentEnt  g_sent[MQM_SENT_STACK];
static int      g_sentTop;

// 원본 함수 포인터
static BOOL    (WINAPI* g_oGetMessageW)(LPMSG, HWND, UINT, UINT);
static BOOL    (WINAPI* g_oGetMessageA)(LPMSG, HWND, UINT, UINT);
static BOOL    (WINAPI* g_oPeekMessageW)(LPMSG, HWND, UINT, UINT, UINT);
static BOOL    (WINAPI* g_oPeekMessageA)(LPMSG, HWND, UINT, UINT, UINT);
static LRESULT (WINAPI* g_oDispatchMessageW)(const MSG*);
static LRESULT (WINAPI* g_oDispatchMessageA)(const MSG*);
static BOOL    (WINAPI* g_oPostMessageW)(HWND, UINT, WPARAM, LPARAM);
static BOOL    (WINAPI* g_oPostMessageA)(HWND, UINT, WPARAM, LPARAM);
static BOOL    (WINAPI* g_oPostThreadMessageW)(DWORD, UINT, WPARAM, LPARAM);
static BOOL    (WINAPI* g_oPostThreadMessageA)(DWORD, UINT, WPARAM, LPARAM);
static DWORD   (WINAPI* g_oMsgWaitEx)(DWORD, const HANDLE*, DWORD, DWORD, DWORD);
static DWORD   (WINAPI* g_oMsgWait)(DWORD, const HANDLE*, BOOL, DWORD, DWORD);
static BOOL    (WINAPI* g_oWaitMessage)(void);

// ---------------------------------------------------------------------------------------------
// 기록
// ---------------------------------------------------------------------------------------------
static inline uint64_t Qpc()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (uint64_t)t.QuadPart;
}

static inline bool IsMon()
{
    return g_attached && GetCurrentThreadId() == g_tid;
}

// 여러 스레드가 동시에 호출할 수 있다 (POST 레코드). 슬롯은 일련번호로 나눠 갖는다.
static void Emit(const MqmRecord& src)
{
    MqmHeader* h = g_hdr;
    MqmRecord* ring = g_ring;
    if (!h || !ring) return;
    LONG64 seq = InterlockedIncrement64(&h->writeSeq);
    MqmRecord* slot = &ring[(uint64_t)(seq - 1) & MQM_RING_MASK];
    InterlockedExchange64(&slot->seq, 0);  // 쓰는 중임을 표시
    slot->qpc = src.qpc;
    slot->dur = src.dur;
    slot->wParam = src.wParam;
    slot->lParam = src.lParam;
    slot->c1 = src.c1;
    slot->c2 = src.c2;
    slot->hwnd = src.hwnd;
    slot->message = src.message;
    slot->waitMs = src.waitMs;
    slot->tid = src.tid;
    slot->type = src.type;
    slot->depth = src.depth;
    slot->flags = src.flags;
    InterlockedExchange64(&slot->seq, seq);  // 완료
}

static void ZeroRec(MqmRecord& r)
{
    r.seq = 0; r.qpc = 0; r.dur = 0; r.wParam = 0; r.lParam = 0; r.c1 = 0; r.c2 = 0;
    r.hwnd = 0; r.message = 0; r.waitMs = 0; r.tid = 0; r.type = 0; r.depth = 0; r.flags = 0;
}

// 펌프 밖 시간의 시작을 기록한다 (0 = 끝). 모니터가 볼 수 있게 헤더에도 적는다.
static inline void SetGap(uint64_t start)
{
    if (g_gapStart == start) return;
    g_gapStart = start;
    if (g_hdr) g_hdr->gapStartQpc = (LONG64)start;
}

static void ResetThreadState()
{
    g_cur.active = false;
    SetGap(0);
    g_pumpEnter = 0;
    g_dispatchDepth = 0;
    g_sentTop = 0;
    if (g_hdr) g_hdr->sentStartQpc = 0;
}

// ---------------------------------------------------------------------------------------------
// 연결 / 해제
// ---------------------------------------------------------------------------------------------
static bool AliveExists()
{
    wchar_t name[64];
    MqmAliveName(name, 64, GetCurrentProcessId(), g_tid);
    HANDLE h = OpenEventW(SYNCHRONIZE, FALSE, name);
    if (!h) {
        // 권한 문제로 못 여는 경우는 살아 있는 것으로 본다.
        return GetLastError() != ERROR_FILE_NOT_FOUND;
    }
    CloseHandle(h);
    return true;
}

static void DoDetach(bool writeState)
{
    InterlockedExchange(&g_attached, 0);
    if (g_mhReady) MH_DisableHook(MH_ALL_HOOKS);
    ResetThreadState();
    if (g_hdr) {
        InterlockedExchange(&g_hdr->curActive, 0);
        if (writeState) InterlockedExchange(&g_hdr->state, MQM_STATE_DETACHED);
    }
}

static void SetupHooks();

static void TryAttach(DWORD tid)
{
    DWORD now = GetTickCount();
    if (g_lastAttachTry && now - g_lastAttachTry < 200) return;
    g_lastAttachTry = now ? now : 1;

    // 매핑 핸들은 닫지 않는다. 핸들이 남아 있어야 이름이 유지되고, exe가 다시 연결할 때
    // 같은 매핑을 열어 이 DLL이 가진 뷰와 같은 메모리를 쓰게 된다.
    HANDLE hMapNew = NULL;
    MqmHeader* h = (g_hdr && g_mapTid == tid) ? g_hdr : NULL;
    if (!h) {
        wchar_t name[64];
        MqmShmName(name, 64, GetCurrentProcessId(), tid);
        hMapNew = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name);
        if (!hMapNew) return;
        void* p = MapViewOfFile(hMapNew, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, MQM_SHM_BYTES);
        if (!p) {
            CloseHandle(hMapNew);
            return;
        }
        h = (MqmHeader*)p;
    }
    if (h->magic != MQM_MAGIC || h->version != MQM_VERSION ||
        h->headerBytes != MQM_HEADER_BYTES || h->recordBytes != sizeof(MqmRecord) ||
        h->ringSize != MQM_RING_SIZE || h->targetTid != tid) {
        if (h != g_hdr) {
            UnmapViewOfFile(h);
            CloseHandle(hMapNew);
        }
        return;
    }
    if (h == g_hdr && h->sessionId == g_session) return;  // 이미 끝낸 세션

    // 한 번 주입되면 대상이 끝날 때까지 남는다.
    if (!g_pinned) {
        HMODULE dummy;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                               (LPCWSTR)(void*)&TryAttach, &dummy)) {
            g_pinned = true;
        } else {
            if (h != g_hdr) {
                UnmapViewOfFile(h);
                CloseHandle(hMapNew);
            }
            return;  // 고정하지 못하면 인라인 후킹을 하지 않는다
        }
    }

    g_hdr = h;
    g_ring = MqmRing(h);
    g_mapTid = tid;
    g_tid = tid;
    g_session = h->sessionId;
    g_probeMsg = h->probeMsg;
    for (int i = 0; i < 1024; i++) InterlockedExchange64(&g_stackSeen[i], 0);
    g_ticksPerMs = (uint64_t)(h->qpcFreq / 1000);
    if (g_ticksPerMs == 0) g_ticksPerMs = 1;
    g_gapMinTicks = g_ticksPerMs;
    g_stallMinTicks = g_ticksPerMs;
    g_lastAliveCheck = GetTickCount();
    ResetThreadState();

    SetupHooks();
    h->hookMask = g_hookMask;
    h->hookError = g_hookError;

    InterlockedExchange64(&h->cntStartQpc, (LONG64)Qpc());
    InterlockedExchange(&g_attached, 1);
    InterlockedExchange(&h->state, MQM_STATE_ATTACHED);
}

// 감시 대상 스레드에서 호출. 해제 명령, 세션 교체, exe 종료를 확인한다.
static void CheckSession()
{
    MqmHeader* h = g_hdr;
    if (h->sessionId != g_session) {  // exe가 같은 매핑으로 새 세션을 시작했다
        DoDetach(false);
        g_lastAttachTry = 0;
        return;
    }
    if (h->command == MQM_CMD_DETACH) {
        DoDetach(true);
        return;
    }
    DWORD now = GetTickCount();
    if (now - g_lastAliveCheck >= 1000) {
        g_lastAliveCheck = now;
        if (!AliveExists()) DoDetach(true);
    }
}

// ---------------------------------------------------------------------------------------------
// 감시 대상 스레드: 메시지 처리 시간
// ---------------------------------------------------------------------------------------------
static void CloseCur(uint64_t now, uint32_t extraFlags)
{
    MqmRecord r;
    ZeroRec(r);
    r.type = MQM_REC_MSG;
    r.qpc = g_cur.start;
    r.dur = now - g_cur.start;
    r.hwnd = g_cur.hwnd;
    r.message = g_cur.message;
    r.wParam = g_cur.wParam;
    r.lParam = g_cur.lParam;
    r.waitMs = g_cur.waitMs;
    r.depth = g_cur.depth;
    r.flags = g_cur.flags | extraFlags;
    g_cur.active = false;
    InterlockedExchange(&g_hdr->curActive, 0);
    Emit(r);
}

// 펌프가 다음 메시지를 요청했다(또는 대기에 들어간다). 직전 메시지의 처리가 끝난 시점이다.
static void PumpEnter()
{
    CheckSession();
    if (!g_attached) return;
    uint64_t now = Qpc();
    if (g_cur.active) {
        CloseCur(now, 0);
    } else if (g_gapStart) {
        uint64_t d = now - g_gapStart;
        if (d >= g_gapMinTicks) {
            MqmRecord r;
            ZeroRec(r);
            r.type = MQM_REC_GAP;
            r.qpc = g_gapStart;
            r.dur = d;
            r.depth = (uint16_t)(g_dispatchDepth + g_sentTop);
            Emit(r);
        }
    }
    SetGap(0);
    g_pumpEnter = now;
}

// 펌프 호출에서 돌아왔다. 꺼낸 메시지가 없으면 여기서부터는 "펌프 밖 시간"이다.
static void PumpLeave()
{
    if (!g_attached) return;
    g_pumpEnter = 0;
    if (!g_cur.active) SetGap(Qpc());
}

// PostMessage로 큐에 들어가는 메시지인지. 입력, 타이머, 그리기는 필요할 때 만들어지는 메시지라
// MSG.time이 "큐에 들어간 시각"이라고 믿을 수 없다.
static inline bool IsPostedKind(UINT msg)
{
    if (msg == WM_TIMER || msg == WM_PAINT || msg == 0x0118 /* WM_SYSTIMER */ || msg == WM_QUIT) return false;
    if (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) return false;
    if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) return false;
    if (msg >= 0x00A0 && msg <= 0x00AD) return false;  // WM_NCMOUSEMOVE ~ WM_NCXBUTTONDBLCLK
    if (msg == 0x00FF /* WM_INPUT */ || (msg >= 0x0240 && msg <= 0x024F) /* 터치, 포인터 */) return false;
    return true;
}

// 메시지 1건을 큐에서 꺼냈다 (인라인 후킹한 펌프 함수가 돌아올 때, 또는 WH_GETMESSAGE 훅에서 호출).
static void OnDequeue(MSG* m)
{
    MqmHeader* h = g_hdr;
    uint64_t now = Qpc();

    DWORD tick = GetTickCount();
    DWORD wait = tick - (DWORD)m->time;
    // 시각이 앞서 있으면 0으로 본다. WM_QUIT은 큐에 들어 있던 메시지가 아니다.
    if (wait > 0x7FFFFFFFu || m->message == WM_QUIT || m->time == 0) wait = 0;

    // 이 메시지가 큐에서 기다리는 동안 스레드는 펌프 호출 안에 있었다. 한가했다면 바로 꺼냈을 것이므로
    // 그 시간은 펌프 호출 안에서 다른 일(다른 스레드가 보낸 메시지 처리 등)에 붙잡혀 있던 시간이다.
    // 보낸 시각을 믿을 수 있는 메시지만 근거로 삼는다: 프로브(모니터가 보낸 시각을 정확히 안다)와 post된 메시지.
    // Sent 추적을 켰으면 그쪽이 정확히 재므로 여기서는 기록하지 않는다.
    bool isProbe = (m->message == g_probeMsg && m->hwnd == NULL && g_probeMsg != 0);
    if (g_pumpEnter && !(h->options & MQM_OPT_SENT)) {
        uint64_t inPump = now - g_pumpEnter;
        uint64_t waited = 0;
        if (isProbe) {
            MqmProbeSlot* ps = &h->probes[(uint32_t)m->wParam % MQM_PROBE_SLOTS];
            uint64_t postQpc = (uint64_t)ps->postQpc;
            if ((LONG)m->wParam == ps->id && postQpc && now > postQpc) waited = now - postQpc;
        } else if (wait > 16 && IsPostedKind(m->message)) {
            waited = (uint64_t)(wait - 16) * g_ticksPerMs;  // MSG.time의 단위(최대 16ms)만큼 덜 잡는다
        }
        uint64_t stall = inPump < waited ? inPump : waited;
        if (stall >= g_stallMinTicks) {
            MqmRecord r;
            ZeroRec(r);
            r.type = MQM_REC_GAP;
            r.qpc = now - stall;
            r.dur = stall;
            r.message = MQM_GAP_INPUMP;
            r.flags = MQM_F_INPUMP;
            r.depth = (uint16_t)(g_dispatchDepth + g_sentTop);
            Emit(r);
        }
    }
    g_pumpEnter = 0;  // 같은 펌프 호출에서 두 번 기록하지 않는다

    if (isProbe) {
        MqmProbeSlot* ps = &h->probes[(uint32_t)m->wParam % MQM_PROBE_SLOTS];
        if ((LONG)m->wParam == ps->id) {
            MqmRecord r;
            ZeroRec(r);
            uint64_t postQpc = (uint64_t)ps->postQpc;
            LONG64 depth = h->dequeueCount - ps->postCount;
            r.type = MQM_REC_PROBE;
            r.qpc = postQpc;
            r.dur = now > postQpc ? now - postQpc : 0;
            r.wParam = depth > 0 ? (uint64_t)depth : 0;
            r.lParam = (uint64_t)(LONG)m->wParam;
            Emit(r);
        }
        m->message = WM_NULL;  // 대상이 프로브를 보지 못하게 한다
        m->wParam = 0;
        m->lParam = 0;
        return;
    }

    if (g_cur.active) CloseCur(now, MQM_F_NOPUMPMARK);


    g_cur.active = true;
    g_cur.hwnd = (uint32_t)(uintptr_t)m->hwnd;
    g_cur.message = m->message;
    g_cur.wParam = (uint64_t)m->wParam;
    g_cur.lParam = (uint64_t)m->lParam;
    g_cur.waitMs = wait;
    g_cur.start = now;
    g_cur.depth = (uint16_t)(g_dispatchDepth + g_sentTop);
    g_cur.flags = m->hwnd ? 0 : MQM_F_THREADMSG;
    SetGap(0);

    InterlockedIncrement64(&h->dequeueCount);
    h->curMessage = g_cur.message;
    h->curHwnd = g_cur.hwnd;
    h->curDepth = g_cur.depth;
    InterlockedExchange64(&h->curStartQpc, (LONG64)now);
    InterlockedExchange(&h->curActive, 1);
}

// GetMessage/PeekMessage가 돌아왔다. 메시지를 꺼냈으면 여기서 기록한다.
// WH_GETMESSAGE 훅이 걸려 있으면 그쪽이 먼저 알려 주므로(seen이 달라짐) 다시 기록하지 않는다.
static void PumpReturn(bool gotMessage, MSG* m, LONG seen)
{
    if (!g_attached) return;
    if (gotMessage && m && g_whDequeues == seen) {
        DWORD e = GetLastError();
        OnDequeue(m);
        SetLastError(e);
    }
    PumpLeave();
}

// ---------------------------------------------------------------------------------------------
// 윈도우 훅 프로시저 (exe가 SetWindowsHookEx로 설치)
// ---------------------------------------------------------------------------------------------
// 같은 훅이 체인에 두 번 걸려 있어도(비정상 종료한 모니터가 남긴 훅 등) 한 번만 처리한다.
// 두 번째 호출은 첫 번째 호출의 CallNextHookEx 안에서 들어온다.
static DWORD g_inGetMsg, g_inCallWnd, g_inCallRet;  // 처리 중인 스레드 ID

extern "C" LRESULT CALLBACK MqmGetMsgProc(int code, WPARAM wParam, LPARAM lParam)
{
    DWORD tid = GetCurrentThreadId();
    if (code != HC_ACTION || g_inGetMsg == tid) return CallNextHookEx(NULL, code, wParam, lParam);
    if (g_attached && tid == g_tid) CheckSession();
    if (!g_attached) TryAttach(tid);
    if (!(g_attached && tid == g_tid)) return CallNextHookEx(NULL, code, wParam, lParam);
    if (wParam & PM_REMOVE) {
        g_whDequeues++;
        OnDequeue((MSG*)lParam);
    }
    g_inGetMsg = tid;
    LRESULT r = CallNextHookEx(NULL, code, wParam, lParam);
    g_inGetMsg = 0;
    return r;
}

// 다른 스레드가 보낸 메시지만 기록한다.
// 훅의 wParam은 "같은 스레드가 보냈는지"를 나타내지만, 문서(같은 스레드면 0이 아님)와 실제 Windows 동작
// (다른 스레드면 0이 아님)이 반대다. 그래서 값의 의미를 가정하지 않고 InSendMessageEx로 확인한다.
// 스레드 간 메시지를 처리 중이 아닐 때(ISMEX_NOSEND) 들어온 호출은 확실히 같은 스레드가 보낸 것이므로
// 그때의 wParam으로 의미를 알아낸다.
static int g_cwpSameNonzero = -1;  // -1: 아직 모름, 0: 같은 스레드면 0, 1: 같은 스레드면 0이 아님

static bool IsInterThreadCall(WPARAM wParam)
{
    if (InSendMessageEx(NULL) == ISMEX_NOSEND) {
        if (g_cwpSameNonzero < 0) g_cwpSameNonzero = wParam ? 1 : 0;
        return false;
    }
    // 의미를 알기 전에는 가장 바깥 호출만 스레드 간 메시지로 본다 (그 안의 호출은 처리기가 보낸 것).
    if (g_cwpSameNonzero < 0) return g_sentTop == 0;
    return g_cwpSameNonzero ? (wParam == 0) : (wParam != 0);
}

static bool IsInterThreadRet(WPARAM wParam)
{
    if (g_cwpSameNonzero < 0) return true;
    return g_cwpSameNonzero ? (wParam == 0) : (wParam != 0);
}

extern "C" LRESULT CALLBACK MqmCallWndProc(int code, WPARAM wParam, LPARAM lParam)
{
    DWORD tid = GetCurrentThreadId();
    if (code != HC_ACTION || !IsMon() || g_inCallWnd == tid) return CallNextHookEx(NULL, code, wParam, lParam);
    if ((g_hdr->options & MQM_OPT_SENT) && IsInterThreadCall(wParam)) {
        const CWPSTRUCT* c = (const CWPSTRUCT*)lParam;
        if (g_sentTop < MQM_SENT_STACK) {
            SentEnt& e = g_sent[g_sentTop];
            e.hwnd = c->hwnd;
            e.msg = c->message;
            e.wParam = (uint64_t)c->wParam;
            e.lParam = (uint64_t)c->lParam;
            e.depth = (uint16_t)(g_dispatchDepth + g_sentTop);
            e.flags = g_cur.active ? MQM_F_INHANDLER : 0;
            e.start = Qpc();
            if (g_sentTop == 0) g_hdr->sentStartQpc = (LONG64)e.start;
            g_sentTop++;
        }
    }
    g_inCallWnd = tid;
    LRESULT r = CallNextHookEx(NULL, code, wParam, lParam);
    g_inCallWnd = 0;
    return r;
}

extern "C" LRESULT CALLBACK MqmCallWndRetProc(int code, WPARAM wParam, LPARAM lParam)
{
    DWORD tid = GetCurrentThreadId();
    if (code != HC_ACTION || !IsMon() || g_inCallRet == tid) return CallNextHookEx(NULL, code, wParam, lParam);
    if (g_sentTop > 0 && IsInterThreadRet(wParam)) {
        const CWPRETSTRUCT* c = (const CWPRETSTRUCT*)lParam;
        // 위에서부터 같은 (hwnd, message)를 찾는다. 중간에 짝이 안 맞은 항목은 버린다.
        for (int i = g_sentTop - 1; i >= 0; i--) {
            if (g_sent[i].hwnd == c->hwnd && g_sent[i].msg == c->message) {
                const SentEnt& e = g_sent[i];
                MqmRecord r;
                ZeroRec(r);
                r.type = MQM_REC_SENT;
                r.qpc = e.start;
                r.dur = Qpc() - e.start;
                r.hwnd = (uint32_t)(uintptr_t)e.hwnd;
                r.message = e.msg;
                r.wParam = e.wParam;
                r.lParam = e.lParam;
                r.depth = e.depth;
                r.flags = e.flags;
                g_sentTop = i;
                if (i == 0) g_hdr->sentStartQpc = 0;
                Emit(r);
                break;
            }
        }
    }
    g_inCallRet = tid;
    LRESULT r = CallNextHookEx(NULL, code, wParam, lParam);
    g_inCallRet = 0;
    return r;
}

// ---------------------------------------------------------------------------------------------
// 인라인 훅: 펌프
// ---------------------------------------------------------------------------------------------
static BOOL WINAPI Hook_GetMessageW(LPMSG m, HWND h, UINT a, UINT b)
{
    if (!IsMon()) return g_oGetMessageW(m, h, a, b);
    PumpEnter();
    LONG seen = g_whDequeues;
    BOOL r = g_oGetMessageW(m, h, a, b);
    PumpReturn(r != -1, m, seen);
    return r;
}
static BOOL WINAPI Hook_GetMessageA(LPMSG m, HWND h, UINT a, UINT b)
{
    if (!IsMon()) return g_oGetMessageA(m, h, a, b);
    PumpEnter();
    LONG seen = g_whDequeues;
    BOOL r = g_oGetMessageA(m, h, a, b);
    PumpReturn(r != -1, m, seen);
    return r;
}
static BOOL WINAPI Hook_PeekMessageW(LPMSG m, HWND h, UINT a, UINT b, UINT f)
{
    if (!IsMon()) return g_oPeekMessageW(m, h, a, b, f);
    PumpEnter();
    LONG seen = g_whDequeues;
    BOOL r = g_oPeekMessageW(m, h, a, b, f);
    PumpReturn(r && (f & PM_REMOVE), m, seen);
    return r;
}
static BOOL WINAPI Hook_PeekMessageA(LPMSG m, HWND h, UINT a, UINT b, UINT f)
{
    if (!IsMon()) return g_oPeekMessageA(m, h, a, b, f);
    PumpEnter();
    LONG seen = g_whDequeues;
    BOOL r = g_oPeekMessageA(m, h, a, b, f);
    PumpReturn(r && (f & PM_REMOVE), m, seen);
    return r;
}
// 메시지를 기다리는 호출도 펌프로 취급한다. 그러지 않으면 대기 시간이 "펌프 밖 시간"으로 잡힌다.
static DWORD WINAPI Hook_MsgWaitEx(DWORD n, const HANDLE* hs, DWORD ms, DWORD mask, DWORD flags)
{
    bool mon = IsMon();
    if (mon) PumpEnter();
    DWORD r = g_oMsgWaitEx(n, hs, ms, mask, flags);
    if (mon) { DWORD e = GetLastError(); PumpLeave(); SetLastError(e); }
    return r;
}
static DWORD WINAPI Hook_MsgWait(DWORD n, const HANDLE* hs, BOOL all, DWORD ms, DWORD mask)
{
    bool mon = IsMon();
    if (mon) PumpEnter();
    DWORD r = g_oMsgWait(n, hs, all, ms, mask);
    if (mon) { DWORD e = GetLastError(); PumpLeave(); SetLastError(e); }
    return r;
}
static BOOL WINAPI Hook_WaitMessage(void)
{
    bool mon = IsMon();
    if (mon) PumpEnter();
    BOOL r = g_oWaitMessage();
    if (mon) { DWORD e = GetLastError(); PumpLeave(); SetLastError(e); }
    return r;
}

// 중첩 깊이 계산용
static LRESULT WINAPI Hook_DispatchMessageW(const MSG* m)
{
    bool mon = IsMon();
    if (mon) g_dispatchDepth++;
    LRESULT r = g_oDispatchMessageW(m);
    if (mon && IsMon() && g_dispatchDepth > 0) g_dispatchDepth--;
    return r;
}
static LRESULT WINAPI Hook_DispatchMessageA(const MSG* m)
{
    bool mon = IsMon();
    if (mon) g_dispatchDepth++;
    LRESULT r = g_oDispatchMessageA(m);
    if (mon && IsMon() && g_dispatchDepth > 0) g_dispatchDepth--;
    return r;
}

// ---------------------------------------------------------------------------------------------
// 인라인 훅: 송신자 추적
// ---------------------------------------------------------------------------------------------
// 호출 스택에서 c2 위의 부분을 보낸다. 같은 호출 위치는 세션마다 한 번만 보내므로 평소 부담은 키 비교뿐이다.
static void EmitStackTail(void* caller, uint64_t c0, uint64_t c1, uint64_t c2)
{
    uint64_t key = MqmStackKey(c0, c1, c2);
    volatile LONG64* slot = &g_stackSeen[(key >> 20) & 1023];
    if ((uint64_t)InterlockedExchange64(slot, (LONG64)key) == key) return;

    void* frames[48];
    USHORT n = RtlCaptureStackBackTrace(0, 48, frames, NULL);
    USHORT at = n;
    for (USHORT i = 0; i < n; i++) {
        if (frames[i] == caller) {
            at = i;
            break;
        }
    }
    USHORT next = (USHORT)(at + 3);  // caller, c1, c2 다음부터
    for (uint16_t part = 0; part < MQM_STACK_MAX_RECS && next < n; part++) {
        uint64_t f[MQM_STACK_PER_REC];
        for (int k = 0; k < MQM_STACK_PER_REC; k++) f[k] = next < n ? (uint64_t)(uintptr_t)frames[next++] : 0;
        MqmRecord s;
        ZeroRec(s);
        s.type = MQM_REC_STACK;
        s.qpc = Qpc();
        s.dur = key;
        s.depth = part;
        MqmStackPut(&s, f);
        Emit(s);
    }
}

// 성공한 post를 메시지 ID별로 센다. 여러 스레드가 동시에 부른다.
static inline void CountPost(MqmHeader* h, UINT msg)
{
    LONG key = (LONG)(msg + 1);
    uint32_t i = MqmPostCntIndex(msg);
    for (int n = 0; n < MQM_POSTCNT_TRIES; n++, i = (i + 1) & (MQM_POSTCNT_SLOTS - 1)) {
        MqmPostCnt* c = &h->postCnt[i];
        LONG k = c->key;
        if (k == 0) k = InterlockedCompareExchange(&c->key, key, 0);
        if (k == key || k == 0) {
            InterlockedIncrement(&c->ok);
            return;
        }
    }
    InterlockedIncrement(&h->postCntOther);
}

// post 호출 1건. 감시 중인 스레드로 가는 것만 본다. 성공한 것은 항상 세고, 송신자 추적이 켜져 있으면 기록도 남긴다.
static void OnPost(HWND hwnd, DWORD threadId, bool threadPost, UINT msg, WPARAM wp, LPARAM lp,
                   BOOL ok, DWORD err, void* caller)
{
    MqmHeader* h = g_hdr;
    if (!h) return;
    bool trace = (h->options & MQM_OPT_POSTTRACE) != 0;
    bool mark = msg != 0 && (LONG)msg == h->markMsg;
    if (!ok && !trace && !mark) return;
    DWORD self = GetCurrentThreadId();
    DWORD target;
    if (threadPost) {
        target = threadId;
    } else if (hwnd == NULL) {
        target = self;  // PostMessage(NULL, ...)은 현재 스레드의 큐로 들어간다
    } else if (hwnd == HWND_BROADCAST) {
        return;
    } else {
        target = GetWindowThreadProcessId(hwnd, NULL);
    }
    if (target != g_tid || msg == g_probeMsg) return;
    if (ok) CountPost(h, msg);
    // 구간 표시 메시지: 보낸 순간을 따로 알린다. 큐가 밀려 있어도 구간이 "보낸 시각"에서 바로 나뉜다.
    // 큐가 가득 차서 보내기에 실패해도 알린다 (큐가 막혔을 때가 구간을 가장 나누고 싶은 때다).
    if (mark) {
        MqmRecord m;
        ZeroRec(m);
        m.type = MQM_REC_MARK;
        m.qpc = Qpc();
        m.hwnd = (uint32_t)(uintptr_t)hwnd;
        m.message = msg;
        m.wParam = (uint64_t)wp;
        m.lParam = (uint64_t)lp;
        m.tid = self;
        Emit(m);
    }
    if (!trace) return;

    MqmRecord r;
    ZeroRec(r);
    r.type = MQM_REC_POST;
    r.qpc = Qpc();
    r.hwnd = (uint32_t)(uintptr_t)hwnd;
    r.message = msg;
    r.wParam = (uint64_t)wp;
    r.lParam = (uint64_t)lp;
    r.tid = self;
    r.dur = (uint64_t)(uintptr_t)caller;
    if (threadPost) r.flags |= MQM_F_THREADPOST;
    if (!ok) {
        r.flags |= MQM_F_POSTFAILED;
        if (err == ERROR_NOT_ENOUGH_QUOTA) r.flags |= MQM_F_QUOTA;
        InterlockedIncrement64(&h->postFailCount);
    }

    // 호출 주소 위로 두 단계를 더 기록한다.
    void* frames[16];
    USHORT n = RtlCaptureStackBackTrace(0, 16, frames, NULL);
    for (USHORT i = 0; i < n; i++) {
        if (frames[i] == caller) {
            if (i + 1 < n) r.c1 = (uint64_t)(uintptr_t)frames[i + 1];
            if (i + 2 < n) r.c2 = (uint64_t)(uintptr_t)frames[i + 2];
            break;
        }
    }
    InterlockedIncrement64(&h->postCount);
    Emit(r);
    if (r.c2 != 0) EmitStackTail(caller, r.dur, r.c1, r.c2);
}

static BOOL WINAPI Hook_PostMessageW(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    void* caller = MQM_RETADDR();
    BOOL r = g_oPostMessageW(hwnd, msg, wp, lp);
    if (g_attached) {
        DWORD e = GetLastError();
        OnPost(hwnd, 0, false, msg, wp, lp, r, e, caller);
        SetLastError(e);
    }
    return r;
}
static BOOL WINAPI Hook_PostMessageA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    void* caller = MQM_RETADDR();
    BOOL r = g_oPostMessageA(hwnd, msg, wp, lp);
    if (g_attached) {
        DWORD e = GetLastError();
        OnPost(hwnd, 0, false, msg, wp, lp, r, e, caller);
        SetLastError(e);
    }
    return r;
}
static BOOL WINAPI Hook_PostThreadMessageW(DWORD tid, UINT msg, WPARAM wp, LPARAM lp)
{
    void* caller = MQM_RETADDR();
    BOOL r = g_oPostThreadMessageW(tid, msg, wp, lp);
    if (g_attached) {
        DWORD e = GetLastError();
        OnPost(NULL, tid, true, msg, wp, lp, r, e, caller);
        SetLastError(e);
    }
    return r;
}
static BOOL WINAPI Hook_PostThreadMessageA(DWORD tid, UINT msg, WPARAM wp, LPARAM lp)
{
    void* caller = MQM_RETADDR();
    BOOL r = g_oPostThreadMessageA(tid, msg, wp, lp);
    if (g_attached) {
        DWORD e = GetLastError();
        OnPost(NULL, tid, true, msg, wp, lp, r, e, caller);
        SetLastError(e);
    }
    return r;
}

// ---------------------------------------------------------------------------------------------
// 인라인 훅 설치
// ---------------------------------------------------------------------------------------------
static bool MakeHook(const char* name, void* detour, void** orig)
{
    MH_STATUS s = MH_CreateHookApi(L"user32", name, detour, orig);
    if (s == MH_OK || s == MH_ERROR_ALREADY_CREATED) return true;
    if (g_hookError == 0) g_hookError = (uint32_t)s;
    return false;
}

static void SetupHooks()
{
    if (!g_mhReady) {
        MH_STATUS s = MH_Initialize();
        if (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED) {
            g_hookError = (uint32_t)s;
            g_hookMask = 0;
            return;
        }
        g_mhReady = true;
        g_hookMask = 0;
        g_hookError = 0;

        bool a, b;
        a = MakeHook("GetMessageW", (void*)Hook_GetMessageW, (void**)&g_oGetMessageW);
        b = MakeHook("GetMessageA", (void*)Hook_GetMessageA, (void**)&g_oGetMessageA);
        if (a && b) g_hookMask |= MQM_HOOK_GETMESSAGE;
        a = MakeHook("PeekMessageW", (void*)Hook_PeekMessageW, (void**)&g_oPeekMessageW);
        b = MakeHook("PeekMessageA", (void*)Hook_PeekMessageA, (void**)&g_oPeekMessageA);
        if (a && b) g_hookMask |= MQM_HOOK_PEEKMESSAGE;
        a = MakeHook("DispatchMessageW", (void*)Hook_DispatchMessageW, (void**)&g_oDispatchMessageW);
        b = MakeHook("DispatchMessageA", (void*)Hook_DispatchMessageA, (void**)&g_oDispatchMessageA);
        if (a && b) g_hookMask |= MQM_HOOK_DISPATCH;
        a = MakeHook("PostMessageW", (void*)Hook_PostMessageW, (void**)&g_oPostMessageW);
        b = MakeHook("PostMessageA", (void*)Hook_PostMessageA, (void**)&g_oPostMessageA);
        if (a && b) g_hookMask |= MQM_HOOK_POSTMESSAGE;
        a = MakeHook("PostThreadMessageW", (void*)Hook_PostThreadMessageW, (void**)&g_oPostThreadMessageW);
        b = MakeHook("PostThreadMessageA", (void*)Hook_PostThreadMessageA, (void**)&g_oPostThreadMessageA);
        if (a && b) g_hookMask |= MQM_HOOK_POSTTHREAD;
        bool w1 = MakeHook("MsgWaitForMultipleObjectsEx", (void*)Hook_MsgWaitEx, (void**)&g_oMsgWaitEx);
        bool w2 = MakeHook("MsgWaitForMultipleObjects", (void*)Hook_MsgWait, (void**)&g_oMsgWait);
        bool w3 = MakeHook("WaitMessage", (void*)Hook_WaitMessage, (void**)&g_oWaitMessage);
        if (w1 && w2 && w3) g_hookMask |= MQM_HOOK_WAIT;
    }
    MH_STATUS s = MH_EnableHook(MH_ALL_HOOKS);
    if (s != MH_OK && g_hookError == 0) g_hookError = (uint32_t)s;
}

// ---------------------------------------------------------------------------------------------
BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_hSelf = hinst;
        DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}
