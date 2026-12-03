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

// 호출 주소의 소스 위치 (대상의 .pdb에 줄 정보가 있을 때만 알 수 있다)
struct SourceLoc {
    std::wstring file;   // .pdb에 적힌 전체 경로 (빌드한 PC 기준)
    uint32_t line;       // 호출한 줄 (1부터)
    uint32_t funcFirst;  // 그 함수의 첫 줄과 마지막 줄 (모르면 0)
    uint32_t funcLast;
    SourceLoc() : line(0), funcFirst(0), funcLast(0) {}
};
typedef std::vector<std::pair<uint64_t, SourceLoc> > SourceList;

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
    // 소스 위치를 알면 true.
    bool GetSource(uint64_t addr, SourceLoc& out);
    void GetSources(SourceList& out);
    void GetModules(std::vector<ModuleInfo>& out);
    void GetResolved(std::vector<std::pair<uint64_t, std::wstring> >& out);

private:
    void RefreshModules();
    bool EnsureDbgHelp();
    std::wstring ModuleOffset(uint64_t addr);

    CsLock m_lock;
    HANDLE m_hProcess;
    bool   m_dbgTried, m_dbgOk;
    DWORD  m_lastRefresh;
    std::vector<ModuleInfo> m_modules;
    std::map<uint64_t, std::wstring> m_cache;
    std::map<uint64_t, SourceLoc> m_src;
};

}  // namespace mqm
