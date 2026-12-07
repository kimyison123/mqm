#include "pch.h"
#include "GraphWnd.h"

using namespace mqm;

BEGIN_MESSAGE_MAP(CGraphWnd, CWnd)
    ON_WM_PAINT()
    ON_WM_ERASEBKGND()
    ON_WM_LBUTTONDOWN()
    ON_WM_MOUSEMOVE()
    ON_WM_MOUSELEAVE()
END_MESSAGE_MAP()

CGraphWnd::CGraphWnd() : m_mon(NULL), m_hitQpc(0), m_dpi(96), m_tracking(false)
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
    {
        CClientDC dc(this);
        m_dpi = dc.GetDeviceCaps(LOGPIXELSY);
        if (m_dpi <= 0) m_dpi = 96;
    }
    return TRUE;
}

void CGraphWnd::SetRangeSec(int sec)
{
    m_view.SetRangeSec(sec);
    Refresh();
}

void CGraphWnd::ResetView()
{
    m_view.Reset();
}

void CGraphWnd::SetSelection(bool on, uint64_t fromQpc)
{
    m_view.SetSelection(on, fromQpc);
    if (GetSafeHwnd()) Invalidate(FALSE);
}

void CGraphWnd::Refresh()
{
    if (!m_mon || !GetSafeHwnd()) return;
    m_view.Update(m_mon->Data());
    Invalidate(FALSE);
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
    m_view.Draw(mem.GetSafeHdc(), rc, (HFONT)m_font.GetSafeHandle(), m_dpi);
    dc.BitBlt(0, 0, rc.Width(), rc.Height(), &mem, 0, 0, SRCCOPY);
    mem.SelectObject(oldBmp);
}

void CGraphWnd::OnLButtonDown(UINT nFlags, CPoint point)
{
    CWnd::OnLButtonDown(nFlags, point);
    if (!m_mon) return;
    m_hitQpc = m_view.Click(point.x, point.y);
    if (m_hitQpc == 0) return;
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
    if (m_view.SetHover(point.x, point.y)) Invalidate(FALSE);
}

void CGraphWnd::OnMouseLeave()
{
    m_tracking = false;
    if (m_view.SetHover(-1, -1)) Invalidate(FALSE);
}
