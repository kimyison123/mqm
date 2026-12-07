// monitor.h - 세션 + 집계 + 읽기 스레드 + 프로브를 묶은 최상위 객체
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
    size_t   historyCap;       // 메모리에 유지할 레코드 수

    MonitorConfig() : probeIntervalMs(200), thrWaitMs(200), thrDurMs(50.0), historyCap(1000000) {}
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
    bool     getMsgHook;            // WH_GETMESSAGE 훅이 걸려 있다 (부담이 큰 방식)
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
    // 기록 파일을 불러온다 (연결 중이면 먼저 끊는다).
    bool LoadFile(const std::wstring& path, std::wstring& err);

private:
    static DWORD WINAPI ThreadEntry(LPVOID p);
    void ThreadLoop();
    void PollPostCounts();
    void FillLog(LogData& d, std::vector<MqmRecord>& recs);
    void WarmSymbols(const std::vector<MqmRecord>& batch);

    Session        m_sess;
    Analyzer       m_an;
    SymbolResolver m_sym;
    MonitorConfig  m_cfg;
    CsLock         m_lock;  // m_cfg(스레드에서 읽는 값), 상태 값 보호

    HANDLE m_hThread, m_hStop;
    volatile bool m_running, m_offline, m_paused, m_targetExited;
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
    // 대상이 세는 post 수 (메시지 ID별)를 읽어 온 마지막 값. 읽기 스레드만 쓴다.
    uint32_t m_cntPrev[MQM_POSTCNT_SLOTS];
    uint32_t m_cntOtherPrev;
    uint64_t m_cntPollQpc;
    bool     m_cntBegun;
    std::set<uint64_t> m_seenAddrs;
};

}  // namespace mqm
