// GraphWnd.h - 그래프 창. 그리기와 마우스 해석은 core/graphview가 하고, 여기서는 창과 이어 주기만 한다.
#pragma once

#include "../core/monitor.h"
#include "../core/graphview.h"

// 그래프를 클릭하면 부모에게 보낸다. 누른 시각은 CGraphWnd::LastHitQpc()로 읽는다.
#define WM_MQM_GRAPHCLICK (WM_APP + 100)

class CGraphWnd : public CWnd
{
public:
    CGraphWnd();

    BOOL CreateGraph(CWnd* parent, UINT id);
    void SetMonitor(mqm::Monitor* mon) { m_mon = mon; }
    void SetRangeSec(int sec);  // 0 = 전체
    int  RangeSec() const { return m_view.RangeSec(); }
    void ResetView();           // 새 세션이나 파일을 열 때
    void Refresh();             // 데이터를 다시 가져와 그린다
    uint64_t LastHitQpc() const { return m_hitQpc; }
    void SetSelection(bool on, uint64_t fromQpc);  // 고른 구간 (시작 시각으로 가리킨다)

protected:
    afx_msg void OnPaint();
    afx_msg BOOL OnEraseBkgnd(CDC* pDC);
    afx_msg void OnLButtonDown(UINT nFlags, CPoint point);
    afx_msg void OnMouseMove(UINT nFlags, CPoint point);
    afx_msg void OnMouseLeave();
    DECLARE_MESSAGE_MAP()

private:
    mqm::Monitor*  m_mon;
    mqm::GraphView m_view;
    uint64_t       m_hitQpc;
    CFont m_font;
    int   m_dpi;
    bool  m_tracking;
};
