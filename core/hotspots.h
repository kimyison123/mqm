// hotspots.h - 스택 표본을 "어느 줄에서 붙잡혀 있었나"로 모은다
#pragma once

#include "analyzer.h"
#include "symbols.h"
#include "waitinfo.h"
#include <map>

namespace mqm {

// 표본 하나에서 고른 지점: 스택을 위에서부터 내려오다 처음 만나는 "대상 프로그램 자신의 소스" 줄.
// 그런 줄이 없으면(.pdb 없음) 맨 위 함수.
struct HotPick {
    int          frame;   // 표본의 몇 번째 주소인지 (-1 = 고를 것이 없음)
    std::wstring func;    // "모듈!함수"
    std::wstring file;    // .pdb에 적힌 전체 경로 (모르면 빈 문자열)
    uint32_t     line;
    HotPick() : frame(-1), line(0) {}
};

struct HotSpot {
    std::wstring func;
    std::wstring file;
    uint32_t     line;
    uint64_t     count;     // 이 지점에서 잡힌 표본 수
    uint64_t     lastQpc;   // 마지막으로 잡힌 시각
    std::vector<uint64_t> seqs;  // 최근 표본의 일련번호 (오래된 것부터, 최대 kHotKeep개)
    // 이 지점에서 멈춰 있던 방식: CPU를 쓴 비율과, 기다렸다면 가장 자주 나온 대상
    StallSummary stall;
    std::map<std::wstring, std::pair<uint64_t, uint32_t> > waits;  // 대상 -> (횟수, 쥔 스레드)
    HotSpot() : line(0), count(0), lastQpc(0) {}
};

const size_t kHotKeep = 100;

class HotSpotTable {
public:
    HotSpotTable();
    void Reset();
    // 새로 들어온 표본을 반영한다. 바뀐 것이 있으면 true.
    bool Update(Analyzer& an, SymbolResolver& sym);
    const std::vector<HotSpot>& Items() const { return m_items; }
    uint64_t Total() const { return m_total; }
    // 표본 하나에서 지점을 고른다.
    HotPick Pick(SymbolResolver& sym, const std::vector<uint64_t>& frames);

private:
    struct AddrInfo {
        int cls;  // 0 = 소스 정보 없음, 1 = 라이브러리(CRT, MFC, STL 등) 소스, 2 = 대상 자신의 소스, -1 = mqm 훅
        std::wstring func, file;
        uint32_t line;
    };
    const AddrInfo& InfoOf(SymbolResolver& sym, uint64_t addr);

    std::map<uint64_t, AddrInfo> m_addr;
    std::map<std::wstring, size_t> m_index;
    std::vector<HotSpot> m_items;
    uint64_t m_total;
    uint64_t m_seq;       // 여기까지 반영했다
    uint64_t m_clearSeq;  // 이 번호 뒤의 표본만 센다
};

// 표시용: "모듈!함수+0x12 (파일:줄)"에서 "모듈!함수"만 남긴다.
std::wstring FuncOfText(const std::wstring& text);
// 컴파일러, CRT, MFC, Windows SDK처럼 대상 프로그램이 직접 쓴 것이 아닌 소스인가
bool IsLibrarySource(const std::wstring& file);

}  // namespace mqm
