// symbols.h - 호출 주소를 "모듈!함수+오프셋 (파일:줄)" 형태로 바꾼다 (스레드 안전)
#pragma once

#include "util.h"
#include <map>

namespace mqm {

struct ModuleInfo {
    uint64_t base;
    uint32_t size;
    std::wstring name;
};

// 호출 주소의 소스 위치 (대상의 .pdb에 줄 정보가 있을 때만 알 수 있다).
// 함수가 인라인되어 있으면 주소 하나에 위치가 여러 개다: 가장 안쪽(실제로 호출문이 있는 곳)부터 바깥 순서.
struct SourceLoc {
    std::wstring file;   // .pdb에 적힌 전체 경로 (빌드한 PC 기준)
    uint32_t line;       // 호출한 줄 (1부터)
    uint32_t funcFirst;  // 그 함수의 첫 줄과 마지막 줄 (모르면 0)
    uint32_t funcLast;
    bool     inlined;    // 바깥 함수에 인라인된 함수 안의 위치
    std::wstring text;   // 표시용: "모듈!함수+오프셋 (파일:줄)"
    SourceLoc() : line(0), funcFirst(0), funcLast(0), inlined(false) {}
};
typedef std::vector<SourceLoc> SourceChain;
typedef std::vector<std::pair<uint64_t, SourceLoc> > SourceList;  // 같은 주소가 안쪽부터 차례로 나온다

class SymbolResolver {
public:
    SymbolResolver();
    ~SymbolResolver();

    // 실행 중인 대상에 연결한다. DbgHelp 초기화는 처음 Resolve할 때 한다.
    void AttachLive(HANDLE hProcess);
    // 대상에서 떨어진다. 이미 변환한 결과는 남는다.
    void Detach();
    // 파일에서 읽은 모듈 표와 변환 결과를 넣는다.
    void SetOffline(const std::vector<ModuleInfo>& mods,
                    const std::vector<std::pair<uint64_t, std::wstring> >& syms, const SourceList& sources);
    void Clear();

    std::wstring Resolve(uint64_t addr);
    // 대상 스레드를 잠깐 멈추고 호출 스택을 채집한다. 멈춰 있는 동안에는 레지스터와 스택 메모리만 복사하고
    // (수십~수백 µs), 스택을 따라 올라가는 일은 스레드를 다시 돌린 뒤에 복사본으로 한다.
    // frames[0]은 그 순간 실행 중이던 곳(+1, 다른 주소와 같은 방식으로 조회할 수 있게), 뒤로 갈수록 호출한 쪽.
    // qpc에는 멈춘 시각, suspendedUs에는 멈춰 있던 시간을 돌려준다.
    // words를 주면 그 순간의 레지스터 값과 스택 맨 위의 값들을 담아 준다 (기다리던 락을 찾는 데 쓴다).
    bool CaptureStack(HANDLE hThread, std::vector<uint64_t>& frames, uint64_t& qpc, uint32_t& suspendedUs,
                      size_t maxFrames, std::vector<uint64_t>* words = NULL);
    HANDLE ProcessHandle();
    // 소스 위치를 알면 true. out[0]이 가장 안쪽이다.
    bool GetSource(uint64_t addr, SourceChain& out);
    void GetSources(SourceList& out);
    // mqm이 대상에 올린 DLL 안의 주소인가 (호출 스택에서 빼기 위한 것)
    bool IsHookFrame(uint64_t addr);
    void GetModules(std::vector<ModuleInfo>& out);
    void GetResolved(std::vector<std::pair<uint64_t, std::wstring> >& out);

private:
    void RefreshModules();
    void EnsureModuleFor(uint64_t addr);
    bool EnsureDbgHelp();
    void FillRange(uint64_t funcAddr, uint32_t funcSize, SourceLoc& loc);
    std::wstring ModuleOffset(uint64_t addr);

    CsLock m_lock;
    HANDLE m_hProcess;
    bool   m_dbgTried, m_dbgOk;
    DWORD  m_lastRefresh;
    std::vector<ModuleInfo> m_modules;
    std::map<uint64_t, std::wstring> m_cache;
    std::map<uint64_t, SourceChain> m_src;
};

}  // namespace mqm
