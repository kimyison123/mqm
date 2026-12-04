#include "symbols.h"
#include <dbghelp.h>
#include <psapi.h>
#include <string.h>

#if defined(_MSC_VER)
#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "psapi.lib")
#endif

namespace mqm {

namespace {

// 인라인된 함수를 풀어 주는 DbgHelp 함수들. 헤더나 라이브러리에 없는 빌드 환경이 있어 실행 중에 찾는다.
typedef DWORD (WINAPI* FnInlineCount)(HANDLE, DWORD64);
typedef BOOL (WINAPI* FnInlineQuery)(HANDLE, DWORD64, DWORD, DWORD64, DWORD64, LPDWORD, LPDWORD);
typedef BOOL (WINAPI* FnInlineSym)(HANDLE, DWORD64, ULONG, PDWORD64, PSYMBOL_INFOW);
typedef BOOL (WINAPI* FnInlineLine)(HANDLE, DWORD64, ULONG, DWORD64, PDWORD, PIMAGEHLP_LINEW64);

FnInlineCount g_inlCount;
FnInlineQuery g_inlQuery;
FnInlineSym   g_inlSym;
FnInlineLine  g_inlLine;
bool          g_inlLoaded;

void LoadInlineApi()
{
    if (g_inlLoaded) return;
    g_inlLoaded = true;
    HMODULE dh = GetModuleHandleW(L"dbghelp.dll");
    if (!dh) return;
    g_inlCount = (FnInlineCount)(void*)GetProcAddress(dh, "SymAddrIncludeInlineTrace");
    g_inlQuery = (FnInlineQuery)(void*)GetProcAddress(dh, "SymQueryInlineTrace");
    g_inlSym = (FnInlineSym)(void*)GetProcAddress(dh, "SymFromInlineContextW");
    g_inlLine = (FnInlineLine)(void*)GetProcAddress(dh, "SymGetLineFromInlineContextW");
}

std::wstring FileName(const std::wstring& path)
{
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

struct SymBuf {
    union {
        SYMBOL_INFOW info;
        char buf[sizeof(SYMBOL_INFOW) + 512 * sizeof(wchar_t)];
    };
    SymBuf()
    {
        memset(buf, 0, sizeof(buf));
        info.SizeOfStruct = sizeof(SYMBOL_INFOW);
        info.MaxNameLen = 512;
    }
};

}  // namespace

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
    for (size_t i = 0; i < sources.size(); i++) m_src[sources[i].first].push_back(sources[i].second);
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
    if (m_dbgOk) LoadInlineApi();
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

// 모르는 모듈의 주소면 모듈 표를 새로 읽는다 (대상이 DLL을 나중에 올렸을 수 있다). 잠금을 잡은 상태에서 호출한다.
void SymbolResolver::EnsureModuleFor(uint64_t addr)
{
    if (!m_hProcess || !ModuleOffset(addr).empty()) return;
    DWORD now = GetTickCount();
    if (m_lastRefresh != 0 && now - m_lastRefresh <= 1000) return;
    m_lastRefresh = now ? now : 1;
    RefreshModules();
    if (m_dbgOk) SymRefreshModuleList(m_hProcess);
}

namespace {

// 스택을 따라 올라갈 때 쓰는 메모리 읽기. 스택은 멈췄을 때 떠 둔 복사본에서, 나머지(코드, 되감기 정보)는
// 대상에서 직접 읽는다. SymbolResolver의 잠금 안에서만 쓰므로 전역 변수로 둔다.
const size_t kStackCopyMax = 256 * 1024;
uint64_t g_stkBase;
size_t   g_stkLen;
const BYTE* g_stkData;

BOOL CALLBACK ReadStackMem(HANDLE hProcess, DWORD64 addr, PVOID buf, DWORD size, LPDWORD read)
{
    // addr + size로 비교하면 안 된다. 32비트 대상에서 DbgHelp가 0xFFFFFFFC 같은 주소를 물어 오면 넘쳐서 통과한다.
    if (g_stkData && addr >= g_stkBase && addr - g_stkBase < g_stkLen && size <= g_stkLen - (size_t)(addr - g_stkBase)) {
        memcpy(buf, g_stkData + (size_t)(addr - g_stkBase), size);
        if (read) *read = size;
        return TRUE;
    }
    SIZE_T got = 0;
    BOOL ok = ReadProcessMemory(hProcess, (LPCVOID)(uintptr_t)addr, buf, size, &got);
    if (read) *read = (DWORD)got;
    return ok;
}

}  // namespace

HANDLE SymbolResolver::ProcessHandle()
{
    AutoLock lk(m_lock);
    return m_hProcess;
}

bool SymbolResolver::CaptureStack(HANDLE hThread, std::vector<uint64_t>& frames, uint64_t& qpc,
                                  uint32_t& suspendedUs, size_t maxFrames, std::vector<uint64_t>* words)
{
    frames.clear();
    if (words) words->clear();
    qpc = 0;
    suspendedUs = 0;
    HANDLE hp;
    {
        AutoLock lk(m_lock);
        hp = m_hProcess;
    }
    if (!hp || !hThread) return false;

    // 1) 대상 스레드를 멈춘 동안에는 복사만 한다. 버퍼는 미리 잡아 둔다.
    std::vector<BYTE> copy(kStackCopyMax);
    CONTEXT ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ContextFlags = CONTEXT_FULL;
    uint64_t sp = 0;
    size_t len = 0;

    uint64_t t0 = QpcNow();
    if (SuspendThread(hThread) == (DWORD)-1) return false;
    BOOL ok = GetThreadContext(hThread, &ctx);
    qpc = QpcNow();
    if (ok) {
#if defined(_M_X64) || defined(__x86_64__)
        sp = ctx.Rsp;
#else
        sp = ctx.Esp;
#endif
        // 스택은 sp부터 위쪽(높은 주소)으로 쓰고 있는 부분만 있으면 된다.
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQueryEx(hp, (LPCVOID)(uintptr_t)sp, &mbi, sizeof(mbi)) == sizeof(mbi)) {
            uint64_t end = (uint64_t)(uintptr_t)mbi.BaseAddress + mbi.RegionSize;
            len = end > sp ? (size_t)(end - sp) : 0;
            if (len > kStackCopyMax) len = kStackCopyMax;
            SIZE_T got = 0;
            if (len && !ReadProcessMemory(hp, (LPCVOID)(uintptr_t)sp, &copy[0], len, &got)) len = (size_t)got;
        }
    }
    ResumeThread(hThread);
    uint64_t t1 = QpcNow();
    suspendedUs = (uint32_t)((t1 - t0) * 1000000ull / (uint64_t)QpcFreq());
    if (!ok) return false;
    if (words) {
#if defined(_M_X64) || defined(__x86_64__)
        const uint64_t regs[] = {ctx.Rcx, ctx.Rbx, ctx.Rsi, ctx.Rdi, ctx.R12, ctx.R13, ctx.R14, ctx.R15,
                                 ctx.Rdx, ctx.R8,  ctx.R9,  ctx.Rax, ctx.Rbp, ctx.R10, ctx.R11};
#else
        const uint64_t regs[] = {ctx.Ecx, ctx.Ebx, ctx.Esi, ctx.Edi, ctx.Edx, ctx.Eax, ctx.Ebp};
#endif
        words->assign(regs, regs + sizeof(regs) / sizeof(regs[0]));
        const size_t n = len / sizeof(void*) < 160 ? len / sizeof(void*) : 160;
        for (size_t i = 0; i < n; i++) {
            uintptr_t v;
            memcpy(&v, &copy[i * sizeof(void*)], sizeof(v));
            words->push_back((uint64_t)v);
        }
    }

