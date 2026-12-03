// monitor.h - 세션 + 집계 + 읽기 스레드 + 프로브 + 자동 기록을 묶은 최상위 객체
#pragma once

#include "session.h"
#include "analyzer.h"
#include "symbols.h"
#include "logfile.h"
#include <set>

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
    size_t   historyCap;       // 메모리에 유지할 레코드 수
    std::wstring captureDir;   // 비어 있으면 exe 폴더 아래 captures

    MonitorConfig()
        : probeIntervalMs(200), thrWaitMs(200), thrDurMs(50.0), autoCapture(true), preSec(5), postSec(3),
          maxCaptures(50), historyCap(1000000) {}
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
    // 자동 기록으로 새로 만든 파일 목록을 가져간다.
    void TakeCaptures(std::vector<std::wstring>& out);

private:
    static DWORD WINAPI ThreadEntry(LPVOID p);
    void ThreadLoop();
    void FillLog(LogData& d, std::vector<MqmRecord>& recs);
    void WarmSymbols(const std::vector<MqmRecord>& batch);
    std::wstring CaptureDir();

    Session        m_sess;
    Analyzer       m_an;
    SymbolResolver m_sym;
    MonitorConfig  m_cfg;
    CsLock         m_lock;  // m_cfg(스레드에서 읽는 값), m_captures, 상태 값 보호

    HANDLE m_hThread, m_hStop;
    volatile bool m_running, m_offline, m_paused, m_targetExited;
    DWORD  m_pid, m_tid;
    int    m_bits;
    std::wstring m_exe;

    // 읽기 스레드 상태
    bool     m_probePending;
    LONG     m_probeId;
    uint64_t m_probePostQpc;
    int64_t  m_probePostCount;
    bool     m_queueFull;
    bool     m_capPending;
    uint64_t m_capQpc;
    uint64_t m_capCooldownUntil;
    int      m_capCount;
    std::vector<std::wstring> m_captures;
    std::set<uint64_t> m_seenAddrs;
};

}  // namespace mqm
