// monitor.h - 세션 + 집계 + 읽기 스레드 + 프로브 + 자동 기록을 묶은 최상위 객체
#pragma once

#include "session.h"
#include "analyzer.h"
#include "symbols.h"
#include "logfile.h"
#include <set>
#include <deque>

namespace mqm {

const int kQueueLimit = 10000;  // 스레드당 posted 메시지 한도 (Windows 기본값)

struct MonitorConfig {
    SessionOptions opt;
    int      probeIntervalMs;  // 0이면 프로브를 보내지 않는다
    uint32_t thrWaitMs;        // 대기 시간 임계
    double   thrDurMs;         // 처리 시간 임계
    bool     autoCapture;      // 임계 초과 시 전후 구간을 파일로 저장
    int      preSec, postSec;
    int      maxCaptures;      // 한 세션에서 저장할 최대 파일 수
    bool     sampleStacks;     // 오래 걸리는 처리 도중에 호출 스택을 채집한다
    size_t   historyCap;       // 메모리에 유지할 레코드 수
    std::wstring captureDir;   // 비어 있으면 exe 폴더 아래 captures

    MonitorConfig()
        : probeIntervalMs(200), thrWaitMs(200), thrDurMs(50.0), autoCapture(true), preSec(5), postSec(3),
          maxCaptures(50), sampleStacks(true), historyCap(1000000) {}
};

struct LiveStatus {
    bool     running;        // 세션이 연결되어 있다
    bool     targetExited;
    bool     paused;
    bool     offline;        // 파일을 불러온 상태
    bool     curActive;      // 지금 처리 중인 메시지가 있다
    uint32_t curMessage;
    uint32_t curHwnd;
    double   curElapsedMs;
    bool     probePending;
    double   probePendingMs;        // 응답 없는 프로브를 보낸 지 지난 시간 (큐 지연의 하한)
    int64_t  probePendingDequeued;  // 그동안 꺼낸 메시지 수 (큐 깊이의 하한)
    bool     queueFull;             // 마지막 프로브가 큐 한도 초과로 실패했다
    uint64_t dequeueCount;
    uint64_t postCount, postFail;
    uint32_t hookMask;
    int      captureCount;
    bool     capturePending;
    bool     getMsgHook;            // WH_GETMESSAGE 훅이 걸려 있다 (부담이 큰 방식)
    uint64_t sampleCount;           // 채집한 스택 표본 수
    uint32_t sampleMaxStopUs;       // 채집하느라 대상 스레드를 멈춘 시간의 최댓값 / 합계
    uint64_t sampleSumStopUs;
};

class Monitor {
public:
    Monitor();
    ~Monitor();

    // Start/Stop/ApplyConfig는 같은 스레드(UI 스레드)에서 호출한다.
    bool Start(DWORD pid, DWORD tid, const MonitorConfig& cfg, std::wstring& err);
    void Stop();
    void ApplyConfig(const MonitorConfig& cfg);
    void SetPaused(bool paused);

    bool IsRunning() const { return m_running; }
    bool IsOffline() const { return m_offline; }
    LiveStatus GetStatus();
    std::wstring Warning() const { return m_sess.Warning(); }
    std::wstring TargetExe() const { return m_exe; }
    DWORD Pid() const { return m_pid; }
    DWORD Tid() const { return m_tid; }
    int Bits() const { return m_bits; }

    Analyzer& Data() { return m_an; }
    SymbolResolver& Symbols() { return m_sym; }
    const MonitorConfig& Config() const { return m_cfg; }

    // 메모리에 있는 전체 이력을 저장한다.
    bool SaveAll(const std::wstring& path, std::wstring& err);
    // 관찰을 마칠 때 부른다. 아직 끝나지 않은 일(영영 멈춘 처리 등)은 대상이 레코드를 보내지 못하므로
    // 지금까지 걸린 시간으로 '끝나지 않음' 레코드를 대신 적는다. Stop과 대상 종료 때는 알아서 한다.
    void MarkUnfinished();
    // 기록 파일을 불러온다 (연결 중이면 먼저 끊는다).
    bool LoadFile(const std::wstring& path, std::wstring& err);
    // 자동 기록으로 새로 만든 파일 목록을 가져간다.
    void TakeCaptures(std::vector<std::wstring>& out);

private:
    static DWORD WINAPI ThreadEntry(LPVOID p);
    void ThreadLoop();
    static DWORD WINAPI SampleEntry(LPVOID p);
    void SampleLoop();
    void PollPostCounts();
    void FillLog(LogData& d, std::vector<MqmRecord>& recs);
    bool UnfinishedRecord(uint64_t now, MqmRecord& out);
    void WarmSymbols(const std::vector<MqmRecord>& batch);
    std::wstring CaptureDir();

    Session        m_sess;
    Analyzer       m_an;
    SymbolResolver m_sym;
    MonitorConfig  m_cfg;
    CsLock         m_lock;  // m_cfg(스레드에서 읽는 값), m_captures, 상태 값 보호

    HANDLE m_hThread, m_hStop;
    HANDLE m_hSampler, m_hTargetThread;
    volatile bool m_running, m_offline, m_paused, m_targetExited;
    volatile LONG m_unfinishedDone;
    DWORD  m_pid, m_tid;
    int    m_bits;
    std::wstring m_exe;

    // 큐에 들어가 아직 돌아오지 않은 프로브 (오래된 것부터). m_lock으로 보호한다.
    struct ProbeOut {
        LONG     id;
        uint64_t postQpc;
        int64_t  postCount;
    };
    std::deque<ProbeOut> m_probes;
    bool     m_queueFull;
    // 스택 채집 (채집 스레드가 쓰고 상태 표시가 읽는다)
    volatile LONG64 m_sampleCount, m_sampleSumStopUs;
    // 대상이 세는 post 수 (메시지 ID별)를 읽어 온 마지막 값. 읽기 스레드만 쓴다.
    uint32_t m_cntPrev[MQM_POSTCNT_SLOTS];
    uint32_t m_cntOtherPrev;
    uint64_t m_cntPollQpc;
    bool     m_cntBegun;
    volatile LONG   m_sampleMaxStopUs;
    bool     m_capPending;
    uint64_t m_capQpc;
    uint64_t m_capCooldownUntil;
    int      m_capCount;
    std::vector<std::wstring> m_captures;
    std::set<uint64_t> m_seenAddrs;
};

}  // namespace mqm
