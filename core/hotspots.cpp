#include "hotspots.h"
#include <wctype.h>

namespace mqm {

std::wstring FuncOfText(const std::wstring& text)
{
    std::wstring s = text;
    size_t paren = s.rfind(L" (");
    if (paren != std::wstring::npos) s = s.substr(0, paren);
    size_t inl = s.find(L"  [");
    if (inl != std::wstring::npos) s = s.substr(0, inl);
    size_t plus = s.rfind(L"+0x");
    // "모듈+0x1234"처럼 함수 이름이 없는 주소는 그대로 둔다 (모듈 전체가 한 줄로 뭉치지 않게).
    if (plus != std::wstring::npos && s.find(L'!') != std::wstring::npos) s = s.substr(0, plus);
    return s;
}

bool IsLibrarySource(const std::wstring& file)
{
    std::wstring f = file;
    for (size_t i = 0; i < f.size(); i++) {
        if (f[i] == L'/') f[i] = L'\\';
        else f[i] = (wchar_t)towlower(f[i]);
    }
    static const wchar_t* const kParts[] = {
        L"\\vctools\\", L"\\minkernel\\", L"\\atlmfc\\", L"\\vc\\tools\\msvc\\", L"\\windows kits\\", L"\\ucrt\\",
        L"\\vcruntime\\", L"\\crt\\src\\", L"\\onecore\\", L"mingw-w64", L"\\libgcc\\", L"\\libstdc++",
    };
    for (size_t i = 0; i < sizeof(kParts) / sizeof(kParts[0]); i++)
        if (f.find(kParts[i]) != std::wstring::npos) return true;
    return false;
}

HotSpotTable::HotSpotTable() : m_total(0), m_seq(0), m_clearSeq(0)
{
}

void HotSpotTable::Reset()
{
    m_addr.clear();
    m_index.clear();
    m_items.clear();
    m_total = 0;
    m_seq = 0;
    m_clearSeq = 0;
}

const HotSpotTable::AddrInfo& HotSpotTable::InfoOf(SymbolResolver& sym, uint64_t addr)
{
    std::map<uint64_t, AddrInfo>::iterator it = m_addr.find(addr);
    if (it != m_addr.end()) return it->second;
    AddrInfo a;
    a.cls = 0;
    a.line = 0;
    if (sym.IsHookFrame(addr)) {
        a.cls = -1;
    } else {
        SourceChain chain;
        if (sym.GetSource(addr, chain) && !chain.empty()) {
            // 인라인된 함수가 겹쳐 있으면 안쪽부터 보면서 대상 자신의 소스를 찾는다.
            size_t use = 0;
            a.cls = 1;
            for (size_t i = 0; i < chain.size(); i++) {
                if (!IsLibrarySource(chain[i].file)) {
                    use = i;
                    a.cls = 2;
                    break;
                }
            }
            a.file = chain[use].file;
            a.line = chain[use].line;
            a.func = FuncOfText(chain[use].text.empty() ? sym.Resolve(addr) : chain[use].text);
        } else {
            a.func = FuncOfText(sym.Resolve(addr));
        }
    }
    return m_addr.insert(std::make_pair(addr, a)).first->second;
}

HotPick HotSpotTable::Pick(SymbolResolver& sym, const std::vector<uint64_t>& frames)
{
    int own = -1, lib = -1, any = -1;
    for (size_t i = 0; i < frames.size() && own < 0; i++) {
        if (frames[i] == 0) continue;
        const AddrInfo& a = InfoOf(sym, frames[i]);
        if (a.cls < 0) continue;
        if (any < 0) any = (int)i;
        if (a.cls == 2) own = (int)i;
        else if (a.cls == 1 && lib < 0) lib = (int)i;
    }
    HotPick p;
    p.frame = own >= 0 ? own : (lib >= 0 ? lib : any);
    if (p.frame < 0) return p;
    const AddrInfo& a = InfoOf(sym, frames[p.frame]);
    p.func = a.func;
    p.file = a.file;
    p.line = a.line;
    return p;
}

bool HotSpotTable::Update(Analyzer& an, SymbolResolver& sym)
{
    uint64_t clearSeq = an.SampleClearSeq();
    uint64_t seq = an.SampleSeq();
    bool changed = false;
    if (clearSeq != m_clearSeq || seq < m_seq) {
        // 집계를 지웠거나 새 세션이다. 주소 정보는 세션이 바뀌면 쓸 수 없으므로 함께 버린다.
        if (seq < m_seq) m_addr.clear();
        m_index.clear();
        m_items.clear();
        m_total = 0;
        m_clearSeq = clearSeq;
        m_seq = clearSeq;
        changed = true;
    }
    if (seq <= m_seq) return changed;

    std::vector<StackSample> fresh;
    an.GetSamplesAfter(m_seq, fresh);
    m_seq = seq;
    for (size_t i = 0; i < fresh.size(); i++) {
        const StackSample& s = fresh[i];
        HotPick p = Pick(sym, s.frames);
        if (p.frame < 0) continue;
        std::wstring key = p.file.empty() ? p.func : Fmt(L"%ls|%u|%ls", p.file.c_str(), (unsigned)p.line, p.func.c_str());
        std::map<std::wstring, size_t>::iterator it = m_index.find(key);
        if (it == m_index.end()) {
            HotSpot h;
            h.func = p.func;
            h.file = p.file;
            h.line = p.line;
            m_items.push_back(h);
            it = m_index.insert(std::make_pair(key, m_items.size() - 1)).first;
        }
        HotSpot& h = m_items[it->second];
        h.count++;
        h.lastQpc = s.qpc;
        h.seqs.push_back(s.seq);
        if (h.seqs.size() > kHotKeep) h.seqs.erase(h.seqs.begin());
        h.stall.samples++;
        if (s.spanUs) {
            h.stall.spanUs += s.spanUs;
            h.stall.cpuUs += s.cpuUs;
        }
        if (s.flags & MQM_SI_DEADLOCK) h.stall.deadlock = true;
        if (!s.spanUs || (uint64_t)s.cpuUs * 2 < s.spanUs) {
            // 기다리고 있던 표본: 무엇을 기다렸는지 센다.
            std::wstring w = ChainText(s.chain);
            uint32_t owner = w.empty() ? 0 : s.ownerTid;
            if (w.empty()) w = WaitKindText(sym, s.frames);
            if (!w.empty()) {
                std::pair<uint64_t, uint32_t>& t = h.waits[w];
                t.first++;
                if (owner) t.second = owner;
                if (t.first > h.stall.waitHits) {
                    h.stall.waitHits = (size_t)t.first;
                    h.stall.wait = w;
                    h.stall.ownerTid = t.second;
                }
            }
        }
        m_total++;
        changed = true;
    }
    return changed;
}

}  // namespace mqm
