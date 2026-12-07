#include "pch.h"
#include "Demo.h"
#include "DashWnd.h"

namespace {

const COLORREF kBack = RGB(255, 255, 255);
const COLORREF kTile = RGB(246, 248, 250);
const COLORREF kTileWarn = RGB(255, 240, 224);
const COLORREF kTileBad = RGB(255, 232, 232);
const COLORREF kBorder = RGB(214, 220, 226);
const COLORREF kLabel = RGB(96, 104, 112);
const COLORREF kValue = RGB(32, 36, 40);
const COLORREF kBlue = RGB(38, 98, 196);
const COLORREF kBlueFill = RGB(214, 228, 248);
const COLORREF kOrange = RGB(222, 132, 40);
const COLORREF kRed = RGB(204, 52, 52);
const COLORREF kFailBand = RGB(255, 214, 214);
const COLORREF kGrid = RGB(234, 236, 238);
const COLORREF kFrame = RGB(170, 174, 178);
const COLORREF kGreen = RGB(52, 150, 84);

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

}  // namespace

BEGIN_MESSAGE_MAP(CDashWnd, CWnd)
    ON_WM_PAINT()
    ON_WM_ERASEBKGND()
END_MESSAGE_MAP()

CDashWnd::CDashWnd() : m_dpi(96)
{
    ZeroMemory(&m_d, sizeof(m_d));
}

CString CDashWnd::Comma(LONG64 v)
{
    CString s;
    s.Format(L"%lld", v);
    int first = v < 0 ? 1 : 0;
    for (int i = s.GetLength() - 3; i > first; i -= 3) s.Insert(i, L',');
    return s;
}

BOOL CDashWnd::CreateDash(CWnd* parent, const CRect& rc, UINT id)
{
    LPCTSTR cls = AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(NULL, IDC_ARROW));
    if (!Create(cls, L"", WS_CHILD | WS_VISIBLE, rc, parent, id)) return FALSE;

    CClientDC dc(this);
    m_dpi = dc.GetDeviceCaps(LOGPIXELSY);
    if (m_dpi <= 0) m_dpi = 96;

    NONCLIENTMETRICS ncm;
    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfo(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        LOGFONT lf = ncm.lfMessageFont;
        m_fontSmall.CreateFontIndirect(&lf);
        lf.lfHeight = lf.lfHeight * 2;
        lf.lfWeight = FW_SEMIBOLD;
        m_fontBig.CreateFontIndirect(&lf);
    } else {
        m_fontSmall.CreateStockObject(DEFAULT_GUI_FONT);
        m_fontBig.CreateStockObject(DEFAULT_GUI_FONT);
    }
    return TRUE;
}

void CDashWnd::Push(const DashSample& s, int repeat)
{
    for (int i = 0; i < repeat; i++) {
        DashSample one = s;
        if (i > 0) one.fails = 0;  // 실패 건수는 한 번만 센다
        m_hist.push_back(one);
    }
    while (m_hist.size() > (size_t)kHistory) m_hist.pop_front();
}

void CDashWnd::ClearHistory()
{
    m_hist.clear();
}

BOOL CDashWnd::OnEraseBkgnd(CDC*)
{
    return TRUE;
}

void CDashWnd::OnPaint()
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

