#include "pch.h"
#include "GraphWnd.h"
#include "../core/format.h"
#include <math.h>

using namespace mqm;

namespace {

const COLORREF kBack = RGB(255, 255, 255);
const COLORREF kFrame = RGB(170, 170, 170);
const COLORREF kGrid = RGB(232, 232, 232);
const COLORREF kText = RGB(60, 60, 60);
const COLORREF kWait = RGB(222, 98, 86);
const COLORREF kDepth = RGB(38, 98, 196);
const COLORREF kBusy = RGB(96, 168, 96);
const COLORREF kSent = RGB(106, 148, 220);
const COLORREF kGap = RGB(230, 178, 84);
const COLORREF kDur = RGB(40, 40, 40);
const COLORREF kThreshold = RGB(170, 60, 60);
const COLORREF kHover = RGB(110, 110, 110);

// 1, 2, 5 x 10^k 중 v 이상인 가장 작은 값
double NiceCeil(double v)
{
    if (v <= 0) return 1.0;
    double p = pow(10.0, floor(log10(v)));
    double m = v / p;
    if (m <= 1.0) return p;
    if (m <= 2.0) return 2.0 * p;
    if (m <= 5.0) return 5.0 * p;
    return 10.0 * p;
}

CString NumText(double v)
{
    CString s;
    if (v >= 100.0 || v == floor(v)) s.Format(L"%.0f", v);
    else s.Format(L"%.1f", v);
    return s;
}

}  // namespace

BEGIN_MESSAGE_MAP(CGraphWnd, CWnd)
    ON_WM_PAINT()
    ON_WM_ERASEBKGND()
    ON_WM_LBUTTONDOWN()
    ON_WM_MOUSEMOVE()
    ON_WM_MOUSELEAVE()
END_MESSAGE_MAP()

CGraphWnd::CGraphWnd()
    : m_mon(NULL), m_rangeSec(60), m_first(0), m_thrWait(200), m_thrDur(50.0), m_hoverX(-1),
      m_tracking(false), m_clickQpc(0)
{
}

BOOL CGraphWnd::CreateGraph(CWnd* parent, UINT id)
{
    LPCTSTR cls = AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(NULL, IDC_CROSS));
    if (!Create(cls, L"", WS_CHILD | WS_VISIBLE, CRect(0, 0, 10, 10), parent, id)) return FALSE;

    NONCLIENTMETRICS ncm;
    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfo(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        m_font.CreateFontIndirect(&ncm.lfMessageFont);
    else
        m_font.CreateStockObject(DEFAULT_GUI_FONT);
    return TRUE;
}

void CGraphWnd::SetRangeSec(int sec)
{
    m_rangeSec = sec < 0 ? 0 : sec;
    Refresh();
}

void CGraphWnd::Refresh()
{
    if (!m_mon || !GetSafeHwnd()) return;
    size_t want = m_rangeSec > 0 ? (size_t)m_rangeSec * (1000 / kBucketMs) : 36000;
    m_mon->Data().GetSeries(want, m_series, m_first);
    m_mon->Data().GetThresholds(m_thrWait, m_thrDur);
    Invalidate(FALSE);
}

size_t CGraphWnd::TotalBuckets() const
{
    // 범위를 정했으면 데이터가 모자라도 같은 시간 축을 쓴다 (왼쪽을 비운다).
    size_t total = m_rangeSec > 0 ? (size_t)m_rangeSec * (1000 / kBucketMs) : m_series.size();
    if (total < m_series.size()) total = m_series.size();
    return total;
}

int64_t CGraphWnd::BucketAt(int x, int width) const
{
    size_t total = TotalBuckets();
    if (total == 0 || width <= 0 || x < 0 || x >= width) return -1;
    int64_t pos = (int64_t)x * (int64_t)total / width;
    int64_t offset = (int64_t)total - (int64_t)m_series.size();
    int64_t idx = pos - offset;
    if (idx < 0 || idx >= (int64_t)m_series.size()) return -1;
    return idx;
}

