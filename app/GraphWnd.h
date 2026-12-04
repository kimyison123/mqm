// GraphWnd.h - 그래프 창. 그리기와 마우스 해석은 core/graphview가 하고, 여기서는 창과 이어 주기만 한다.
#pragma once

#include "../core/monitor.h"
#include "../core/graphview.h"

// 그래프를 클릭하면 부모에게 보낸다. 무엇을 눌렀는지는 CGraphWnd::LastHit()로 읽는다.
#define WM_MQM_GRAPHCLICK (WM_APP + 100)

class CGraphWnd : public CWnd
{
public:
    CGraphWnd();

    BOOL CreateGraph(CWnd* parent, UINT id);
    void SetMonitor(mqm::Monitor* mon) { m_mon = mon; }
    void SetRangeSec(int sec);  // 0 = 전체
    int  RangeSec() const { return m_view.RangeSec(); }
    void SetMode(int mode);     // mqm::GraphMode
    int  Mode() const { return m_view.Mode(); }
    void SetRows(int mode, int mask);
    int  Rows(int mode) const { return m_view.Rows(mode); }
    void ResetView();           // 새 세션이나 파일을 열 때
    void Refresh();             // 데이터를 다시 가져와 그린다
    const mqm::GraphHit& LastHit() const { return m_hit; }
    const mqm::GraphView& View() const { return m_view; }

protected:
    afx_msg void OnPaint();
    afx_msg BOOL OnEraseBkgnd(CDC* pDC);
    afx_msg void OnLButtonDown(UINT nFlags, CPoint point);
    afx_msg void OnMouseMove(UINT nFlags, CPoint point);
    afx_msg void OnMouseLeave();
    afx_msg BOOL OnMouseWheel(UINT nFlags, short zDelta, CPoint pt);
    DECLARE_MESSAGE_MAP()

private:
    mqm::Monitor*  m_mon;
    mqm::GraphView m_view;
    mqm::GraphHit  m_hit;
    CFont m_font;
    int   m_dpi;
    bool  m_tracking;
};
