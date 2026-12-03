// GraphWnd.h - 시계열 그래프 (위: 큐 대기 시간과 큐 깊이, 아래: 스레드 점유율과 최대 처리 시간)
#pragma once

#include "../core/monitor.h"

// 그래프를 클릭하면 부모에게 보낸다. 클릭한 시각은 CGraphWnd::ClickQpc()로 읽는다.
#define WM_MQM_GRAPHCLICK (WM_APP + 100)

class CGraphWnd : public CWnd
{
public:
    CGraphWnd();

    BOOL CreateGraph(CWnd* parent, UINT id);
    void SetMonitor(mqm::Monitor* mon) { m_mon = mon; }
    void SetRangeSec(int sec);  // 0 = 전체
    int  RangeSec() const { return m_rangeSec; }
    void Refresh();             // 데이터를 다시 가져와 그린다
    uint64_t ClickQpc() const { return m_clickQpc; }

protected:
    afx_msg void OnPaint();
    afx_msg BOOL OnEraseBkgnd(CDC* pDC);
    afx_msg void OnLButtonDown(UINT nFlags, CPoint point);
    afx_msg void OnMouseMove(UINT nFlags, CPoint point);
    afx_msg void OnMouseLeave();
    DECLARE_MESSAGE_MAP()

private:
    struct Agg {
        bool     any;
        uint32_t maxWaitMs, maxDurUs, dequeued, posted;
        double   busyPct, sentPct, gapPct;
        int      depth;
    };
    void Draw(CDC& dc, const CRect& rc);
    // 그래프 영역의 x 픽셀(0..width-1)에 해당하는 칸들을 합친다.
    Agg AggregateAt(int x, int width) const;
    int64_t BucketAt(int x, int width) const;  // 없으면 -1
    size_t TotalBuckets() const;

    mqm::Monitor* m_mon;
    int      m_rangeSec;
    std::vector<mqm::Bucket> m_series;
    uint64_t m_first;
    uint32_t m_thrWait;
    double   m_thrDur;
    CFont    m_font;
    CRect    m_plot;     // 마지막으로 그린 그래프 영역의 좌우 범위 (마우스 처리용)
    int      m_hoverX;   // 클라이언트 좌표, 없으면 -1
    bool     m_tracking;
    uint64_t m_clickQpc;
};
