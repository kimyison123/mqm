// mqm_shared.h - 훅 DLL(대상 프로세스 안)과 모니터 exe가 함께 쓰는 공유 메모리 포맷
//
// 구조: [MqmHeader (4096바이트)] [MqmRecord x MQM_RING_SIZE]
// - 기록은 DLL만 쓰고 exe는 읽기만 한다 (명령/옵션 필드는 exe가 쓴다).
// - 링버퍼는 덮어쓰기 방식이다. exe가 늦으면 오래된 레코드를 잃고, 대상은 멈추지 않는다.
#pragma once

#include <windows.h>
#include <stdint.h>

#define MQM_MAGIC        0x314D514Du   // 'MQM1'
#define MQM_VERSION      4u
#define MQM_HEADER_BYTES 4096u
#define MQM_RING_BITS    17
#define MQM_RING_SIZE    (1u << MQM_RING_BITS)
#define MQM_RING_MASK    (MQM_RING_SIZE - 1u)

// 프로브용 등록 메시지 이름 (RegisterWindowMessage)
#define MQM_PROBE_MSG_NAME L"MQM_PROBE_5F1C2A"

// 레코드 종류
enum MqmRecType {
    MQM_REC_MSG   = 1,  // 큐에서 꺼낸 메시지 1건 (대기 시간 + 처리 시간)
    MQM_REC_SENT  = 2,  // 다른 스레드가 SendMessage로 보낸 메시지 1건
    MQM_REC_POST  = 3,  // 프로세스 내 PostMessage 호출 1건 (송신자 추적)
    MQM_REC_PROBE = 4,  // 프로브 도착 (큐 깊이 표본)
    MQM_REC_GAP   = 5,  // 메시지와 무관하게 펌프 밖에서 보낸 시간 (OnIdle 등)
    MQM_REC_STACK = 6,  // POST 호출 스택의 뒷부분 (호출 위치마다 한 번만 보낸다)
    MQM_REC_SAMPLE = 7, // 오래 걸리는 처리 도중에 모니터가 밖에서 채집한 호출 스택 (대상은 만들지 않는다)
    MQM_REC_POSTCNT = 8, // 어떤 구간에 성공한 post 수 (메시지 ID별). 모니터가 카운터 표를 읽어 만든다.
                        //   qpc = 구간 시작, dur = 구간 길이, message = ID, wParam = 건수
    // 아래 넷도 모니터가 만든다 (기록 파일에만 나온다). 앞의 셋은 바로 앞에 나온 SAMPLE에 붙는다.
    MQM_REC_SAMPLEINFO = 9,  // wParam = 앞 표본(또는 그 일의 시작)부터 지난 시간(µs), lParam = 그동안 UI 스레드가 쓴 CPU 시간(µs),
                             //   flags = MQM_SI_*
    MQM_REC_WAITNODE = 10,   // 대기 사슬의 한 마디: depth = 순서, hwnd = 프로세스 ID, tid = 스레드 ID,
                             //   message = 종류 | 상태 << 8, 이름은 dur, wParam, lParam, c1, c2에 UTF-16 20자
    MQM_REC_OWNERSTACK = 11, // UI 스레드가 기다리던 스레드의 호출 스택 (SAMPLE과 같은 모양, dur = 그 스레드 ID)
    MQM_REC_CPU = 12         // UI 스레드가 쓴 CPU 시간: qpc = 열 칸(1초)의 시작, flags = 잰 칸의 비트,
                             //   dur, wParam, lParam, c1, c2에 칸(100ms)마다 쓴 µs를 uint32 10개로
};

#define MQM_SI_DEADLOCK 0x0001u  // 대기 사슬이 돌아서 제자리로 온다 (교착 상태)
#define MQM_WAITNODE_NAME 20
#define MQM_CPU_PER_REC 10

// 레코드 플래그
#define MQM_F_THREADMSG   0x0001u  // hwnd가 NULL인 스레드 메시지
#define MQM_F_NOPUMPMARK  0x0002u  // 다음 메시지를 꺼낼 때 닫힘 (커널 내부 루프 등, 유휴 시간이 섞일 수 있음)
#define MQM_F_INHANDLER   0x0004u  // 다른 메시지 처리 도중에 끼어든 Sent 메시지
#define MQM_F_POSTFAILED  0x0008u  // PostMessage 실패
#define MQM_F_QUOTA       0x0010u  // 실패 원인이 큐 한도 초과 (ERROR_NOT_ENOUGH_QUOTA)
#define MQM_F_THREADPOST  0x0020u  // PostThreadMessage 호출
#define MQM_F_UNFINISHED  0x0080u  // 관찰을 마칠 때까지 끝나지 않은 일 (모니터가 대신 적는다. dur = 그때까지 걸린 시간)
#define MQM_F_INPUMP      0x0040u  // GAP: 펌프 호출 안에서 막혀 있던 시간 (다른 스레드가 보낸 메시지 처리 등)

