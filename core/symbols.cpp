#include "symbols.h"
#include <dbghelp.h>
#include <psapi.h>
#include <string.h>

#if defined(_MSC_VER)
#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "psapi.lib")
#endif

namespace mqm {

SymbolResolver::SymbolResolver() : m_hProcess(NULL), m_dbgTried(false), m_dbgOk(false), m_lastRefresh(0)
{
}

SymbolResolver::~SymbolResolver()
{
    Detach();
}

void SymbolResolver::AttachLive(HANDLE hProcess)
{
    Detach();
    AutoLock lk(m_lock);
    m_cache.clear();
    m_src.clear();
    m_modules.clear();
    m_dbgTried = false;
    m_dbgOk = false;
    m_lastRefresh = 0;
    // 대상 핸들을 따로 복제해 둔다. 세션이 먼저 닫혀도 안전하다.
    HANDLE dup = NULL;
    if (hProcess && DuplicateHandle(GetCurrentProcess(), hProcess, GetCurrentProcess(), &dup, 0, FALSE,
                                    DUPLICATE_SAME_ACCESS)) {
        m_hProcess = dup;
    }
}

void SymbolResolver::Detach()
{
    AutoLock lk(m_lock);
    if (m_hProcess) {
        if (m_dbgOk) SymCleanup(m_hProcess);
        CloseHandle(m_hProcess);
        m_hProcess = NULL;
    }
    m_dbgOk = false;
    m_dbgTried = false;
}

void SymbolResolver::SetOffline(const std::vector<ModuleInfo>& mods,
                                const std::vector<std::pair<uint64_t, std::wstring> >& syms, const SourceList& sources)
{
    Detach();
    AutoLock lk(m_lock);
    m_modules = mods;
    m_cache.clear();
    m_src.clear();
    for (size_t i = 0; i < syms.size(); i++) m_cache[syms[i].first] = syms[i].second;
    for (size_t i = 0; i < sources.size(); i++) m_src[sources[i].first] = sources[i].second;
}

void SymbolResolver::Clear()
{
    Detach();
    AutoLock lk(m_lock);
    m_modules.clear();
    m_cache.clear();
    m_src.clear();
}

// 잠금을 잡은 상태에서 호출한다.
void SymbolResolver::RefreshModules()
{
    if (!m_hProcess) return;
    if (WaitForSingleObject(m_hProcess, 0) != WAIT_TIMEOUT) return;  // 대상이 끝났으면 기존 표를 유지한다
    HMODULE mods[1024];
    DWORD needed = 0;
    if (!EnumProcessModulesEx(m_hProcess, mods, sizeof(mods), &needed, LIST_MODULES_ALL)) return;
    DWORD count = needed / sizeof(HMODULE);
    if (count > 1024) count = 1024;
    std::vector<ModuleInfo> list;
    for (DWORD i = 0; i < count; i++) {
        MODULEINFO mi;
        wchar_t name[MAX_PATH];
        if (!GetModuleInformation(m_hProcess, mods[i], &mi, sizeof(mi))) continue;
        if (!GetModuleBaseNameW(m_hProcess, mods[i], name, MAX_PATH)) continue;
        ModuleInfo m;
        m.base = (uint64_t)(uintptr_t)mi.lpBaseOfDll;
        m.size = mi.SizeOfImage;
        m.name = name;
        list.push_back(m);
    }
    if (!list.empty()) m_modules.swap(list);
}

bool SymbolResolver::EnsureDbgHelp()
{
    if (m_dbgTried) return m_dbgOk;
    m_dbgTried = true;
    if (!m_hProcess) return false;
    SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS |
                  SYMOPT_NO_PROMPTS);
    m_dbgOk = SymInitializeW(m_hProcess, NULL, TRUE) != FALSE;
    return m_dbgOk;
}

std::wstring SymbolResolver::ModuleOffset(uint64_t addr)
{
    for (size_t i = 0; i < m_modules.size(); i++) {
        const ModuleInfo& m = m_modules[i];
        if (addr >= m.base && addr < m.base + m.size)
            return Fmt(L"%ls+0x%llX", m.name.c_str(), (unsigned long long)(addr - m.base));
    }
    return L"";
}

