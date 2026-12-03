// DashWnd.h - 데모 현황판: 숫자 타일 6개 + 최근 60초 그래프
#pragma once

struct DashData {
    LONG64 posted, processed, fail, backlog;
    double postRate, procRate;    // 초당 건수
    DWORD  latencyMs, maxLatencyMs;
    DWORD  lastError;
    DWORD  timerGapMs;            // 마지막 WM_TIMER 이후 지난 시간
    LONG   beat;                  // WM_TIMER를 받을 때마다 1 증가
    LONG64 slowDone, sentDone, idleDone;
    bool   draining;
};

struct DashSample {
    LONG  backlog;
    DWORD latencyMs;
    LONG  fails;
};

class CDashWnd : public CWnd
{
public:
    CDashWnd();

    BOOL CreateDash(CWnd* parent, const CRect& rc, UINT id);
    void SetData(const DashData& d) { m_d = d; }
    void Push(const DashSample& s, int repeat);  // 표본 하나는 100ms
    void ClearHistory();
    void RedrawNow();  // 큐가 밀려 WM_PAINT가 오지 않아도 바로 그린다

    static CString Comma(LONG64 v);

protected:
    afx_msg void OnPaint();
    afx_msg BOOL OnEraseBkgnd(CDC* pDC);
    DECLARE_MESSAGE_MAP()

private:
    enum { kHistory = 600 };  // 60초

    void Draw(CDC& dc, const CRect& rc);
    void Tile(CDC& dc, const CRect& r, const CString& label, const CString& value, const CString& sub,
              COLORREF valueColor, COLORREF backColor);
    void Chart(CDC& dc, const CRect& r);
    int  Dpi(int px) const { return ::MulDiv(px, m_dpi, 96); }

    DashData m_d;
    std::deque<DashSample> m_hist;
    CFont m_fontSmall, m_fontBig;
    int   m_dpi;
};
