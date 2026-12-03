// TargetWnd.h - 대상 창과 그 UI 스레드. 시나리오의 메시지는 모두 여기로 온다.
#pragma once

#include "Demo.h"

// 폭주 메시지 한 건을 처리한다 (창 메시지와 스레드 메시지가 함께 쓴다).
void DemoHandleFlood(LPARAM postedTick);

class CTargetWnd : public CWnd
{
public:
    CTargetWnd();
    BOOL CreateTarget(const RECT& rc);

protected:
    virtual void PostNcDestroy();
    afx_msg void OnPaint();
    afx_msg BOOL OnEraseBkgnd(CDC* pDC);
    afx_msg void OnTimer(UINT_PTR nIDEvent);
    afx_msg LRESULT OnFlood(WPARAM wParam, LPARAM lParam);
    afx_msg LRESULT OnSlow(WPARAM wParam, LPARAM lParam);
    afx_msg LRESULT OnSent(WPARAM wParam, LPARAM lParam);
    afx_msg LRESULT OnSelf(WPARAM wParam, LPARAM lParam);
    afx_msg LRESULT OnKick(WPARAM wParam, LPARAM lParam);
    DECLARE_MESSAGE_MAP()

private:
    void Draw(CDC& dc, const CRect& rc);

    CFont m_font;
    int   m_dpi;
};

class CTargetThread : public CWinThread
{
    DECLARE_DYNCREATE(CTargetThread)

public:
    virtual BOOL InitInstance();
    virtual BOOL OnIdle(LONG lCount);

protected:
    afx_msg void OnThreadFlood(WPARAM wParam, LPARAM lParam);
    DECLARE_MESSAGE_MAP()
};