    // 2) 복사본으로 스택을 따라 올라간다. DbgHelp는 한 번에 한 스레드만 쓸 수 있다.
    AutoLock lk(m_lock);
    if (!m_hProcess || !EnsureDbgHelp()) return false;
    STACKFRAME64 sf;
    memset(&sf, 0, sizeof(sf));
    DWORD machine;
#if defined(_M_X64) || defined(__x86_64__)
    machine = IMAGE_FILE_MACHINE_AMD64;
    sf.AddrPC.Offset = ctx.Rip;
    sf.AddrFrame.Offset = ctx.Rbp;
    sf.AddrStack.Offset = ctx.Rsp;
#else
    machine = IMAGE_FILE_MACHINE_I386;
    sf.AddrPC.Offset = ctx.Eip;
    sf.AddrFrame.Offset = ctx.Ebp;
    sf.AddrStack.Offset = ctx.Esp;
#endif
    sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Mode = AddrModeFlat;
    EnsureModuleFor(sf.AddrPC.Offset);

    g_stkBase = sp;
    g_stkLen = len;
    g_stkData = len ? &copy[0] : NULL;
    uint64_t prevSp = 0;
    for (size_t i = 0; i < maxFrames; i++) {
        if (!StackWalk64(machine, m_hProcess, hThread, &sf, &ctx, ReadStackMem, SymFunctionTableAccess64,
                         SymGetModuleBase64, NULL))
            break;
        uint64_t pc = sf.AddrPC.Offset;
        if (pc == 0) break;
        if (i > 0 && sf.AddrStack.Offset <= prevSp) break;  // 위로 올라가지 못하면 그만둔다 (깨진 스택)
        prevSp = sf.AddrStack.Offset;
        // 맨 위는 실행 중이던 명령의 주소이고 나머지는 돌아올 주소다. 조회할 때 1을 빼므로 맞춰 둔다.
        frames.push_back(i == 0 ? pc + 1 : pc);
    }
    g_stkLen = 0;
    g_stkData = NULL;
    return !frames.empty();
}

std::wstring SymbolResolver::Resolve(uint64_t addr)
{
    if (addr == 0) return L"";
    AutoLock lk(m_lock);
    std::map<uint64_t, std::wstring>::iterator it = m_cache.find(addr);
    if (it != m_cache.end()) return it->second;

    std::wstring text;
    EnsureModuleFor(addr);
    std::wstring modOff = ModuleOffset(addr);

    if (m_hProcess && EnsureDbgHelp()) {
        // 기록된 주소는 호출 다음 명령(돌아올 주소)이다. 호출문 자체를 찾으려면 한 바이트 앞을 본다.
        DWORD64 at = (DWORD64)addr - 1;
        SymBuf outer;
        DWORD64 disp = 0;
        if (SymFromAddrW(m_hProcess, at, &disp, &outer.info)) {
            std::wstring mod;
            size_t plus = modOff.find(L'+');
            if (plus != std::wstring::npos) mod = modOff.substr(0, plus);
            std::wstring outerName = Fmt(L"%ls+0x%llX", outer.info.Name, (unsigned long long)(disp + 1));
            SourceChain chain;

            // 1) 인라인된 함수들 (가장 안쪽부터). PostMessage를 부르는 함수가 인라인되어 있으면
            //    실제 호출문은 여기에 있고, 바깥 함수의 줄은 그 함수를 부른 줄일 뿐이다.
            if (g_inlCount && g_inlQuery && g_inlSym && g_inlLine) {
                DWORD count = g_inlCount(m_hProcess, at);
                DWORD ctx = 0, frame = 0;
                if (count > 0 && count < 64 && g_inlQuery(m_hProcess, at, 0, at, at, &ctx, &frame)) {
                    for (DWORD i = 0; i < count; i++, ctx++) {
                        SymBuf in;
                        DWORD64 idisp = 0;
                        IMAGEHLP_LINEW64 il;
                        memset(&il, 0, sizeof(il));
                        il.SizeOfStruct = sizeof(il);
                        DWORD ildisp = 0;
                        if (!g_inlSym(m_hProcess, at, ctx, &idisp, &in.info)) continue;
                        if (!g_inlLine(m_hProcess, at, ctx, 0, &ildisp, &il) || !il.FileName) continue;
                        SourceLoc loc;
                        loc.file = il.FileName;  // DbgHelp가 다음 호출에서 버퍼를 다시 쓰므로 바로 복사한다
                        loc.line = (uint32_t)il.LineNumber;
                        loc.inlined = true;
                        loc.text = Fmt(L"%ls!%ls (%ls:%u)  [인라인]", mod.c_str(), in.info.Name,
                                       FileName(loc.file).c_str(), (unsigned)loc.line);
                        // 인라인되지 않은 본체가 남아 있으면 함수 범위를 알 수 있다.
                        SymBuf body;
                        std::wstring full = mod;
                        size_t dot = full.find_last_of(L'.');
                        if (dot != std::wstring::npos) full = full.substr(0, dot);
                        full += L"!";
                        full += in.info.Name;
                        if (SymFromNameW(m_hProcess, full.c_str(), &body.info) && body.info.Size > 0)
                            FillRange(body.info.Address, body.info.Size, loc);
                        chain.push_back(loc);
                    }
                }
            }

            // 2) 바깥(실제) 함수
            IMAGEHLP_LINEW64 line;
            memset(&line, 0, sizeof(line));
            line.SizeOfStruct = sizeof(line);
            DWORD ldisp = 0;
            if (SymGetLineFromAddrW64(m_hProcess, at, &ldisp, &line) && line.FileName) {
                SourceLoc loc;
                loc.file = line.FileName;
                loc.line = (uint32_t)line.LineNumber;
                loc.text = Fmt(L"%ls!%ls (%ls:%u)", mod.c_str(), outerName.c_str(), FileName(loc.file).c_str(),
                               (unsigned)loc.line);
                if (outer.info.Size > 0) FillRange(outer.info.Address, outer.info.Size, loc);
                chain.push_back(loc);
            }

            // 목록에 보이는 글: 호출문이 실제로 있는 곳(가장 안쪽)을 앞세운다.
            if (!chain.empty() && chain[0].inlined) {
                text = chain[0].text.substr(0, chain[0].text.find(L"  [인라인]")) +
                       Fmt(L"  [%ls에 인라인]", outerName.c_str());
            } else if (!chain.empty()) {
                text = chain[0].text;
            } else {
                text = Fmt(L"%ls!%ls", mod.c_str(), outerName.c_str());
            }
            if (!chain.empty()) m_src[addr] = chain;
        }
    }
    if (text.empty()) text = modOff;
    if (text.empty()) text = Fmt(L"0x%llX", (unsigned long long)addr);
    // 모듈조차 못 찾은 주소는 나중에 다시 시도할 수 있게 캐시하지 않는다.
    if (!modOff.empty() || !m_hProcess) m_cache[addr] = text;
    return text;
}

// 함수의 첫 줄과 마지막 줄을 채운다 (loc와 같은 파일이고 loc의 줄을 품고 있을 때만). 잠금을 잡은 상태에서 호출한다.
void SymbolResolver::FillRange(uint64_t funcAddr, uint32_t funcSize, SourceLoc& loc)
{
    IMAGEHLP_LINEW64 fl;
    DWORD disp = 0;
    memset(&fl, 0, sizeof(fl));
    fl.SizeOfStruct = sizeof(fl);
    if (!SymGetLineFromAddrW64(m_hProcess, funcAddr, &disp, &fl) || !fl.FileName) return;
    if (_wcsicmp(fl.FileName, loc.file.c_str()) != 0 || fl.LineNumber > loc.line) return;
    uint32_t first = (uint32_t)fl.LineNumber;
    memset(&fl, 0, sizeof(fl));
    fl.SizeOfStruct = sizeof(fl);
    if (!SymGetLineFromAddrW64(m_hProcess, funcAddr + funcSize - 1, &disp, &fl) || !fl.FileName) return;
    if (_wcsicmp(fl.FileName, loc.file.c_str()) != 0 || fl.LineNumber < loc.line) return;
    loc.funcFirst = first;
    loc.funcLast = (uint32_t)fl.LineNumber;
}

bool SymbolResolver::GetSource(uint64_t addr, SourceChain& out)
{
    out.clear();
    if (addr == 0) return false;
    Resolve(addr);  // 아직 변환하지 않은 주소라면 여기서 채워진다
    AutoLock lk(m_lock);
    std::map<uint64_t, SourceChain>::const_iterator it = m_src.find(addr);
    if (it == m_src.end() || it->second.empty()) return false;
    out = it->second;
    return true;
}

bool SymbolResolver::IsHookFrame(uint64_t addr)
{
    if (addr == 0) return false;
    Resolve(addr);  // 모듈 표가 비어 있으면 여기서 채워진다
    AutoLock lk(m_lock);
    for (size_t i = 0; i < m_modules.size(); i++) {
        const ModuleInfo& m = m_modules[i];
        if (addr >= m.base && addr < m.base + m.size) return _wcsnicmp(m.name.c_str(), L"mqmhook", 7) == 0;
    }
    return false;
}

void SymbolResolver::GetSources(SourceList& out)
{
    AutoLock lk(m_lock);
    out.clear();
    for (std::map<uint64_t, SourceChain>::const_iterator it = m_src.begin(); it != m_src.end(); ++it)
        for (size_t i = 0; i < it->second.size(); i++) out.push_back(std::make_pair(it->first, it->second[i]));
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
