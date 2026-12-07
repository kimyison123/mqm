#include "session.h"
#include <sddl.h>
#include <string.h>

namespace mqm {

bool IsOs64()
{
#if defined(_WIN64)
    return true;
#else
    BOOL wow = FALSE;
    return IsWow64Process(GetCurrentProcess(), &wow) && wow;
#endif
}

bool IsProcess64(HANDLE hProcess)
{
    if (!IsOs64()) return false;
    BOOL wow = FALSE;
    if (!IsWow64Process(hProcess, &wow)) return IsSelf64();
    return !wow;
}

std::wstring Session::HookDllPath()
{
    return ExeDir() + (IsSelf64() ? L"mqmhook64.dll" : L"mqmhook32.dll");
}

Session::Session()
    : m_pid(0), m_tid(0), m_hProcess(NULL), m_hMap(NULL), m_hAlive(NULL), m_hdr(NULL), m_ring(NULL),
      m_hDll(NULL), m_pGet(NULL), m_pCall(NULL), m_pRet(NULL), m_hkGet(NULL), m_hkCall(NULL),
      m_hkRet(NULL), m_readSeq(0), m_stuck(0), m_probeId(0)
{
}

Session::~Session()
{
    Detach();
}

void Session::Cleanup()
{
    if (m_hkGet) { UnhookWindowsHookEx(m_hkGet); m_hkGet = NULL; }
    InstallSentHooks(false);
    if (m_hAlive) { CloseHandle(m_hAlive); m_hAlive = NULL; }
    if (m_hdr) { UnmapViewOfFile(m_hdr); m_hdr = NULL; m_ring = NULL; }
    if (m_hMap) { CloseHandle(m_hMap); m_hMap = NULL; }
    if (m_hDll) { FreeLibrary(m_hDll); m_hDll = NULL; }
    if (m_hProcess) { CloseHandle(m_hProcess); m_hProcess = NULL; }
    m_pGet = m_pCall = m_pRet = NULL;
}

void Session::InstallSentHooks(bool on)
{
    if (on) {
        if (!m_hkCall && m_pCall) m_hkCall = SetWindowsHookExW(WH_CALLWNDPROC, m_pCall, m_hDll, m_tid);
        if (!m_hkRet && m_pRet) m_hkRet = SetWindowsHookExW(WH_CALLWNDPROCRET, m_pRet, m_hDll, m_tid);
    } else {
        if (m_hkCall) { UnhookWindowsHookEx(m_hkCall); m_hkCall = NULL; }
        if (m_hkRet) { UnhookWindowsHookEx(m_hkRet); m_hkRet = NULL; }
    }
}

// WH_GETMESSAGE 훅은 DLL을 대상에 올릴 때 꼭 필요하고, 그 뒤에는 인라인 후킹이 같은 일을 훨씬 싸게 한다.
void Session::InstallGetMsgHook(bool on)
{
    if (on) {
        if (!m_hkGet && m_pGet) m_hkGet = SetWindowsHookExW(WH_GETMESSAGE, m_pGet, m_hDll, m_tid);
    } else if (m_hkGet) {
        UnhookWindowsHookEx(m_hkGet);
        m_hkGet = NULL;
    }
}

bool Session::InlinePumpOk() const
{
    const uint32_t need = MQM_HOOK_GETMESSAGE | MQM_HOOK_PEEKMESSAGE;
    return m_hdr && (m_hdr->hookMask & need) == need;
}

bool Session::TargetAlive() const
{
    if (!m_hProcess) return false;
    return WaitForSingleObject(m_hProcess, 0) == WAIT_TIMEOUT;
}

bool Session::Attach(DWORD pid, DWORD tid, const SessionOptions& opt, std::wstring& err)
{
    Detach();
    m_warning.clear();

    if (pid == GetCurrentProcessId()) {
        err = L"모니터 자신에는 연결할 수 없습니다.";
        return false;
    }
    m_pid = pid;
    m_tid = tid;

    // 1) 대상 프로세스
    m_hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, FALSE, pid);
    if (!m_hProcess) m_hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!m_hProcess) {
        err = L"대상 프로세스를 열 수 없습니다. 대상이 관리자 권한이면 모니터도 관리자 권한으로 실행해야 합니다.\n" +
              ErrText(GetLastError());
        Cleanup();
        return false;
    }
    if (IsProcess64(m_hProcess) != IsSelf64()) {
        err = Fmt(L"대상은 %d비트 프로세스입니다. %ls를 사용해야 합니다.",
                  IsSelf64() ? 32 : 64, IsSelf64() ? L"mqm32.exe" : L"mqm64.exe");
        Cleanup();
        return false;
    }

    // 2) 훅 DLL
    std::wstring dll = HookDllPath();
    m_hDll = LoadLibraryW(dll.c_str());
    if (!m_hDll) {
        err = L"훅 DLL을 로드할 수 없습니다: " + dll + L"\n" + ErrText(GetLastError());
        Cleanup();
        return false;
    }
    m_pGet = (HOOKPROC)(void*)GetProcAddress(m_hDll, "MqmGetMsgProc");
    m_pCall = (HOOKPROC)(void*)GetProcAddress(m_hDll, "MqmCallWndProc");
    m_pRet = (HOOKPROC)(void*)GetProcAddress(m_hDll, "MqmCallWndRetProc");
    if (!m_pGet || !m_pCall || !m_pRet) {
        err = L"훅 DLL에 필요한 함수가 없습니다: " + dll;
        Cleanup();
        return false;
    }

    // 3) 공유 메모리. 권한 수준이 다른 대상도 열 수 있게 접근 권한을 넓게 준다.
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    sa.lpSecurityDescriptor = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;WD)S:(ML;;NW;;;LW)", SDDL_REVISION_1,
                                                             &sd, NULL)) {
        sa.lpSecurityDescriptor = sd;
    }
    wchar_t shmName[64], aliveName[64];
    MqmShmName(shmName, 64, pid, tid);
    MqmAliveName(aliveName, 64, pid, tid);

    bool ok = true;
    m_hAlive = CreateEventW(sd ? &sa : NULL, TRUE, FALSE, aliveName);
    if (m_hAlive && GetLastError() == ERROR_ALREADY_EXISTS) {
        err = L"이 스레드에는 이미 다른 모니터가 연결되어 있습니다.";
        ok = false;
    } else if (!m_hAlive) {
        err = L"동기화 개체를 만들 수 없습니다.\n" + ErrText(GetLastError());
        ok = false;
    }
    bool existed = false;
    if (ok) {
        m_hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, sd ? &sa : NULL, PAGE_READWRITE, 0,
                                    (DWORD)MQM_SHM_BYTES, shmName);
        existed = (m_hMap && GetLastError() == ERROR_ALREADY_EXISTS);
        if (m_hMap) m_hdr = (MqmHeader*)MapViewOfFile(m_hMap, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, MQM_SHM_BYTES);
        if (!m_hdr) {
            err = L"공유 메모리를 만들 수 없습니다.\n" + ErrText(GetLastError());
            ok = false;
        }
    }
    if (sd) LocalFree(sd);
    if (!ok) {
        Cleanup();
        return false;
    }
    m_ring = MqmRing(m_hdr);

    // 4) 헤더 초기화. 이전 세션의 매핑이 남아 있으면(대상이 붙들고 있음) 같은 매핑을 새 세션으로 쓴다.
    LONG oldSession = existed ? m_hdr->sessionId : 0;
    if (existed) {
        for (uint32_t i = 0; i < MQM_RING_SIZE; i++) InterlockedExchange64(&m_ring[i].seq, 0);
    }
    LONG session = (LONG)((GetTickCount() << 4) ^ (GetCurrentProcessId() << 16) ^ 0x5A5A) | 1;
    if (session == oldSession) session += 2;

    m_hdr->magic = MQM_MAGIC;
    m_hdr->version = MQM_VERSION;
    m_hdr->headerBytes = MQM_HEADER_BYTES;
    m_hdr->recordBytes = (uint32_t)sizeof(MqmRecord);
    m_hdr->ringSize = MQM_RING_SIZE;
    m_hdr->targetPid = pid;
    m_hdr->targetTid = tid;
    m_hdr->probeMsg = RegisterWindowMessageW(MQM_PROBE_MSG_NAME);
    m_hdr->qpcFreq = QpcFreq();
    m_hdr->hookMask = 0;
    m_hdr->hookError = 0;
    InterlockedExchange(&m_hdr->options, (opt.sent ? MQM_OPT_SENT : 0) | (opt.postTrace ? MQM_OPT_POSTTRACE : 0));
    InterlockedExchange(&m_hdr->markMsg, (LONG)opt.markMsg);
    InterlockedExchange(&m_hdr->command, MQM_CMD_NONE);
    InterlockedExchange(&m_hdr->state, MQM_STATE_NONE);
    InterlockedExchange64(&m_hdr->writeSeq, 0);
    InterlockedExchange64(&m_hdr->dequeueCount, 0);
    InterlockedExchange64(&m_hdr->postCount, 0);
    InterlockedExchange64(&m_hdr->postFailCount, 0);
    InterlockedExchange(&m_hdr->curActive, 0);
    InterlockedExchange64(&m_hdr->gapStartQpc, 0);
    InterlockedExchange64(&m_hdr->sentStartQpc, 0);
    for (int i = 0; i < MQM_PROBE_SLOTS; i++) InterlockedExchange(&m_hdr->probes[i].id, 0);
    InterlockedExchange64(&m_hdr->cntStartQpc, 0);
    InterlockedExchange(&m_hdr->postCntOther, 0);
    for (int i = 0; i < MQM_POSTCNT_SLOTS; i++) {
        InterlockedExchange(&m_hdr->postCnt[i].key, 0);
        InterlockedExchange(&m_hdr->postCnt[i].ok, 0);
    }
    InterlockedExchange(&m_hdr->sessionId, session);  // 마지막에 쓴다
    m_readSeq = 0;
    m_stuck = 0;
    m_probeId = 0;

    // 5) 훅 설치. 대상 스레드가 다음 메시지를 꺼낼 때 DLL이 대상에 로드된다.
    m_hkGet = SetWindowsHookExW(WH_GETMESSAGE, m_pGet, m_hDll, tid);
    if (!m_hkGet) {
        DWORD e = GetLastError();
        err = L"훅을 설치할 수 없습니다. 대상이 관리자 권한이면 모니터도 관리자 권한으로 실행해야 하고, "
              L"대상 스레드에는 메시지 큐가 있어야 합니다.\n" + ErrText(e);
        Cleanup();
        return false;
    }
    if (opt.sent) InstallSentHooks(true);

    // 6) 대상이 응답할 때까지 기다린다.
    DWORD start = GetTickCount();
    DWORD lastKick = 0;
    bool attached = false;
    for (;;) {
        DWORD now = GetTickCount();
        if (m_hdr->state == MQM_STATE_ATTACHED) { attached = true; break; }
        if (now - start > 5000) break;
        if (!TargetAlive()) break;
        if (lastKick == 0 || now - lastKick >= 250) {
            PostThreadMessageW(tid, WM_NULL, 0, 0);
            lastKick = now ? now : 1;
        }
        Sleep(10);
    }
    if (!attached) {
        err = L"대상 스레드가 5초 안에 응답하지 않았습니다. 메시지 루프가 멈춰 있거나, 대상이 훅 DLL을 "
              L"로드하지 못했습니다(백신 차단, DLL 경로 접근 불가 등).";
        Cleanup();
        return false;
    }

    uint32_t mask = m_hdr->hookMask;
    if ((mask & (MQM_HOOK_GETMESSAGE | MQM_HOOK_PEEKMESSAGE)) != (MQM_HOOK_GETMESSAGE | MQM_HOOK_PEEKMESSAGE)) {
        m_warning = Fmt(L"펌프 함수 인라인 후킹에 실패했습니다(코드 %u). 처리 시간에 유휴 시간이 섞일 수 있습니다.",
                        (unsigned)m_hdr->hookError);
    } else if (opt.postTrace && !(mask & MQM_HOOK_POSTMESSAGE)) {
        m_warning = L"PostMessage 인라인 후킹에 실패해 송신자 추적을 쓸 수 없습니다.";
    }
    // 7) DLL이 올라갔고 인라인 후킹이 됐으면 WH_GETMESSAGE 훅은 걷어 낸다 (DLL은 대상에 고정되어 남는다).
    if (InlinePumpOk() && !opt.sysLoops) InstallGetMsgHook(false);
    return true;
}