CGraphWnd::Agg CGraphWnd::AggregateAt(int x, int width) const
{
    Agg a;
    a.any = false;
    a.maxWaitMs = a.maxDurUs = a.dequeued = a.posted = 0;
    a.busyPct = a.sentPct = a.gapPct = 0;
    a.depth = -1;
    size_t total = TotalBuckets();
    if (total == 0 || width <= 0) return a;
    int64_t offset = (int64_t)total - (int64_t)m_series.size();
    int64_t p0 = (int64_t)x * (int64_t)total / width - offset;
    int64_t p1 = (int64_t)(x + 1) * (int64_t)total / width - offset;
    if (p1 <= p0) p1 = p0 + 1;
    uint64_t busy = 0, sent = 0, gap = 0;
    int n = 0;
    for (int64_t i = p0; i < p1; i++) {
        if (i < 0 || i >= (int64_t)m_series.size()) continue;
        const Bucket& b = m_series[(size_t)i];
        if (b.maxWaitMs > a.maxWaitMs) a.maxWaitMs = b.maxWaitMs;
        if (b.maxDurUs > a.maxDurUs) a.maxDurUs = b.maxDurUs;
        a.dequeued += b.dequeued;
        a.posted += b.posted;
        if (b.depth > a.depth) a.depth = b.depth;
        busy += b.busyUs;
        sent += b.sentUs;
        gap += b.gapUs;
        n++;
    }
    if (n > 0) {
        a.any = true;
        double span = (double)n * kBucketMs * 1000.0;  // us
        a.busyPct = (double)busy * 100.0 / span;
        a.sentPct = (double)sent * 100.0 / span;
        a.gapPct = (double)gap * 100.0 / span;
    }
    return a;
}

BOOL CGraphWnd::OnEraseBkgnd(CDC*)
{
    return TRUE;
}

void CGraphWnd::OnPaint()
{
    CPaintDC dc(this);
    CRect rc;
    GetClientRect(&rc);
    if (rc.Width() <= 0 || rc.Height() <= 0) return;
    CDC mem;
    if (!mem.CreateCompatibleDC(&dc)) return;
    CBitmap bmp;
    if (!bmp.CreateCompatibleBitmap(&dc, rc.Width(), rc.Height())) return;
    CBitmap* oldBmp = mem.SelectObject(&bmp);
    Draw(mem, rc);
    dc.BitBlt(0, 0, rc.Width(), rc.Height(), &mem, 0, 0, SRCCOPY);
    mem.SelectObject(oldBmp);
}

