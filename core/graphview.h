// graphview.h - 그래프 그리기. MFC 없이 GDI만 써서 앱과 콘솔 도구가 함께 쓴다.
//
// 보기 방식 네 가지:
//   원인 띠       밀린 구간을 원인별 색 띠로 표시하고 그 아래에 고른 줄을 그린다
//   큐 흐름       고른 줄만 그린다 (기본은 네 줄 모두)
//   스레드 시간표 UI 스레드가 한 일을 시간순 블록으로 확대해 그린다
//   메시지별      큐에 쌓인 수와 스레드 점유를 메시지별로 쌓아 그린다
#pragma once

#include "analyzer.h"
#include "diagnose.h"

namespace mqm {

enum GraphMode { GV_CAUSE = 0, GV_FLOW = 1, GV_TIMELINE = 2, GV_BYMSG = 3, GV_COUNT = 4 };
enum GraphRow { GR_QUEUE = 1, GR_RATE = 2, GR_WAIT = 4, GR_OCC = 8, GR_ALL = 15 };

struct GraphHit {
    enum Kind { NONE = 0, TIME, INCIDENT, SPAN };
    int      kind;
    uint64_t qpc;       // TIME: 누른 시각, SPAN: 블록의 시작, INCIDENT: 구간의 가운데
    uint64_t qpcTo;     // SPAN: 블록의 끝
    int      incident;  // INCIDENT: Incidents()의 번호
    GraphHit() : kind(NONE), qpc(0), qpcTo(0), incident(-1) {}
};

// 원인의 색. 스레드 점유 줄의 색과 같은 뜻이다 (폭주 = 짧은 처리, 느린 처리, 펌프 안, 펌프 밖).
COLORREF CauseColor(int cause);

class GraphView {
public:
    GraphView();

    void SetMode(int mode);
    int  Mode() const { return m_mode; }
    void SetRows(int mode, int mask);  // 원인 띠와 큐 흐름은 표시할 줄을 따로 기억한다
    int  Rows(int mode) const;
    void SetRangeSec(int sec);         // 0 = 전체
    int  RangeSec() const { return m_rangeSec; }
    void Reset();                      // 새 세션이나 파일을 열 때

    // 데이터를 다시 가져온다. live는 지금 연결되어 수집 중일 때만 준다.
    void Update(Analyzer& an, const LiveHint* live);
    void Draw(HDC dc, const RECT& rc, HFONT font, int dpi);

    bool SetHover(int x, int y);       // 없으면 (-1, -1). 다시 그려야 하면 true
    GraphHit Click(int x, int y);      // 그래프 안에서 처리한 것(확대 위치 이동)은 NONE을 돌려준다
    bool Wheel(int delta);             // 스레드 시간표의 확대 폭. 바뀌었으면 true

    const std::vector<Incident>& Incidents() const { return m_inc; }
    uint64_t BucketQpc(uint64_t absBucket) const;

private:
    struct Agg {
        bool     any;
        uint32_t maxWaitMs, maxDurUs, postFail;
        double   shortPct, slowPct, sentPct, gapPct;
        double   cpuPct;           // UI 스레드가 CPU를 쓴 비율. 재지 못했으면 음수
        double   rateIn, rateOut;  // 초당. 모르면 음수
        int      depth;            // 측정값 (-1 = 없음)
        int      est;              // 추정값 (-1 = 없음)
    };
    struct Block {
        RECT   rc;
        size_t span;
    };
    struct Tip {
        std::vector<std::wstring> lines;
    };

    int  S(int px) const { return ::MulDiv(px, m_dpi, 96); }
    size_t TotalBuckets() const;
    int  XofBucket(double absBucket) const;      // 줄 그래프의 x (m_left..m_right)
    int64_t BucketAtX(int x) const;              // m_series의 번호, 없으면 -1
    Agg  AggregateAt(int px) const;              // px = 0..width-1
    uint64_t ZoomEnd() const;
    uint64_t ZoomSpan() const;
    int  XofZoom(uint64_t qpc) const;
    std::wstring EntityName(uint64_t key) const;
    std::wstring IncidentText(int idx);

    void DrawEmpty(HDC dc, const RECT& rc);
    void DrawRows(HDC dc, const RECT& rc);
    void DrawStrip(HDC dc, int top, int height, bool labels);
    void DrawRowQueue(HDC dc, const RECT& p);
    void DrawRowRate(HDC dc, const RECT& p);
    void DrawRowWait(HDC dc, const RECT& p);
    void DrawRowOcc(HDC dc, const RECT& p);
    void DrawBands(HDC dc, const RECT& p);
    void DrawTimeAxis(HDC dc, int y);
    void DrawTimeline(HDC dc, const RECT& rc);
    void DrawByMsg(HDC dc, const RECT& rc);
    void DrawStack(HDC dc, const RECT& p, bool queue, double ymax);
    void DrawTip(HDC dc, const RECT& rc, const Tip& tip);
    void HoverRows(Tip& tip);
    void HoverTimeline(Tip& tip);
    void HoverByMsg(Tip& tip);
    void PickEntities();

    int      m_mode;
    int      m_rows[GV_COUNT];
    int      m_rangeSec;
    Analyzer* m_an;

    // 데이터
    std::vector<Bucket> m_series;
    uint64_t m_first;
    std::vector<int32_t> m_est;     // 칸마다 추정한 큐 깊이 (-1 = 없음)
    uint32_t m_thrWait;
    double   m_thrDur;
    std::vector<Incident> m_inc;
    std::vector<std::wstring> m_incText;  // 설명 (처음 필요할 때 만든다)
    // 스레드 시간표
    uint64_t m_zoomEnd;             // 0 = 가장 최근을 따라감
    double   m_zoomSec;
    std::vector<WorkSpan> m_spans;
    std::vector<uint64_t> m_sampleQpc;
    std::vector<Block> m_blocks;
    // 메시지별
    std::vector<std::vector<WinEntry> > m_wins;
    uint64_t m_winFirst;
    uint64_t m_slotKey[5];          // 색 자리마다 맡은 메시지 (0 = 비어 있음)
    bool     m_others;

    // 그릴 때 정해지는 배치 (마우스 처리에 쓴다)
    int      m_dpi, m_lineH, m_charW;
    int      m_left, m_right;
    RECT     m_stripRc, m_plotsRc, m_overRc, m_lanesRc;
    std::vector<Agg> m_px;
    int      m_hoverX, m_hoverY;
};

}  // namespace mqm