void Session::SetOptions(const SessionOptions& opt)
{
    if (!m_hdr) return;
    InterlockedExchange(&m_hdr->options, (opt.sent ? MQM_OPT_SENT : 0) | (opt.postTrace ? MQM_OPT_POSTTRACE : 0));
    InterlockedExchange(&m_hdr->markMsg, (LONG)opt.markMsg);
    InstallSentHooks(opt.sent);
    if (m_hdr->state == MQM_STATE_ATTACHED) InstallGetMsgHook(opt.sysLoops || !InlinePumpOk());
}

void Session::Detach()
{
    if (!m_hdr) {
        Cleanup();
        return;
    }
    if (TargetAlive() && m_hdr->state == MQM_STATE_ATTACHED) {
        InterlockedExchange(&m_hdr->command, MQM_CMD_DETACH);
        DWORD start = GetTickCount();
        DWORD lastKick = 0;
        while (GetTickCount() - start < 2000) {
            if (m_hdr->state == MQM_STATE_DETACHED || !TargetAlive()) break;
            DWORD now = GetTickCount();
            if (lastKick == 0 || now - lastKick >= 200) {
                PostThreadMessageW(m_tid, WM_NULL, 0, 0);
                lastKick = now ? now : 1;
            }
            Sleep(10);
        }
        // 시간 안에 응답이 없어도 괜찮다. DLL이 다음 펌프 호출에서 명령을 보고 스스로 해제한다.
    }
    Cleanup();
}