std::wstring SymbolResolver::Resolve(uint64_t addr)
{
    if (addr == 0) return L"";
    AutoLock lk(m_lock);
    std::map<uint64_t, std::wstring>::iterator it = m_cache.find(addr);
    if (it != m_cache.end()) return it->second;

    std::wstring text;
    std::wstring modOff = ModuleOffset(addr);
    if (modOff.empty() && m_hProcess) {
        DWORD now = GetTickCount();
        if (m_lastRefresh == 0 || now - m_lastRefresh > 1000) {
            m_lastRefresh = now ? now : 1;
            RefreshModules();
            if (m_dbgOk) SymRefreshModuleList(m_hProcess);
            modOff = ModuleOffset(addr);
        }
    }

    if (m_hProcess && EnsureDbgHelp()) {
        union {
            SYMBOL_INFOW info;
            char buf[sizeof(SYMBOL_INFOW) + 512 * sizeof(wchar_t)];
        } u;
        memset(&u, 0, sizeof(u));
        u.info.SizeOfStruct = sizeof(SYMBOL_INFOW);
        u.info.MaxNameLen = 512;
        DWORD64 disp = 0;
        if (SymFromAddrW(m_hProcess, (DWORD64)addr, &disp, &u.info)) {
            std::wstring mod;
            size_t plus = modOff.find(L'+');
            if (plus != std::wstring::npos) mod = modOff.substr(0, plus);
            text = Fmt(L"%ls!%ls+0x%llX", mod.c_str(), u.info.Name, (unsigned long long)disp);
            IMAGEHLP_LINEW64 line;
            memset(&line, 0, sizeof(line));
            line.SizeOfStruct = sizeof(line);
            DWORD ldisp = 0;
            // 기록된 주소는 호출 다음 명령(돌아올 주소)이다. 호출한 줄을 얻으려면 한 바이트 앞을 찾는다.
            if (SymGetLineFromAddrW64(m_hProcess, (DWORD64)addr - 1, &ldisp, &line) && line.FileName) {
                SourceLoc loc;
                loc.file = line.FileName;  // DbgHelp가 다음 호출에서 버퍼를 다시 쓰므로 바로 복사한다
                loc.line = (uint32_t)line.LineNumber;
                std::wstring file = loc.file;
                size_t slash = file.find_last_of(L"\\/");
                if (slash != std::wstring::npos) file = file.substr(slash + 1);
                text += Fmt(L" (%ls:%u)", file.c_str(), (unsigned)loc.line);

                // 함수의 범위 (같은 파일 안에 있을 때만)
                if (u.info.Size > 0) {
                    IMAGEHLP_LINEW64 fl;
                    memset(&fl, 0, sizeof(fl));
                    fl.SizeOfStruct = sizeof(fl);
                    if (SymGetLineFromAddrW64(m_hProcess, u.info.Address, &ldisp, &fl) && fl.FileName &&
                        _wcsicmp(fl.FileName, loc.file.c_str()) == 0 && fl.LineNumber <= loc.line) {
                        loc.funcFirst = (uint32_t)fl.LineNumber;
                        memset(&fl, 0, sizeof(fl));
                        fl.SizeOfStruct = sizeof(fl);
                        if (SymGetLineFromAddrW64(m_hProcess, u.info.Address + u.info.Size - 1, &ldisp, &fl) &&
                            fl.FileName && _wcsicmp(fl.FileName, loc.file.c_str()) == 0 && fl.LineNumber >= loc.line)
                            loc.funcLast = (uint32_t)fl.LineNumber;
                    }
                }
                m_src[addr] = loc;
            }
        }
    }
    if (text.empty()) text = modOff;
    if (text.empty()) text = Fmt(L"0x%llX", (unsigned long long)addr);
    // 모듈조차 못 찾은 주소는 나중에 다시 시도할 수 있게 캐시하지 않는다.
    if (!modOff.empty() || !m_hProcess) m_cache[addr] = text;
    return text;
}

bool SymbolResolver::GetSource(uint64_t addr, SourceLoc& out)
{
    if (addr == 0) return false;
    Resolve(addr);  // 아직 변환하지 않은 주소라면 여기서 채워진다
    AutoLock lk(m_lock);
    std::map<uint64_t, SourceLoc>::const_iterator it = m_src.find(addr);
    if (it == m_src.end() || it->second.file.empty() || it->second.line == 0) return false;
    out = it->second;
    return true;
}

void SymbolResolver::GetSources(SourceList& out)
{
    AutoLock lk(m_lock);
    out.assign(m_src.begin(), m_src.end());
}

void SymbolResolver::GetModules(std::vector<ModuleInfo>& out)
{
    AutoLock lk(m_lock);
    RefreshModules();
    out = m_modules;
}

void SymbolResolver::GetResolved(std::vector<std::pair<uint64_t, std::wstring> >& out)
{
    AutoLock lk(m_lock);
    out.clear();
    for (std::map<uint64_t, std::wstring>::iterator it = m_cache.begin(); it != m_cache.end(); ++it)
        out.push_back(std::make_pair(it->first, it->second));
}

}  // namespace mqm