void CGraphWnd::Draw(CDC& dc, const CRect& rc)
{
    dc.FillSolidRect(&rc, kBack);
    CFont* oldFont = dc.SelectObject(&m_font);
    dc.SetBkMode(TRANSPARENT);
    dc.SetTextColor(kText);

    TEXTMETRIC tm;
    dc.GetTextMetrics(&tm);
    const int lineH = tm.tmHeight + 2;
    const int marginL = tm.tmAveCharWidth * 9;
    const int marginR = tm.tmAveCharWidth * 9;
    const int left = rc.left + marginL;
    const int right = rc.right - marginR;
    const int width = right - left;
    m_plot.SetRect(left, rc.top, right, rc.bottom);
    if (width < 20 || rc.Height() < lineH * 6) {
        dc.SelectObject(oldFont);
        return;
    }

    // 세로 배치: [제목A][그래프A][제목B][그래프B][시간축]
    const int avail = rc.Height() - lineH * 3 - 6;
    const int hA = avail / 2;
    const int hB = avail - hA;
    CRect ra(left, rc.top + lineH + 2, right, rc.top + lineH + 2 + hA);
    CRect rb(left, ra.bottom + lineH + 2, right, ra.bottom + lineH + 2 + hB);

    // 눈금 범위
    double maxWait = (double)m_thrWait * 1.25;
    double maxDepth = 10.0;
    double maxDur = m_thrDur * 1.25;
    for (size_t i = 0; i < m_series.size(); i++) {
        const Bucket& b = m_series[i];
        if ((double)b.maxWaitMs > maxWait) maxWait = (double)b.maxWaitMs;
        if ((double)b.depth > maxDepth) maxDepth = (double)b.depth;
        if ((double)b.maxDurUs / 1000.0 > maxDur) maxDur = (double)b.maxDurUs / 1000.0;
    }
    if (maxWait < 100.0) maxWait = 100.0;
    if (maxDur < 10.0) maxDur = 10.0;
    maxWait = NiceCeil(maxWait);
    maxDepth = NiceCeil(maxDepth);
    maxDur = NiceCeil(maxDur);

    // 제목
    dc.SetTextColor(kWait);
    CString t1 = L"큐 대기 시간(ms)";
    dc.TextOut(left, rc.top, t1);
    int tx = left + dc.GetTextExtent(t1).cx + tm.tmAveCharWidth * 2;
    dc.SetTextColor(kDepth);
    dc.TextOut(tx, rc.top, CString(L"큐 깊이(건)"));

    int ty = ra.bottom + 2;
    tx = left;
    struct Legend { COLORREF c; const wchar_t* s; };
    const Legend legends[] = {
        {kBusy, L"메시지 처리(%)"}, {kSent, L"Sent 처리(%)"}, {kGap, L"펌프 밖(%)"}, {kDur, L"최대 처리 시간(ms)"}};
    for (int i = 0; i < 4; i++) {
        dc.SetTextColor(legends[i].c);
        CString s(legends[i].s);
        dc.TextOut(tx, ty, s);
        tx += dc.GetTextExtent(s).cx + tm.tmAveCharWidth * 2;
    }
    dc.SetTextColor(kText);

    // 가로 격자 (4등분)
    for (int k = 1; k < 4; k++) {
        dc.FillSolidRect(ra.left, ra.bottom - ra.Height() * k / 4, ra.Width(), 1, kGrid);
        dc.FillSolidRect(rb.left, rb.bottom - rb.Height() * k / 4, rb.Width(), 1, kGrid);
    }

    // 막대
    CPen depthPen(PS_SOLID, 2, kDepth);
    CPen durPen(PS_SOLID, 1, kDur);
    bool haveDepth = false, haveDur = false;
    CPoint lastDepth, lastDur;
    for (int x = 0; x < width; x++) {
        Agg a = AggregateAt(x, width);
        if (!a.any) continue;
        int px = left + x;

        // A: 대기 시간
        if (a.maxWaitMs > 0) {
            int h = (int)((double)a.maxWaitMs * ra.Height() / maxWait);
            if (h < 1) h = 1;
            if (h > ra.Height()) h = ra.Height();
            dc.FillSolidRect(px, ra.bottom - h, 1, h, kWait);
        }
        // A: 큐 깊이 (표본이 있는 지점끼리 잇는다)
        if (a.depth >= 0) {
            int h = (int)((double)a.depth * (ra.Height() - 2) / maxDepth);
            CPoint pt(px, ra.bottom - 1 - h);
            CPen* op = dc.SelectObject(&depthPen);
            if (haveDepth) {
                dc.MoveTo(lastDepth);
                dc.LineTo(pt);
            } else {
                dc.MoveTo(pt);
                dc.LineTo(pt.x + 1, pt.y);
            }
            dc.SelectObject(op);
            lastDepth = pt;
            haveDepth = true;
        }

        // B: 점유율 (아래부터 메시지 처리, Sent, 펌프 밖)
        double pct[3] = {a.busyPct, a.sentPct, a.gapPct};
        const COLORREF col[3] = {kBusy, kSent, kGap};
        int base = rb.bottom;
        double used = 0;
        for (int k = 0; k < 3; k++) {
            double p = pct[k];
            if (used + p > 100.0) p = 100.0 - used;
            if (p <= 0) continue;
            int h = (int)(p * rb.Height() / 100.0 + 0.5);
            if (h < 1) h = 1;
            if (base - h < rb.top) h = base - rb.top;
            if (h > 0) dc.FillSolidRect(px, base - h, 1, h, col[k]);
            base -= h;
            used += p;
        }
        // B: 최대 처리 시간
        if (a.dequeued > 0) {
            double ms = (double)a.maxDurUs / 1000.0;
            int h = (int)(ms * (rb.Height() - 2) / maxDur);
            if (h > rb.Height() - 2) h = rb.Height() - 2;
            CPoint pt(px, rb.bottom - 1 - h);
            CPen* op = dc.SelectObject(&durPen);
            if (haveDur && px - lastDur.x <= 3) {
                dc.MoveTo(lastDur);
                dc.LineTo(pt);
            } else {
                dc.MoveTo(pt);
                dc.LineTo(pt.x + 1, pt.y);
            }
            dc.SelectObject(op);
            lastDur = pt;
            haveDur = true;
        }
    }

    // 임계선
    CPen thrPen(PS_DOT, 1, kThreshold);
    CPen* oldPen = dc.SelectObject(&thrPen);
    if ((double)m_thrWait <= maxWait) {
        int y = ra.bottom - (int)((double)m_thrWait * ra.Height() / maxWait);
        dc.MoveTo(ra.left, y);
        dc.LineTo(ra.right, y);
    }
    if (m_thrDur <= maxDur) {
        int y = rb.bottom - 1 - (int)(m_thrDur * (rb.Height() - 2) / maxDur);
        dc.MoveTo(rb.left, y);
        dc.LineTo(rb.right, y);
    }
    dc.SelectObject(oldPen);

    // 테두리
    CBrush frameBrush(kFrame);
    dc.FrameRect(&ra, &frameBrush);
    dc.FrameRect(&rb, &frameBrush);

    // 축 숫자: 왼쪽 = 대기(ms) / 점유율(%), 오른쪽 = 깊이(건) / 처리 시간(ms)
    CRect lab;
    dc.SetTextColor(kWait);
    lab.SetRect(rc.left, ra.top, left - 4, ra.top + lineH);
    dc.DrawText(NumText(maxWait), &lab, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    lab.SetRect(rc.left, ra.bottom - lineH, left - 4, ra.bottom);
    dc.DrawText(CString(L"0"), &lab, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    dc.SetTextColor(kDepth);
    lab.SetRect(right + 4, ra.top, rc.right, ra.top + lineH);
    dc.DrawText(NumText(maxDepth), &lab, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
    dc.SetTextColor(kText);
    lab.SetRect(rc.left, rb.top, left - 4, rb.top + lineH);
    dc.DrawText(CString(L"100%"), &lab, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    lab.SetRect(rc.left, rb.bottom - lineH, left - 4, rb.bottom);
    dc.DrawText(CString(L"0"), &lab, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    dc.SetTextColor(kDur);
    lab.SetRect(right + 4, rb.top, rc.right, rb.top + lineH);
    dc.DrawText(NumText(maxDur) + L"ms", &lab, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
    dc.SetTextColor(kText);

    // 시간 축
    if (m_mon && !m_series.empty()) {
        Analyzer& an = m_mon->Data();
        const double ticksPerBucket = (double)an.Freq() * kBucketMs / 1000.0;
        size_t total = TotalBuckets();
        int64_t offset = (int64_t)total - (int64_t)m_series.size();
        for (int k = 0; k <= 4; k++) {
            int x = (width - 1) * k / 4;
            int64_t idx = (int64_t)x * (int64_t)total / width - offset;
            if (idx < 0) continue;
            uint64_t qpc = an.BaseQpc() + (uint64_t)((double)(m_first + (uint64_t)idx) * ticksPerBucket);
            std::wstring w = an.WallTime(qpc);
            if (w.size() > 8 && w[2] == L':') w = w.substr(0, 8);  // HH:MM:SS
            CString s(w.c_str());
            CSize sz = dc.GetTextExtent(s);
            int tx2 = left + x - (k == 0 ? 0 : (k == 4 ? sz.cx : sz.cx / 2));
            dc.TextOut(tx2, rb.bottom + 2, s);
        }
    } else {
        CRect msg(ra);
        dc.SetTextColor(RGB(150, 150, 150));
        dc.DrawText(CString(L"연결하거나 기록 파일을 열면 그래프가 표시됩니다."), &msg,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        dc.SetTextColor(kText);
    }

    // 마우스 위치의 값
    if (m_hoverX >= left && m_hoverX < right && m_mon && !m_series.empty()) {
        int x = m_hoverX - left;
        Agg a = AggregateAt(x, width);
        dc.FillSolidRect(m_hoverX, ra.top, 1, ra.Height(), kHover);
        dc.FillSolidRect(m_hoverX, rb.top, 1, rb.Height(), kHover);
        int64_t idx = BucketAt(x, width);
        if (a.any && idx >= 0) {
            Analyzer& an = m_mon->Data();
            const double ticksPerBucket = (double)an.Freq() * kBucketMs / 1000.0;
            uint64_t qpc = an.BaseQpc() + (uint64_t)((double)(m_first + (uint64_t)idx) * ticksPerBucket);
            CString depth = a.depth >= 0 ? CString(FmtCount((uint64_t)a.depth).c_str()) : CString(L"-");
            CString info;
            info.Format(L" %s  대기 %u ms  깊이 %s  꺼냄 %u  처리 %.0f%%  Sent %.0f%%  펌프 밖 %.0f%%  최대 처리 %s ms ",
                        (LPCWSTR)CString(an.WallTime(qpc).c_str()), a.maxWaitMs, (LPCWSTR)depth, a.dequeued,
                        a.busyPct, a.sentPct, a.gapPct, (LPCWSTR)CString(FmtMs(a.maxDurUs / 1000.0).c_str()));
            CSize sz = dc.GetTextExtent(info);
            int bx = m_hoverX + 8;
            if (bx + sz.cx > right) bx = m_hoverX - 8 - sz.cx;
            if (bx < left) bx = left;
            CRect box(bx, ra.top + 3, bx + sz.cx, ra.top + 3 + lineH);
            dc.FillSolidRect(&box, RGB(255, 255, 225));
            dc.FrameRect(&box, &frameBrush);
            dc.DrawText(info, &box, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }
    dc.SelectObject(oldFont);
}

void CGraphWnd::OnLButtonDown(UINT nFlags, CPoint point)
{
    CWnd::OnLButtonDown(nFlags, point);
    if (!m_mon || m_series.empty()) return;
    int width = m_plot.Width();
    int64_t idx = BucketAt(point.x - m_plot.left, width);
    if (idx < 0) return;
    Analyzer& an = m_mon->Data();
    const double ticksPerBucket = (double)an.Freq() * kBucketMs / 1000.0;
    m_clickQpc = an.BaseQpc() + (uint64_t)((double)(m_first + (uint64_t)idx) * ticksPerBucket);
    CWnd* parent = GetParent();
    if (parent) parent->SendMessage(WM_MQM_GRAPHCLICK, 0, 0);
}

void CGraphWnd::OnMouseMove(UINT nFlags, CPoint point)
{
    CWnd::OnMouseMove(nFlags, point);
    if (!m_tracking) {
        TRACKMOUSEEVENT tme;
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = m_hWnd;
        tme.dwHoverTime = 0;
        if (::TrackMouseEvent(&tme)) m_tracking = true;
    }
    if (m_hoverX != point.x) {
        m_hoverX = point.x;
        Invalidate(FALSE);
    }
}

void CGraphWnd::OnMouseLeave()
{
    m_tracking = false;
    m_hoverX = -1;
    Invalidate(FALSE);
}
