// session.h - 대상 스레드에 훅 DLL을 주입하고 공유 메모리 링버퍼를 읽는다
#pragma once

#include "util.h"
#include "../shared/mqm_shared.h"

namespace mqm {

struct SessionOptions {
    // Sent 메시지를 하나하나 측정한다 (WH_CALLWNDPROC 훅 설치). 대상의 모든 SendMessage가 커널을 거치게 되어
    // 부담이 크다(64비트 약 5µs, 32비트 약 20µs/건). 끄면 "펌프 안 지연"으로 합쳐서만 보인다.
    bool sent;
    bool postTrace;  // PostMessage 송신자 추적
    // 시스템 내부 메시지 루프(메뉴, 창 이동, 메시지 상자)가 꺼내는 메시지도 기록한다 (WH_GETMESSAGE 훅 유지).
    // 메시지마다 커널을 거쳐 불리므로 부담이 크다(64비트 약 1.6µs, 32비트 약 9µs/건).
    bool sysLoops;
    // 구간 표시 메시지 ID (0 = 없음). 대상이 이 메시지를 감시 중인 스레드로 post할 때마다 새 구간이 시작된다.
    uint32_t markMsg;
    SessionOptions() : sent(false), postTrace(false), sysLoops(false), markMsg(0) {}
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

    // 프로브를 보낸다. 실패하면 false, err에 GetLastError 값. 앞서 보낸 프로브가 아직 큐에 있어도 보낼 수 있다.
    bool SendProbe(LONG& idOut, DWORD& err);
    // 메시지를 꺼낼 때마다 불리는 WH_GETMESSAGE 훅이 걸려 있는가 (부담이 큰 방식)
    bool GetMsgHookOn() const { return m_hkGet != NULL; }

    static std::wstring HookDllPath();

private:
    void Cleanup();
    void InstallSentHooks(bool on);
    void InstallGetMsgHook(bool on);
    bool InlinePumpOk() const;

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