size_t Session::Drain(std::vector<MqmRecord>& out, uint64_t& lost)
{
    if (!m_hdr) return 0;
    size_t added = 0;
    uint64_t w = (uint64_t)ReadI64(&m_hdr->writeSeq);
    if (w < m_readSeq) return 0;

    // 너무 뒤처졌으면 덮어쓰이지 않은 범위로 건너뛴다.
    const uint64_t keep = MQM_RING_SIZE - 2048;
    if (w - m_readSeq > keep) {
        uint64_t nr = w - keep;
        lost += nr - m_readSeq;
        m_readSeq = nr;
    }
    while (m_readSeq < w) {
        uint64_t s = m_readSeq + 1;
        MqmRecord* slot = &m_ring[(s - 1) & MQM_RING_MASK];
        uint64_t s1 = (uint64_t)ReadI64(&slot->seq);
        if (s1 != s) {
            if (s1 > s) {  // 이미 더 새 레코드로 덮였다
                lost++;
                m_readSeq = s;
                continue;
            }
            // 아직 쓰는 중이다. 다음 호출에서 다시 본다. 계속 그대로면 버린다.
            if (++m_stuck > 100) {
                m_stuck = 0;
                lost++;
                m_readSeq = s;
                continue;
            }
            break;
        }
        MqmRecord copy;
        memcpy(&copy, slot, sizeof(copy));
        uint64_t s2 = (uint64_t)ReadI64(&slot->seq);
        if (s2 != s) {  // 복사하는 동안 덮였다
            lost++;
            m_readSeq = s;
            continue;
        }
        copy.seq = (LONG64)s;
        out.push_back(copy);
        added++;
        m_readSeq = s;
        m_stuck = 0;
    }
    return added;
}

bool Session::SendProbe(LONG& idOut, DWORD& err)
{
    err = 0;
    if (!m_hdr || m_hdr->state != MQM_STATE_ATTACHED) return false;
    LONG id = ++m_probeId;
    if (id == 0) id = ++m_probeId;
    MqmProbeSlot* ps = &m_hdr->probes[(uint32_t)id % MQM_PROBE_SLOTS];
    InterlockedExchange(&ps->id, 0);
    InterlockedExchange64(&ps->postCount, ReadI64(&m_hdr->dequeueCount));
    InterlockedExchange64(&ps->postQpc, (LONG64)QpcNow());
    InterlockedExchange(&ps->id, id);
    if (!PostThreadMessageW(m_tid, m_hdr->probeMsg, (WPARAM)id, 0)) {
        err = GetLastError();
        return false;
    }
    idOut = id;
    return true;
}

}  // namespace mqm
