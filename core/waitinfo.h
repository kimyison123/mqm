// waitinfo.h - UI 스레드가 "어떻게" 멈춰 있었나: CPU를 쓰고 있었나 기다리고 있었나, 기다렸다면 무엇을
//
// 모두 모니터가 밖에서 조회한다. 대상 안에서는 아무 코드도 실행하지 않는다.
#pragma once

#include "analyzer.h"
#include "symbols.h"

namespace mqm {

// 스레드가 쓴 CPU 시간. 값 자체는 단위가 정해져 있지 않고, 두 값의 차이를 DeltaUs로 바꿔 쓴다.
struct CpuStamp {
    uint64_t raw;
    uint32_t epoch;  // 재는 방법이 바뀌면 달라진다 (서로 다른 epoch끼리는 뺄 수 없다)
    CpuStamp() : raw(0), epoch(0) {}
};

class CpuClock {
public:
    CpuClock();
    void Reset();
    bool Read(HANDLE hThread, CpuStamp& out);
    // a에서 b까지 쓴 CPU 시간 (µs). 아직 환산할 수 없으면 false.
    bool DeltaUs(const CpuStamp& a, const CpuStamp& b, uint32_t& us) const;

private:
    // 스레드 사이클 수(문맥 전환 단위로 정확)를 쓰고, 그것을 못 쓰는 환경에서는 스레드 시간(타이머 눈금 단위)을 쓴다.
    bool     m_cycles;
    uint32_t m_epoch;
    double   m_cycPerUs;        // 0 = 아직 모름
    uint64_t m_qpc0, m_tsc0;    // 사이클 속도를 재는 기준
    uint64_t m_cyc0, m_time0;   // 사이클 수와 스레드 시간을 견주는 기준
    bool     m_base, m_checked;
};

// Wait Chain Traversal: 스레드가 기다리는 대상과 그것을 쥔 스레드를 따라간다.
// 임계 영역, 뮤텍스, SendMessage, COM, ALPC, 스레드/프로세스 종료 대기를 따라갈 수 있다.
// 이벤트, 세마포어, SRW 락처럼 주인이 없는 것은 따라가지 못한다.
class WaitChain {
public:
    WaitChain();
    ~WaitChain();
    bool Open();
    void Close();
    // chain[0]은 tid 자신. 다른 프로세스의 스레드에는 그 실행 파일 이름을 붙인다.
    bool Get(DWORD tid, DWORD selfPid, std::vector<WaitNode>& chain, bool& cycle);

private:
    HMODULE m_adv;
    void*   m_session;
    void*   m_get;
    void*   m_close;
};

// 임계 영역은 Wait Chain Traversal이 쥔 스레드를 알려 주지 않는다 (Windows 10 이후). 대신 직접 찾는다.
// words(기다리는 스레드의 레지스터와 스택 맨 위의 값들) 가운데 "다른 스레드가 쥐고 있고 기다리는 스레드가 있는
// 임계 영역"을 가리키는 값을 찾아, 그것을 쥔 스레드를 돌려준다. 대상의 메모리를 읽기만 한다.
bool FindContendedCriticalSection(HANDLE hProcess, DWORD pid, DWORD waiterTid, const std::vector<uint64_t>& words,
                                  uint64_t& csAddr, DWORD& ownerTid);
// 스택 맨 위가 락(임계 영역, SRW 락, 조건 변수)을 기다리는 시스템 호출인가
bool IsLockWaitTop(SymbolResolver& sym, const std::vector<uint64_t>& frames);

// ---- 표시 ----

// 대기 사슬을 한 줄로: "임계 영역 → 스레드 1234 (실행 중)". 기다리는 대상을 모르면 빈 문자열.
std::wstring ChainText(const std::vector<WaitNode>& chain);
// 호출 스택 맨 위의 시스템 호출로 짐작한 대기 종류: "Sleep", "파일 I/O" 등. 모르면 빈 문자열.
std::wstring WaitKindText(SymbolResolver& sym, const std::vector<uint64_t>& frames);

// 표본 여러 개를 모은 것
struct StallSummary {
    size_t   samples;
    size_t   waiting;         // 그중 기다리고 있던 표본 (CPU를 절반도 쓰지 않은 것)
    uint64_t spanUs, cpuUs;   // 잰 것의 합 (spanUs 0 = 재지 못함)
    bool     deadlock;
    std::wstring wait;        // 기다리던 표본에서 가장 자주 나온 대상 (사슬, 없으면 스택으로 짐작한 종류)
    size_t   waitHits;
    uint32_t ownerTid;        // 그 대상을 쥐고 있던 스레드 (0 = 모름)
    StallSummary() : samples(0), waiting(0), spanUs(0), cpuUs(0), deadlock(false), waitHits(0), ownerTid(0) {}
    double CpuPct() const { return spanUs ? (double)cpuUs * 100.0 / (double)spanUs : -1.0; }
};
void SummarizeStall(SymbolResolver& sym, const std::vector<StackSample>& samples, StallSummary& out);
// 기다린 대상 한 줄: "임계 영역 → 스레드 1234 (실행 중)", 여럿이 섞였으면 " (대기 표본 9개 중 6개)"를 붙인다.
std::wstring WaitTargetText(const StallSummary& s);
// "대기 중 (CPU 3%) · 임계 영역 → 스레드 1234 (실행 중)". 아는 것이 없으면 빈 문자열.
std::wstring StallText(const StallSummary& s);
// CPU 비율을 따로 잰 값으로 준다 (구간 전체에서 잰 값이 표본 사이에서 잰 값보다 정확하다). 음수 = 모름.
std::wstring StallText(double cpuPct, const StallSummary& s);
std::wstring StallText(SymbolResolver& sym, const StackSample& s);
// CPU를 쓴 비율로 나눈 말: "CPU 사용 중", "대기 중", "CPU 사용과 대기가 섞임"
const wchar_t* StallKindName(double cpuPctOfBusy);

}  // namespace mqm
