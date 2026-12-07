// graphview.h - 그래프 그리기. MFC 없이 GDI만 써서 앱과 콘솔 도구가 함께 쓴다.
//
// 큐에 쌓인 수와 UI 스레드 점유를 메시지별로 쌓아 그린다 (1초 단위).
// 어떤 메시지가 큐를 채우고 있는지, 어떤 메시지가 스레드 시간을 쓰는지가 색으로 바로 보인다.
// 구간 표시가 있으면 그 시각에 세로줄과 구간 번호를 그리고, 고른 구간은 바탕색으로 표시한다.
#pragma once

#include "analyzer.h"

namespace mqm {

class GraphView {
public:
    GraphView();

    void SetRangeSec(int sec);         // 0 = 전체
    int  RangeSec() const { return m_rangeSec; }
    void Reset();                      // 새 세션이나 파일을 열 때

    void Update(Analyzer& an);         // 데이터를 다시 가져온다
    void Draw(HDC dc, const RECT& rc, HFONT font, int dpi);

    bool SetHover(int x, int y);       // 없으면 (-1, -1). 다시 그려야 하면 true
    uint64_t Click(int x, int y);      // 누른 곳의 시각 (QPC). 그래프 밖이면 0
    // 고른 구간 (구간이 시작하는 시각으로 가리킨다). on = false면 고른 구간 없음.
    void SetSelection(bool on, uint64_t fromQpc);

private:
    struct Tip {
        std::vector<std::wstring> lines;
    };

    int  S(int px) const { return ::MulDiv(px, m_dpi, 96); }
    uint64_t BucketQpc(uint64_t absBucket) const;
    size_t TotalBuckets() const;
    int  XofBucket(double absBucket) const;      // 그래프의 x (m_left..m_right)
    int64_t BucketAtX(int x) const;              // m_series의 번호, 없으면 -1
    int  XofQpc(uint64_t qpc) const;
    uint64_t QpcAtX(int x) const;                // 그래프 밖이면 0
    const Section* SectionAt(uint64_t qpc) const;
    void DrawSelection(HDC dc, const RECT& p);
    void DrawMarkers(HDC dc);
    std::wstring EntityName(uint64_t key) const;

    void DrawEmpty(HDC dc, const RECT& rc);
    void DrawTimeAxis(HDC dc, int y);
    void DrawByMsg(HDC dc, const RECT& rc);
    void DrawStack(HDC dc, const RECT& p, bool queue, double ymax);
    void DrawTip(HDC dc, const RECT& rc, const Tip& tip);
    void HoverByMsg(Tip& tip);
    void PickEntities();

    int      m_rangeSec;
    Analyzer* m_an;

    // 데이터
    std::vector<Bucket> m_series;   // 시간 축을 정하는 데만 쓴다
    uint64_t m_first;
    std::vector<std::vector<WinEntry> > m_wins;
    uint64_t m_winFirst;
    uint64_t m_slotKey[5];          // 색 자리마다 맡은 메시지 (0 = 비어 있음)
    bool     m_others;
    std::vector<Section> m_sections;
    uint32_t m_queueLimit;  // 큐 한도 (한도 선을 그리는 높이)
    bool     m_selOn;
    uint64_t m_selFrom;

    // 그릴 때 정해지는 배치 (마우스 처리에 쓴다)
    int      m_dpi, m_lineH, m_charW;
    int      m_left, m_right;
    RECT     m_plotsRc;
    int      m_hoverX, m_hoverY;
};

}  // namespace mqm