void CDashWnd::Tile(CDC& dc, const CRect& r, const CString& label, const CString& value, const CString& sub,
                    COLORREF valueColor, COLORREF backColor)
{
    CPen pen(PS_SOLID, 1, kBorder);
    CBrush brush(backColor);
    CPen* oldPen = dc.SelectObject(&pen);
    CBrush* oldBrush = dc.SelectObject(&brush);
    dc.RoundRect(&r, CPoint(Dpi(8), Dpi(8)));
    dc.SelectObject(oldBrush);
    dc.SelectObject(oldPen);

    int pad = Dpi(8);
    CFont* oldFont = dc.SelectObject(&m_fontSmall);
    TEXTMETRIC tm;
    dc.GetTextMetrics(&tm);
    int smallH = tm.tmHeight;

    CRect line(r.left + pad, r.top + Dpi(5), r.right - pad, r.top + Dpi(5) + smallH);
    dc.SetTextColor(kLabel);
    dc.DrawText(label, &line, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    line.SetRect(r.left + pad, r.bottom - Dpi(5) - smallH, r.right - pad, r.bottom - Dpi(5));
    dc.DrawText(sub, &line, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    dc.SelectObject(&m_fontBig);
    line.SetRect(r.left + pad, r.top + Dpi(5) + smallH, r.right - pad, r.bottom - Dpi(5) - smallH);
    dc.SetTextColor(valueColor);
    dc.DrawText(value, &line, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    dc.SelectObject(oldFont);
}

void CDashWnd::Draw(CDC& dc, const CRect& rc)
{
    dc.FillSolidRect(&rc, kBack);
    dc.SetBkMode(TRANSPARENT);

    int gap = Dpi(6);
    int tileH = Dpi(66);
    int tileW = (rc.Width() - gap * 2) / 3;
    CRect t[6];
    for (int i = 0; i < 6; i++) {
        int col = i % 3, row = i / 3;
        int left = rc.left + col * (tileW + gap);
        int top = rc.top + row * (tileH + gap);
        t[i].SetRect(left, top, col == 2 ? rc.right : left + tileW, top + tileH);
    }

    CString value, sub;

    // 1행: 보낸 수 / 처리한 수 / 실패
    sub.Format(L"초당 %s건", (LPCWSTR)Comma((LONG64)(m_d.postRate + 0.5)));
    Tile(dc, t[0], L"보낸 수 (post 성공)", Comma(m_d.posted), sub, kValue, kTile);

    sub.Format(L"초당 %s건", (LPCWSTR)Comma((LONG64)(m_d.procRate + 0.5)));
    Tile(dc, t[1], L"처리한 수", Comma(m_d.processed), sub, kValue, kTile);

    if (m_d.fail > 0) {
        if (m_d.lastError == ERROR_NOT_ENOUGH_QUOTA) sub = L"오류 1816 (큐 한도 초과)";
        else sub.Format(L"오류 %u", m_d.lastError);
        Tile(dc, t[2], L"PostMessage 실패 (FALSE)", Comma(m_d.fail), sub, kRed, kTileBad);
    } else {
        Tile(dc, t[2], L"PostMessage 실패 (FALSE)", L"0", L"아직 없음", kValue, kTile);
    }

    // 2행: 밀린 수 / 대기 시간 / 화면 반응
    const LONG64 limit = g_demo.queueLimit > 0 ? g_demo.queueLimit : 10000;
    LONG64 pct = m_d.backlog * 100 / limit;
    sub.Format(L"한도 %s건의 %lld%%%s", (LPCWSTR)Comma(limit), pct, m_d.draining ? L" · 비우는 중" : L"");
    COLORREF back = kTile, color = kValue;
    if (pct >= 95) { back = kTileBad; color = kRed; }
    else if (pct >= 30) { back = kTileWarn; color = kOrange; }
    Tile(dc, t[3], L"큐에 밀린 수", Comma(m_d.backlog), sub, color, back);

    value.Format(L"%s ms", (LPCWSTR)Comma(m_d.latencyMs));
    sub.Format(L"최대 %s ms", (LPCWSTR)Comma(m_d.maxLatencyMs));
    back = kTile;
    color = kValue;
    if (m_d.latencyMs >= 1000) { back = kTileBad; color = kRed; }
    else if (m_d.latencyMs >= 200) { back = kTileWarn; color = kOrange; }
    Tile(dc, t[4], L"큐 대기 시간", value, sub, color, back);

    back = kTile;
    color = kGreen;
    if (m_d.timerGapMs >= 1000) {
        value.Format(L"%.1f초 멈춤", m_d.timerGapMs / 1000.0);
        back = kTileBad;
        color = kRed;
    } else if (m_d.timerGapMs >= 150) {
        value.Format(L"%u ms 지연", m_d.timerGapMs);
        back = kTileWarn;
        color = kOrange;
    } else {
        value = L"정상";
    }
    Tile(dc, t[5], L"대상 창 반응 (WM_TIMER)", value, L"", color, back);
    {
        // 타이머를 받을 때만 움직이는 점. 큐가 밀리면 WM_TIMER가 오지 않아 멈춘다.
        const CRect& r = t[5];
        int left = r.left + Dpi(10), right = r.right - Dpi(10);
        int y = r.bottom - Dpi(12);
        dc.FillSolidRect(left, y, right - left, 1, kBorder);
        int span = right - left - Dpi(8);
        if (span > 0) {
            int period = 80;
            int phase = (int)(m_d.beat % period);
            if (phase < 0) phase += period;
            int k = phase < period / 2 ? phase : period - phase;  // 0..40 왕복
            int x = left + Dpi(4) + span * k / (period / 2);
            CBrush dot(color);
            CPen pen(PS_SOLID, 1, color);
            CBrush* ob = dc.SelectObject(&dot);
            CPen* op = dc.SelectObject(&pen);
            dc.Ellipse(x - Dpi(4), y - Dpi(4), x + Dpi(4), y + Dpi(4));
            dc.SelectObject(op);
            dc.SelectObject(ob);
        }
    }

    CRect chart(rc.left, rc.top + (tileH + gap) * 2, rc.right, rc.bottom);
    Chart(dc, chart);
}

void CDashWnd::Chart(CDC& dc, const CRect& r)
{
    CFont* oldFont = dc.SelectObject(&m_fontSmall);
    TEXTMETRIC tm;
    dc.GetTextMetrics(&tm);
    int lh = tm.tmHeight;

    // 범례
    struct { COLORREF c; const wchar_t* text; } legend[3] = {
        { kBlue, L"밀린 수 (왼쪽 눈금)" }, { kOrange, L"대기 시간 ms (오른쪽 눈금)" }, { kRed, L"PostMessage 실패 구간" } };
    int x = r.left + Dpi(2);
    dc.SetTextColor(kLabel);
    for (int i = 0; i < 3; i++) {
        dc.FillSolidRect(x, r.top + lh / 2 - Dpi(4), Dpi(9), Dpi(9), i == 2 ? kFailBand : legend[i].c);
        if (i == 2) {
            CBrush fb(kRed);
            CRect box(x, r.top + lh / 2 - Dpi(4), x + Dpi(9), r.top + lh / 2 + Dpi(5));
            dc.FrameRect(&box, &fb);
        }
        x += Dpi(13);
        CString text(legend[i].text);
        dc.TextOut(x, r.top, text);
        x += dc.GetTextExtent(text).cx + Dpi(14);
    }

    CRect plot(r.left + Dpi(46), r.top + lh + Dpi(6), r.right - Dpi(46), r.bottom - lh - Dpi(4));
    if (plot.Width() < 20 || plot.Height() < 20) {
        dc.SelectObject(oldFont);
        return;
    }

    LONG maxBack = 0;
    DWORD maxLat = 0;
    for (size_t i = 0; i < m_hist.size(); i++) {
        if (m_hist[i].backlog > maxBack) maxBack = m_hist[i].backlog;
        if (m_hist[i].latencyMs > maxLat) maxLat = m_hist[i].latencyMs;
    }
    const double queueLimit = g_demo.queueLimit > 0 ? (double)g_demo.queueLimit : 10000.0;
    double scaleBack = maxBack >= queueLimit / 2 ? queueLimit * 1.2 : NiceCeil(maxBack > 1000 ? (double)maxBack : 1000.0);
    double scaleLat = NiceCeil(maxLat > 100 ? (double)maxLat : 100.0);

    int n = (int)m_hist.size();
    int w = plot.Width() - 1, h = plot.Height() - 1;
    // 표본 j(0 = 가장 오래된 것)의 x 좌표. 가장 최근 표본이 오른쪽 끝에 온다.
    #define SAMPLE_X(j) (plot.left + (int)((LONG64)(kHistory - n + (j)) * w / (kHistory - 1)))

    // 실패 구간
    for (int j = 0; j < n; j++) {
        if (m_hist[j].fails <= 0) continue;
        int x0 = SAMPLE_X(j);
        int x1 = SAMPLE_X(j + 1);
        if (x1 <= x0) x1 = x0 + 1;
        if (x1 > plot.right) x1 = plot.right;
        dc.FillSolidRect(x0, plot.top, x1 - x0, plot.Height(), kFailBand);
    }

    for (int k = 1; k < 4; k++) dc.FillSolidRect(plot.left, plot.bottom - h * k / 4, plot.Width(), 1, kGrid);

    if (n >= 2) {
        // 밀린 수: 채운 영역 + 선
        std::vector<POINT> pts;
        pts.reserve((size_t)n + 2);
        for (int j = 0; j < n; j++) {
            double v = (double)m_hist[j].backlog / scaleBack;
            if (v > 1.0) v = 1.0;
            if (v < 0.0) v = 0.0;
            POINT p = { SAMPLE_X(j), plot.bottom - 1 - (int)(v * h) };
            pts.push_back(p);
        }
        POINT pr = { pts.back().x, plot.bottom - 1 };
        POINT pl = { pts.front().x, plot.bottom - 1 };
        pts.push_back(pr);
        pts.push_back(pl);
        CPen nullPen(PS_NULL, 0, RGB(0, 0, 0));
        CBrush fill(kBlueFill);
        CPen* op = dc.SelectObject(&nullPen);
        CBrush* ob = dc.SelectObject(&fill);
        dc.Polygon(&pts[0], (int)pts.size());
        dc.SelectObject(ob);
        CPen bluePen(PS_SOLID, 2, kBlue);
        dc.SelectObject(&bluePen);
        dc.Polyline(&pts[0], n);

        // 대기 시간
        for (int j = 0; j < n; j++) {
            double v = (double)m_hist[j].latencyMs / scaleLat;
            if (v > 1.0) v = 1.0;
            pts[(size_t)j].y = plot.bottom - 1 - (int)(v * h);
        }
        CPen orangePen(PS_SOLID, 2, kOrange);
        dc.SelectObject(&orangePen);
        dc.Polyline(&pts[0], n);
        dc.SelectObject(op);
    }
    #undef SAMPLE_X

    // 큐 한도선
    if (scaleBack >= queueLimit) {
        int y = plot.bottom - 1 - (int)(queueLimit / scaleBack * h);
        CPen limitPen(PS_DOT, 1, kRed);
        CPen* op = dc.SelectObject(&limitPen);
        dc.MoveTo(plot.left, y);
        dc.LineTo(plot.right, y);
        dc.SelectObject(op);
        dc.SetTextColor(kRed);
        dc.TextOut(plot.left + Dpi(4), y - lh, L"큐 한도 " + Comma((LONG64)queueLimit));
    }

    CBrush frame(kFrame);
    dc.FrameRect(&plot, &frame);

    // 눈금
    CRect lab;
    dc.SetTextColor(kBlue);
    lab.SetRect(r.left, plot.top - lh / 2, plot.left - Dpi(4), plot.top + lh);
    dc.DrawText(Comma((LONG64)scaleBack), &lab, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    lab.SetRect(r.left, plot.bottom - lh, plot.left - Dpi(4), plot.bottom);
    dc.DrawText(CString(L"0"), &lab, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    dc.SetTextColor(kOrange);
    lab.SetRect(plot.right + Dpi(4), plot.top - lh / 2, r.right, plot.top + lh);
    dc.DrawText(Comma((LONG64)scaleLat), &lab, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
    lab.SetRect(plot.right + Dpi(4), plot.bottom - lh, r.right, plot.bottom);
    dc.DrawText(CString(L"0"), &lab, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);

    // 아래: 시간축과 나머지 시나리오 횟수
    dc.SetTextColor(kLabel);
    lab.SetRect(plot.left, plot.bottom + Dpi(2), plot.right, r.bottom);
    dc.DrawText(CString(L"60초 전"), &lab, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
    dc.DrawText(CString(L"지금"), &lab, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    CString foot;
    foot.Format(L"느린 핸들러 %s회 · Sent %s회 · OnIdle %s회", (LPCWSTR)Comma(m_d.slowDone),
                (LPCWSTR)Comma(m_d.sentDone), (LPCWSTR)Comma(m_d.idleDone));
    dc.DrawText(foot, &lab, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);

    dc.SelectObject(oldFont);
}
