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
                    const std::vector<std::pair<uint64_t, std::wstring> >& syms);
    void Clear();

    std::wstring Resolve(uint64_t addr);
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
};

}  // namespace mqm
