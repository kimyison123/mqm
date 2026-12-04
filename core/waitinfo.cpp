#include "waitinfo.h"
#include "format.h"
#include "util.h"
#include "targets.h"
#include <wct.h>
#include <intrin.h>
#include <math.h>
#include <map>

// 오래된 SDK나 mingw 헤더에는 없는 정의
#ifndef WCT_MAX_NODE_COUNT
#define WCT_MAX_NODE_COUNT 16
#endif
#ifndef WCTP_GETINFO_ALL_FLAGS
#define WCTP_GETINFO_ALL_FLAGS 7  // 다른 프로세스 | COM | 임계 영역
#endif

namespace mqm {

namespace {

const int kWctSocketIo = 10, kWctSmbIo = 11;  // WctSocketIoType, WctSmbIoType

bool ThreadTime100ns(HANDLE h, uint64_t& out)
{
    FILETIME c, e, k, u;
    if (!GetThreadTimes(h, &c, &e, &k, &u)) return false;
    out = (((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime);
    return true;
}

typedef HWCT(WINAPI* OpenSessionFn)(DWORD, PWAITCHAINCALLBACK);
typedef VOID(WINAPI* CloseSessionFn)(HWCT);
typedef BOOL(WINAPI* GetChainFn)(HWCT, DWORD_PTR, DWORD, DWORD, LPDWORD, PWAITCHAIN_NODE_INFO, LPBOOL);
typedef VOID(WINAPI* RegisterComFn)(PCOGETCALLSTATE, PCOGETACTIVATIONSTATE);

std::wstring ExeNameOf(DWORD pid)
{
    std::wstring name;
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return name;
    wchar_t path[MAX_PATH];
    DWORD n = MAX_PATH;
    if (QueryFullProcessImageNameW(hp, 0, path, &n)) name = BaseName(path);
    CloseHandle(hp);
    return name;
}

const wchar_t* ObjName(int type)
{
    switch (type) {
    case WctCriticalSectionType: return L"임계 영역";
    case WctSendMessageType:     return L"SendMessage 응답";
    case WctMutexType:           return L"뮤텍스";
    case WctAlpcType:            return L"RPC(ALPC) 호출";
    case WctComType:             return L"COM 호출";
    case WctThreadWaitType:      return L"스레드 종료 대기";
    case WctProcessWaitType:     return L"프로세스 종료 대기";
    case WctComActivationType:   return L"COM 활성화";
    case kWctSocketIo:           return L"소켓 I/O";
    case kWctSmbIo:              return L"네트워크 파일(SMB) I/O";
    }
    return L"알 수 없는 대상";
}

// "모듈!함수+0x12 (파일:줄)"에서 함수 이름만
std::wstring FuncName(const std::wstring& text)
{
    size_t bang = text.find(L'!');
    if (bang == std::wstring::npos) return std::wstring();
    size_t end = text.find_first_of(L"+ (", bang + 1);
    return text.substr(bang + 1, end == std::wstring::npos ? std::wstring::npos : end - bang - 1);
}

struct KindRule {
    const wchar_t* part;  // 함수 이름에 들어 있는 말 (Nt/Zw 머리말은 뺀 것)
    const wchar_t* text;
};
// 임계 영역, SRW 락, 조건 변수, WaitOnAddress는 모두 같은 시스템 호출로 기다린다. 어느 것인지는 더 아래 프레임으로 가린다.
const wchar_t kLockWait[] = L"락 대기";
const KindRule kLocks[] = {
    {L"ConditionVariable", L"조건 변수 대기"},
    {L"SRWLock", L"SRW 락 대기"},
    {L"CriticalSection", L"임계 영역 대기"},
};

// "모듈!함수+0x12" 또는 "모듈+0x1234"에서 모듈 이름만
std::wstring ModuleName(const std::wstring& text)
{
    size_t end = text.find_first_of(L"!+");
    return end == std::wstring::npos ? text : text.substr(0, end);
}
// 위에서부터 먼저 맞는 것을 쓴다.
const KindRule kKinds[] = {
    {L"DelayExecution", L"Sleep"},
    {L"WaitForAlertByThreadId", kLockWait},
    {L"WaitForKeyedEvent", kLockWait},
    {L"WaitOnAddress", kLockWait},
    {L"WaitOnCriticalSection", kLockWait},
    {L"WaitForCriticalSection", kLockWait},
    {L"SleepConditionVariable", kLockWait},
    {L"MsgWaitForMultipleObjects", L"메시지 또는 커널 객체 대기 (MsgWaitForMultipleObjects)"},
    {L"WaitForMultipleObjects", L"커널 객체 대기 (WaitForMultipleObjects)"},
    {L"SignalAndWaitForSingleObject", L"커널 객체 대기 (SignalObjectAndWait)"},
    {L"WaitForSingleObject", L"커널 객체 대기 (WaitForSingleObject)"},
    {L"AlpcSendWaitReceivePort", L"RPC · COM 호출의 응답 대기"},
    {L"RequestWaitReplyPort", L"RPC 호출의 응답 대기"},
    {L"UserMessageCall", L"다른 창에 보낸 SendMessage의 응답 대기"},
    {L"DeviceIoControlFile", L"장치 · 소켓 I/O"},
    {L"FsControlFile", L"파일 시스템 I/O"},
    {L"RemoveIoCompletion", L"I/O 완료 대기"},
    {L"ReadFile", L"파일 읽기"},
    {L"WriteFile", L"파일 쓰기"},
    {L"FlushBuffersFile", L"파일 쓰기 (디스크로 내보내기)"},
    {L"CreateFile", L"파일 열기"},
    {L"OpenFile", L"파일 열기"},
    {L"QueryDirectoryFile", L"폴더 읽기"},
    {L"QueryAttributesFile", L"파일 정보 조회"},
    {L"QueryFullAttributesFile", L"파일 정보 조회"},
    {L"QueryInformationFile", L"파일 정보 조회"},
    {L"SetInformationFile", L"파일 정보 변경"},
    {L"CreateSection", L"파일 매핑"},
    {L"MapViewOfSection", L"파일 매핑"},
    {L"OpenKey", L"레지스트리"},
    {L"QueryValueKey", L"레지스트리"},
    {L"SetValueKey", L"레지스트리"},
    // 시스템 호출 이름을 풀지 못했을 때 (심볼이 없을 때) 그 바로 아래의 공개 함수 이름으로
    {L"SendMessage", L"다른 창에 보낸 SendMessage의 응답 대기"},
    {L"Sleep", L"Sleep"},
};

}  // namespace

// ---------------------------------------------------------------------------------------------
// CpuClock
// ---------------------------------------------------------------------------------------------
CpuClock::CpuClock()
{
    Reset();
}

void CpuClock::Reset()
{
    m_cycles = true;
    m_epoch = 1;
    m_cycPerUs = 0;
    m_qpc0 = m_tsc0 = m_cyc0 = m_time0 = 0;
    m_base = false;
    m_checked = false;
}

bool CpuClock::Read(HANDLE hThread, CpuStamp& out)
{
    uint64_t t = 0;
    if (!ThreadTime100ns(hThread, t)) return false;
    ULONG64 cyc = 0;
    if (m_cycles && !QueryThreadCycleTime(hThread, &cyc)) {
        m_cycles = false;
        m_epoch++;
    }
    if (m_cycles) {
        // 사이클 속도: 처음에는 이 PC의 타임스탬프 카운터 속도로 잡는다.
        const uint64_t now = QpcNow();
        const uint64_t tsc = __rdtsc();
        if (!m_base) {
            m_base = true;
            m_qpc0 = now;
            m_tsc0 = tsc;
            m_cyc0 = cyc;
            m_time0 = t;
        }
        const uint64_t elUs = (now - m_qpc0) * 1000000ull / (uint64_t)QpcFreq();
        if (!m_checked && elUs >= 50000 && elUs <= 5000000 && tsc > m_tsc0) m_cycPerUs = (double)(tsc - m_tsc0) / (double)elUs;
        // 스레드가 CPU를 0.5초쯤 쓴 뒤에 스레드 시간과 견줘 본다. 사이클 수가 움직이지 않는 환경이면 스레드 시간으로
        // 바꾸고, 속도가 다르게 나오면(가상 머신 등) 견줘서 얻은 값을 쓴다.
        if (!m_checked && t - m_time0 >= 5000000 && m_cycPerUs > 0) {
            m_checked = true;
            const double r = (double)(cyc - m_cyc0) / ((double)(t - m_time0) / 10.0);
            if (r < m_cycPerUs * 0.25) {
                m_cycles = false;
                m_epoch++;
            } else if (fabs(r / m_cycPerUs - 1.0) > 0.15) {
                m_cycPerUs = r;
            }
        }
    }
    out.raw = m_cycles ? (uint64_t)cyc : t;
    out.epoch = m_epoch;
    return true;
}

bool CpuClock::DeltaUs(const CpuStamp& a, const CpuStamp& b, uint32_t& us) const
{
    us = 0;
    if (a.epoch != b.epoch || b.epoch != m_epoch || b.raw < a.raw) return false;
    double v;
    if (m_cycles) {
        if (m_cycPerUs <= 0) return false;
        v = (double)(b.raw - a.raw) / m_cycPerUs;
    } else {
        v = (double)(b.raw - a.raw) / 10.0;
    }
    us = v > 4.0e9 ? 4000000000u : (uint32_t)(v + 0.5);
    return true;
}

// ---------------------------------------------------------------------------------------------
// WaitChain
// ---------------------------------------------------------------------------------------------
WaitChain::WaitChain() : m_adv(NULL), m_session(NULL), m_get(NULL), m_close(NULL)
{
}

WaitChain::~WaitChain()
{
    Close();
}

bool WaitChain::Open()
{
    Close();
    m_adv = LoadLibraryW(L"advapi32.dll");
    if (!m_adv) return false;
    OpenSessionFn open = (OpenSessionFn)(void*)GetProcAddress(m_adv, "OpenThreadWaitChainSession");
    m_get = (void*)GetProcAddress(m_adv, "GetThreadWaitChain");
    m_close = (void*)GetProcAddress(m_adv, "CloseThreadWaitChainSession");
    if (!open || !m_get || !m_close) {
        Close();
        return false;
    }
    // COM 호출을 따라가려면 ole32의 두 함수를 알려 줘야 한다.
    RegisterComFn reg = (RegisterComFn)(void*)GetProcAddress(m_adv, "RegisterWaitChainCOMCallback");
    HMODULE ole = reg ? LoadLibraryW(L"ole32.dll") : NULL;
    if (ole) {
        PCOGETCALLSTATE callState = (PCOGETCALLSTATE)(void*)GetProcAddress(ole, "CoGetCallState");
        PCOGETACTIVATIONSTATE actState = (PCOGETACTIVATIONSTATE)(void*)GetProcAddress(ole, "CoGetActivationState");
        if (callState && actState) reg(callState, actState);
    }
    m_session = (void*)open(0, NULL);  // 동기 조회
    if (!m_session) {
        Close();
        return false;
    }
    return true;
}

void WaitChain::Close()
{
    if (m_session && m_close) ((CloseSessionFn)m_close)((HWCT)m_session);
    m_session = NULL;
    m_get = NULL;
    m_close = NULL;
    if (m_adv) FreeLibrary(m_adv);
    m_adv = NULL;
}

bool WaitChain::Get(DWORD tid, DWORD selfPid, std::vector<WaitNode>& chain, bool& cycle)
{
    chain.clear();
    cycle = false;
    if (!m_session || !m_get) return false;
    WAITCHAIN_NODE_INFO nodes[WCT_MAX_NODE_COUNT];
    DWORD count = WCT_MAX_NODE_COUNT;
    BOOL isCycle = FALSE;
    memset(nodes, 0, sizeof(nodes));
    if (!((GetChainFn)m_get)((HWCT)m_session, 0, WCTP_GETINFO_ALL_FLAGS, tid, &count, nodes, &isCycle)) return false;
    if (count > WCT_MAX_NODE_COUNT) count = WCT_MAX_NODE_COUNT;
    cycle = isCycle != FALSE;
    for (DWORD i = 0; i < count; i++) {
        WaitNode n;
        n.type = (uint8_t)nodes[i].ObjectType;
        n.status = (uint8_t)nodes[i].ObjectStatus;
        if (nodes[i].ObjectType == WctThreadType) {
            n.pid = nodes[i].ThreadObject.ProcessId;
            n.tid = nodes[i].ThreadObject.ThreadId;
            if (n.pid && n.pid != selfPid) n.name = ExeNameOf(n.pid);
        } else {
            nodes[i].LockObject.ObjectName[WCT_OBJNAME_LENGTH - 1] = 0;
            n.name = nodes[i].LockObject.ObjectName;
        }
        chain.push_back(n);
    }
    return !chain.empty();
}

// ---------------------------------------------------------------------------------------------
// 표시
// ---------------------------------------------------------------------------------------------
std::wstring ChainText(const std::vector<WaitNode>& chain)
{
    std::wstring s;
    for (size_t i = 1; i < chain.size(); i++) {
        const WaitNode& n = chain[i];
        if (!s.empty()) s += L" → ";
        if (n.type == WctThreadType) {
            s += Fmt(L"스레드 %u", n.tid);
            if (!n.name.empty()) s += L" [" + n.name + L"]";
            if (i + 1 == chain.size()) {
                if (n.tid == chain[0].tid && n.pid == chain[0].pid) s += L" (기다리는 스레드 자신)";
                else if (n.status == WctStatusRunning) s += L" (실행 중)";
                else if (n.status == WctStatusBlocked) s += L" (대기 중)";
                else if (n.status == WctStatusNoAccess) s += L" (조회 권한 없음)";
            }
        } else {
            s += ObjName(n.type);
            // 이름 없는 객체에는 커널이 붙인 긴 경로가 오기도 한다. 사람이 붙인 이름만 보여 준다.
            if (!n.name.empty() && n.name.size() <= 40) s += L" \"" + n.name + L"\"";
            if (i + 1 == chain.size()) {
                if (n.status == WctStatusNotOwned) s += L" (쥔 스레드 없음)";
                else if (n.status == WctStatusAbandoned) s += L" (버려짐)";
            }
        }
    }
    return s;
}

std::wstring WaitKindText(SymbolResolver& sym, const std::vector<uint64_t>& frames)
{
    // 맨 위가 시스템 호출 진입점이다. 그 위에 얇은 껍데기가 한두 겹 더 있는 경우까지 본다.
    for (size_t i = 0; i < frames.size() && i < 3; i++) {
        std::wstring f = FuncName(sym.Resolve(frames[i]));
        if (f.empty()) continue;
        for (size_t k = 0; k < sizeof(kKinds) / sizeof(kKinds[0]); k++) {
            if (f.find(kKinds[k].part) == std::wstring::npos) continue;
            if (kKinds[k].text != kLockWait) return kKinds[k].text;
            // 어느 락인지는 그 모듈로 들어온 첫 함수(대상 코드가 부른 공개 함수)의 이름으로 가린다.
            // 그 사이의 내부 함수는 심볼 파일이 없으면 엉뚱한 이름으로 나오므로 보지 않는다.
            size_t j = i;
            const std::wstring mod = ModuleName(sym.Resolve(frames[i]));
            while (j + 1 < frames.size() && j < i + 10 && ModuleName(sym.Resolve(frames[j + 1])) == mod) j++;
            const std::wstring g = FuncName(sym.Resolve(frames[j]));
            for (size_t m = 0; m < sizeof(kLocks) / sizeof(kLocks[0]); m++)
                if (g.find(kLocks[m].part) != std::wstring::npos) return kLocks[m].text;
            return L"락 대기 (임계 영역 · SRW 락 · 조건 변수 중 하나)";
        }
    }
    return std::wstring();
}

bool IsLockWaitTop(SymbolResolver& sym, const std::vector<uint64_t>& frames)
{
    if (frames.empty()) return false;
    const std::wstring f = FuncName(sym.Resolve(frames[0]));
    return f.find(L"WaitForAlertByThreadId") != std::wstring::npos || f.find(L"WaitForKeyedEvent") != std::wstring::npos;
}

bool FindContendedCriticalSection(HANDLE hProcess, DWORD pid, DWORD waiterTid, const std::vector<uint64_t>& words,
                                  uint64_t& csAddr, DWORD& ownerTid)
{
    csAddr = 0;
    ownerTid = 0;
    if (!hProcess) return false;
    std::vector<uint64_t> tried;
    for (size_t i = 0; i < words.size(); i++) {
        const uint64_t p = words[i];
        if (p < 0x10000 || (p & (sizeof(void*) - 1)) != 0) continue;
        bool dup = false;
        for (size_t k = 0; k < tried.size() && !dup; k++) dup = tried[k] == p;
        if (dup) continue;
        tried.push_back(p);

        RTL_CRITICAL_SECTION cs;
        SIZE_T got = 0;
        if (!ReadProcessMemory(hProcess, (LPCVOID)(uintptr_t)p, &cs, sizeof(cs), &got) || got != sizeof(cs)) continue;
        // 누가 쥐고 있고(맨 아래 비트 0), 기다리는 스레드가 하나 이상 있어야 한다.
        const uint32_t lc = (uint32_t)cs.LockCount;
        if ((lc & 1) != 0 || (lc & 0x80000000u) == 0 || ((~lc) >> 2) == 0) continue;
        if (cs.RecursionCount < 1 || cs.RecursionCount > 100000) continue;
        const uintptr_t owner = (uintptr_t)cs.OwningThread;
        if (owner == 0 || owner > 0x00FFFFFFu || (owner & 3) != 0 || (DWORD)owner == waiterTid) continue;
        // 디버그 정보가 있으면 그것이 이 임계 영역을 되가리켜야 한다. 없으면 -1이다.
        const uintptr_t dbg = (uintptr_t)cs.DebugInfo;
        if (dbg != (uintptr_t)-1) {
            if (dbg < 0x10000) continue;
            RTL_CRITICAL_SECTION_DEBUG d;
            if (!ReadProcessMemory(hProcess, (LPCVOID)dbg, &d, sizeof(d), &got) || got != sizeof(d)) continue;
            if ((uintptr_t)d.CriticalSection != (uintptr_t)p) continue;
        }
        // 쥔 스레드가 이 프로세스에 실제로 있는 스레드여야 한다.
        HANDLE ht = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)owner);
        if (!ht) continue;
        const bool ours = GetProcessIdOfThread(ht) == pid;
        CloseHandle(ht);
        if (!ours) continue;
        csAddr = p;
        ownerTid = (DWORD)owner;
        return true;
    }
    return false;
}

const wchar_t* StallKindName(double cpuPct)
{
    if (cpuPct < 0) return L"";
    if (cpuPct >= 70.0) return L"CPU 사용 중";
    if (cpuPct <= 30.0) return L"대기 중";
    return L"CPU 사용과 대기가 섞임";
}

void SummarizeStall(SymbolResolver& sym, const std::vector<StackSample>& samples, StallSummary& out)
{
    out = StallSummary();
    out.samples = samples.size();
    std::map<std::wstring, std::pair<size_t, uint32_t> > tally;  // 대상 -> (횟수, 쥔 스레드)
    for (size_t i = 0; i < samples.size(); i++) {
        const StackSample& s = samples[i];
        if (s.spanUs) {
            out.spanUs += s.spanUs;
            out.cpuUs += s.cpuUs;
        }
        if (s.flags & MQM_SI_DEADLOCK) out.deadlock = true;
        // CPU를 쓰고 있던 표본의 스택 맨 위는 대기가 아니다.
        const bool waiting = !s.spanUs || (uint64_t)s.cpuUs * 2 < s.spanUs;
        if (!waiting) continue;
        out.waiting++;
        std::wstring w = ChainText(s.chain);
        uint32_t owner = w.empty() ? 0 : s.ownerTid;
        if (w.empty()) w = WaitKindText(sym, s.frames);
        if (w.empty()) continue;
        std::pair<size_t, uint32_t>& t = tally[w];
        t.first++;
        if (owner) t.second = owner;
        if (t.first > out.waitHits) {
            out.waitHits = t.first;
            out.wait = w;
            out.ownerTid = t.second;
        }
    }
}

std::wstring WaitTargetText(const StallSummary& s)
{
    if (s.wait.empty()) return std::wstring();
    // 한 구간 안에서 기다린 대상이 여럿이면 가장 잦은 것이 얼마나 차지하는지 함께 적는다.
    if (s.waitHits < s.waiting) return s.wait + Fmt(L" (대기 표본 %u개 중 %u개)", (unsigned)s.waiting, (unsigned)s.waitHits);
    return s.wait;
}

std::wstring StallText(const StallSummary& s)
{
    return StallText(s.CpuPct(), s);
}

std::wstring StallText(double pct, const StallSummary& s)
{
    std::wstring text;
    if (pct >= 0) {
        if (pct >= 70.0) text = Fmt(L"CPU 사용 중 (%.0f%%)", pct);
        else if (pct <= 30.0) text = Fmt(L"대기 중 (CPU %.0f%%)", pct);
        else text = Fmt(L"CPU 사용과 대기가 섞임 (CPU %.0f%%)", pct);
    }
    if (!s.wait.empty() && pct < 70.0) {
        if (!text.empty()) text += L" · ";
        text += WaitTargetText(s);
    }
    if (s.deadlock) text = L"교착 상태 · " + text;
    return text;
}

std::wstring StallText(SymbolResolver& sym, const StackSample& s)
{
    std::vector<StackSample> one(1, s);
    StallSummary sum;
    SummarizeStall(sym, one, sum);
    return StallText(sum);
}

}  // namespace mqm