// GAP 레코드의 message 칸 (집계를 나누는 용도)
#define MQM_GAP_OUTSIDE 0u  // 펌프 밖에서 보낸 시간
#define MQM_GAP_INPUMP  1u  // 펌프 호출 안에서 막혀 있던 시간

// 옵션 비트 (MqmHeader::options)
#define MQM_OPT_SENT      0x0001   // Sent 메시지 측정
#define MQM_OPT_POSTTRACE 0x0002   // PostMessage 송신자 추적

// 명령 (MqmHeader::command)
#define MQM_CMD_NONE   0
#define MQM_CMD_DETACH 1

// 상태 (MqmHeader::state)
#define MQM_STATE_NONE     0
#define MQM_STATE_ATTACHED 1
#define MQM_STATE_DETACHED 2

// 인라인 후킹 성공 여부 비트 (MqmHeader::hookMask)
#define MQM_HOOK_GETMESSAGE  0x0001u
#define MQM_HOOK_PEEKMESSAGE 0x0002u
#define MQM_HOOK_DISPATCH    0x0004u
#define MQM_HOOK_POSTMESSAGE 0x0008u
#define MQM_HOOK_POSTTHREAD  0x0010u
#define MQM_HOOK_WAIT        0x0020u  // MsgWaitForMultipleObjects(Ex), WaitMessage

#pragma pack(push, 8)

// 80바이트 고정. x86/x64 빌드에서 배치가 같다.
struct MqmRecord {
    LONG64   seq;         // 1부터 시작하는 일련번호. 레코드 내용을 다 쓴 뒤 마지막에 기록한다 (Interlocked로 접근).
    uint64_t qpc;         // MSG/SENT/GAP: 처리 시작 시각, POST: 호출 시각, PROBE: 프로브를 post한 시각
    uint64_t dur;         // MSG/SENT/GAP: 처리 시간, PROBE: 큐 지연 (QPC 틱). POST: 호출 주소 0
    uint64_t wParam;      // PROBE: 큐 깊이
    uint64_t lParam;
    uint64_t c1;          // POST: 호출 주소 1 (한 단계 위)
    uint64_t c2;          // POST: 호출 주소 2
    uint32_t hwnd;
    uint32_t message;
    uint32_t waitMs;      // MSG: 큐 대기 시간 = 꺼낸 시각 - MSG.time
    uint32_t tid;         // POST: 호출한 스레드
    uint16_t type;        // MqmRecType
    uint16_t depth;       // 꺼낸 시점의 중첩 깊이 (0 = 최상위 메시지 루프)
    uint32_t flags;       // MQM_F_*
};

// MQM_REC_STACK: POST 레코드에는 호출 주소가 3개(dur, c1, c2)만 들어가므로, 그 위의 주소는 따로 보낸다.
//   dur = 키(MqmStackKey), depth = 몇 번째 조각인지, 나머지 칸에 주소 6개.
#define MQM_STACK_PER_REC 6
#define MQM_STACK_MAX_RECS 2

// MQM_REC_SAMPLE: qpc = 채집한 시각, dur = 그때 하고 있던 일의 시작 시각, depth = 몇 번째 조각인지,
//   flags = 전체 주소 수, 나머지 칸에 주소 6개 (맨 앞이 그 순간 실행 중이던 곳).
#define MQM_SAMPLE_MAX_FRAMES 48

static inline uint64_t MqmStackKey(uint64_t c0, uint64_t c1, uint64_t c2)
{
    uint64_t h = c0 * 0x9E3779B97F4A7C15ull;
    h ^= c1 + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h ^= c2 + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h ? h : 1;
}

static inline void MqmStackPut(MqmRecord* r, const uint64_t* f)
{
    r->wParam = f[0];
    r->lParam = f[1];
    r->c1 = f[2];
    r->c2 = f[3];
    r->hwnd = (uint32_t)f[4];
    r->message = (uint32_t)(f[4] >> 32);
    r->waitMs = (uint32_t)f[5];
    r->tid = (uint32_t)(f[5] >> 32);
}

// MQM_REC_WAITNODE의 이름, MQM_REC_CPU의 값이 들어가는 40바이트 (dur부터 c2까지 이어져 있다)
static inline void* MqmPayload(MqmRecord* r) { return &r->dur; }
static inline const void* MqmPayloadC(const MqmRecord* r) { return &r->dur; }

static inline void MqmStackGet(const MqmRecord* r, uint64_t* f)
{
    f[0] = r->wParam;
    f[1] = r->lParam;
    f[2] = r->c1;
    f[3] = r->c2;
    f[4] = (uint64_t)r->hwnd | ((uint64_t)r->message << 32);
    f[5] = (uint64_t)r->waitMs | ((uint64_t)r->tid << 32);
}

// 프로브 1건의 정보 (exe가 쓰고 DLL이 읽는다). 큐가 밀려 있으면 여러 개가 동시에 큐에 들어 있을 수 있다.
#define MQM_PROBE_SLOTS 64
struct MqmProbeSlot {
    volatile LONG   id;         // 마지막에 쓴다
    uint32_t        pad;
    volatile LONG64 postQpc;    // 프로브를 post한 시각
    volatile LONG64 postCount;  // 그때의 dequeueCount
};

