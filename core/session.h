// session.h - 대상 스레드에 훅 DLL을 주입하고 공유 메모리 링버퍼를 읽는다
#pragma once

#include "util.h"
#include "../shared/mqm_shared.h"

namespace mqm {

struct SessionOptions {
    bool sent;       // Sent 메시지 측정 (WH_CALLWNDPROC 훅 설치)
    bool postTrace;  // PostMessage 송신자 추적
    SessionOptions() : sent(true), postTrace(false) {}
};

class Session {
public:
    Session();
    ~Session();

    // 훅을 설치한 스레드가 끝나면 훅도 사라진다. Attach/Detach/SetOptions는 같은 스레드에서 호출한다.
    bool Attach(DWORD pid, DWORD tid, const SessionOptions& opt, std::wstring& err);
    void Detach();
    void SetOptions(const SessionOptions& opt);

    bool IsAttached() const { return m_hdr != NULL; }
    DWORD Pid() const { return m_pid; }
    DWORD Tid() const { return m_tid; }
    HANDLE ProcessHandle() const { return m_hProcess; }
    MqmHeader* Header() const { return m_hdr; }
    bool TargetAlive() const;
    std::wstring Warning() const { return m_warning; }

    // 링버퍼에서 새 레코드를 꺼낸다. lost에는 덮어쓰여 잃은 레코드 수를 더한다.
    size_t Drain(std::vector<MqmRecord>& out, uint64_t& lost);

    // 프로브를 보낸다. 실패하면 false, err에 GetLastError 값.
    bool SendProbe(LONG& idOut, DWORD& err);

    static std::wstring HookDllPath();

private:
    void Cleanup();
    void InstallSentHooks(bool on);

    DWORD      m_pid, m_tid;
    HANDLE     m_hProcess, m_hMap, m_hAlive;
    MqmHeader* m_hdr;
    MqmRecord* m_ring;
    HMODULE    m_hDll;
    HOOKPROC   m_pGet, m_pCall, m_pRet;
    HHOOK      m_hkGet, m_hkCall, m_hkRet;
    uint64_t   m_readSeq;
    int        m_stuck;
    LONG       m_probeId;
    std::wstring m_warning;
};

// 프로세스 비트수
bool IsOs64();
bool IsProcess64(HANDLE hProcess);
inline bool IsSelf64() { return sizeof(void*) == 8; }

}  // namespace mqm