// 성공한 post 수 (메시지 ID별). 대상 안의 어느 스레드든 감시 중인 스레드로 post하면 올린다.
// 지금 큐에 무엇이 몇 건 있는지 추정하는 데 쓴다. 레코드를 만들지 않으므로 부담이 거의 없다.
#define MQM_POSTCNT_SLOTS 256
#define MQM_POSTCNT_TRIES 16          // 칸이 겹치면 이만큼까지 옆 칸을 본다
#define MQM_POSTCNT_OTHER 0xFFFFFFFFu // 표에 자리가 없어 따로 세지 못한 메시지를 뭉뚱그린 ID
struct MqmPostCnt {
    volatile LONG key;  // 메시지 ID + 1 (0 = 빈 칸). 한 번 정해지면 세션 동안 바뀌지 않는다.
    volatile LONG ok;   // 성공한 post 수 (32비트로 돌며, 읽는 쪽은 차이만 본다)
};
static inline uint32_t MqmPostCntIndex(uint32_t msg)
{
    return ((msg * 2654435761u) >> 16) & (MQM_POSTCNT_SLOTS - 1);
}

struct MqmHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t headerBytes;
    uint32_t recordBytes;
    uint32_t ringSize;
    uint32_t targetPid;
    uint32_t targetTid;
    uint32_t probeMsg;            // 등록 메시지 ID
    volatile LONG sessionId;      // exe가 연결할 때마다 바꾼다
    volatile LONG options;        // MQM_OPT_*
    volatile LONG command;        // MQM_CMD_*
    volatile LONG state;          // MQM_STATE_*
    uint32_t hookMask;            // MQM_HOOK_*
    uint32_t hookError;           // MinHook 오류 코드 (0 = 정상)
    int64_t  qpcFreq;
    volatile LONG64 writeSeq;     // 지금까지 할당된 레코드 수
    volatile LONG64 dequeueCount; // 큐에서 꺼낸 메시지 수 (프로브 제외)
    volatile LONG64 postCount;    // 추적된 PostMessage 호출 수
    volatile LONG64 postFailCount;// 그중 실패한 수
    // 현재 처리 중인 메시지 (핸들러가 멈춰 있을 때 exe가 표시)
    volatile LONG curActive;
    uint32_t curMessage;
    uint32_t curHwnd;
    uint32_t curDepth;
    volatile LONG64 curStartQpc;
    // 프로브 (exe가 쓰고 DLL이 읽는다). 프로브 ID를 MQM_PROBE_SLOTS로 나눈 나머지 칸을 쓴다.
    MqmProbeSlot probes[MQM_PROBE_SLOTS];
    // 메시지 처리 말고 스레드가 붙잡혀 있는 일의 시작 시각 (0 = 없음). 모니터가 스택을 채집할 때 본다.
    // 대상 쪽 부담을 줄이려고 잠금 없이 쓴다. 읽는 쪽은 두 번 읽어 같은 값인지 확인한다.
    volatile LONG64 gapStartQpc;   // 펌프 밖에서 보내는 시간
    volatile LONG64 sentStartQpc;  // 다른 스레드가 보낸 메시지 (가장 바깥 것)
    // 성공한 post 수
    volatile LONG64 cntStartQpc;   // DLL이 세기 시작한 시각
    volatile LONG   postCntOther;  // 표에 자리가 없던 메시지
    uint32_t        pad2;
    MqmPostCnt      postCnt[MQM_POSTCNT_SLOTS];
};

#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MqmRecord) == 80, "MqmRecord must be 80 bytes");
static_assert(sizeof(MqmHeader) <= MQM_HEADER_BYTES, "MqmHeader too large");
#endif

#define MQM_SHM_BYTES ((SIZE_T)MQM_HEADER_BYTES + (SIZE_T)MQM_RING_SIZE * sizeof(MqmRecord))

// 이름 규칙: 대상 pid/tid로 정해지므로 DLL이 별도 전달 없이 찾을 수 있다.
static inline void MqmShmName(wchar_t* buf, size_t cch, DWORD pid, DWORD tid)
{
    wsprintfW(buf, L"Local\\mqm_shm_%u_%u", (unsigned)pid, (unsigned)tid);
    (void)cch;
}
// exe가 살아 있는 동안만 존재하는 이벤트. DLL이 exe 종료를 감지하는 데 쓴다.
static inline void MqmAliveName(wchar_t* buf, size_t cch, DWORD pid, DWORD tid)
{
    wsprintfW(buf, L"Local\\mqm_alive_%u_%u", (unsigned)pid, (unsigned)tid);
    (void)cch;
}

static inline MqmRecord* MqmRing(MqmHeader* h)
{
    return (MqmRecord*)((BYTE*)h + MQM_HEADER_BYTES);
}
