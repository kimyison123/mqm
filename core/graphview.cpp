#include "graphview.h"
#include "waitinfo.h"
#include "format.h"
#include "msgnames.h"
#include <math.h>
#include <algorithm>
#include <map>

namespace mqm {

namespace {

const COLORREF kBack = RGB(255, 255, 255);
const COLORREF kFrame = RGB(200, 200, 200);
const COLORREF kGrid = RGB(231, 231, 231);
const COLORREF kInk = RGB(25, 25, 25);
const COLORREF kInk2 = RGB(102, 102, 102);
const COLORREF kTrack = RGB(236, 236, 236);
// 색은 "스레드 시간을 무엇이 차지했나"에만 쓴다. 원인 띠의 색도 같은 뜻이다.
const COLORREF kBlue = RGB(0x25, 0x7d, 0xe0);     // 짧은 메시지 처리 = 폭주
const COLORREF kMagenta = RGB(0xe8, 0x5d, 0x96);  // 느린 처리
const COLORREF kOrange = RGB(0xf4, 0x72, 0x30);   // 펌프 안 (Sent)
const COLORREF kAqua = RGB(0x00, 0xb8, 0x94);     // 펌프 밖
const COLORREF kYellow = RGB(0xf2, 0xa6, 0x00);
const COLORREF kGray = RGB(154, 154, 154);
const COLORREF kCrit = RGB(0xdc, 0x3c, 0x3d);
// 한 가지 값만 그리는 줄은 무채색으로 그린다.
const COLORREF kLine = RGB(61, 75, 92);
const COLORREF kLineFill = RGB(222, 227, 233);
const COLORREF kLineFillEst = RGB(238, 241, 244);
const COLORREF kLine2 = RGB(150, 160, 170);
const COLORREF kPileUp = RGB(253, 228, 212);
const COLORREF kTipBack = RGB(255, 255, 240);

const int kQueueLimit = 10000;
const COLORREF kSlotColor[5] = {kBlue, kOrange, kAqua, kYellow, kMagenta};
const COLORREF kOtherColor = RGB(190, 190, 190);

COLORREF Tint(COLORREF c, double keep)
{
    int r = (int)(GetRValue(c) * keep + 255 * (1 - keep) + 0.5);
    int g = (int)(GetGValue(c) * keep + 255 * (1 - keep) + 0.5);
    int b = (int)(GetBValue(c) * keep + 255 * (1 - keep) + 0.5);
    return RGB(r, g, b);
}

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

void FillR(HDC dc, int l, int t, int r, int b, COLORREF c)
{
    if (r <= l || b <= t) return;
    RECT rc = {l, t, r, b};
    COLORREF old = SetBkColor(dc, c);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &rc, NULL, 0, NULL);
    SetBkColor(dc, old);
}

void FrameR(HDC dc, const RECT& r, COLORREF c)
{
    FillR(dc, r.left, r.top, r.right, r.top + 1, c);
    FillR(dc, r.left, r.bottom - 1, r.right, r.bottom, c);
    FillR(dc, r.left, r.top, r.left + 1, r.bottom, c);
    FillR(dc, r.right - 1, r.top, r.right, r.bottom, c);
}

void DashH(HDC dc, int l, int r, int y, COLORREF c)
{
    for (int x = l; x < r; x += 7) FillR(dc, x, y, x + 4 < r ? x + 4 : r, y + 1, c);
}

int TextW(HDC dc, const std::wstring& s)
{
    SIZE sz = {0, 0};
    GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &sz);
    return sz.cx;
}

void TextAt(HDC dc, int x, int y, const std::wstring& s, COLORREF c)
{
    SetTextColor(dc, c);
    TextOutW(dc, x, y, s.c_str(), (int)s.size());
}

void TextRight(HDC dc, int xRight, int y, const std::wstring& s, COLORREF c)
{
    TextAt(dc, xRight - TextW(dc, s), y, s, c);
}

// 색 네모 + 이름. 다음에 그릴 x를 돌려준다.
int Legend(HDC dc, int x, int y, int lineH, COLORREF c, const std::wstring& name, int gap)
{
    int sz = lineH * 5 / 10;
    int top = y + (lineH - sz) / 2;
    FillR(dc, x, top, x + sz, top + sz, c);
    x += sz + gap / 3;
    TextAt(dc, x, y, name, kInk2);
    return x + TextW(dc, name) + gap;
}

void Polyline2(HDC dc, const std::vector<POINT>& pts, COLORREF c, int width, int style)
{
    if (pts.size() < 2) return;
    HPEN pen = CreatePen(style, style == PS_SOLID ? width : 1, c);
    HGDIOBJ old = SelectObject(dc, pen);
    Polyline(dc, &pts[0], (int)pts.size());
    SelectObject(dc, old);
    DeleteObject(pen);
}

std::wstring CountText(double v)
{
    return FmtCount((uint64_t)(v < 0 ? 0 : v + 0.5));
}

std::wstring WaitText(double ms)
{
    if (ms >= 1000.0) return Fmt((ms >= 10000.0 || fmod(ms, 1000.0) == 0.0) ? L"%.0f초" : L"%.1f초", ms / 1000.0);
    return Fmt(L"%.0fms", ms);
}

bool PtIn(const RECT& r, int x, int y)
{
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

}  // namespace

COLORREF CauseColor(int cause)
{
    switch (cause) {
    case CAUSE_FLOOD:   return kBlue;
    case CAUSE_SLOW:    return kMagenta;
    case CAUSE_SENT:    return kOrange;
    case CAUSE_OUTSIDE: return kAqua;
    }
    return kGray;
}

GraphView::GraphView()
    : m_mode(GV_CAUSE), m_rangeSec(60), m_an(NULL), m_first(0), m_thrWait(200), m_thrDur(50.0), m_zoomEnd(0),
      m_zoomSec(5.0), m_winFirst(0), m_others(false), m_dpi(96), m_lineH(16), m_charW(7), m_left(0), m_right(0),
      m_hoverX(-1), m_hoverY(-1)
{
    m_rows[GV_CAUSE] = GR_QUEUE | GR_WAIT | GR_OCC;
    m_rows[GV_FLOW] = GR_ALL;
    m_rows[GV_TIMELINE] = 0;
    m_rows[GV_BYMSG] = 0;
    for (int i = 0; i < 5; i++) m_slotKey[i] = 0;
    SetRectEmpty(&m_stripRc);
    SetRectEmpty(&m_plotsRc);
    SetRectEmpty(&m_overRc);
    SetRectEmpty(&m_lanesRc);
}

void GraphView::SetMode(int mode)
{
    if (mode < 0 || mode >= GV_COUNT) mode = GV_CAUSE;
    m_mode = mode;
}

void GraphView::SetRows(int mode, int mask)
{
    if (mode == GV_CAUSE || mode == GV_FLOW) m_rows[mode] = mask & GR_ALL;
}

int GraphView::Rows(int mode) const
{
    return (mode == GV_CAUSE || mode == GV_FLOW) ? m_rows[mode] : 0;
}

void GraphView::SetRangeSec(int sec)
{
    m_rangeSec = sec < 0 ? 0 : sec;
}

void GraphView::Reset()
{
    m_series.clear();
    m_est.clear();
    m_inc.clear();
    m_incText.clear();
    m_spans.clear();
    m_sampleQpc.clear();
    m_blocks.clear();
    m_wins.clear();
    m_zoomEnd = 0;
    for (int i = 0; i < 5; i++) m_slotKey[i] = 0;
    m_others = false;
}

uint64_t GraphView::BucketQpc(uint64_t absBucket) const
{
    return m_an ? m_an->BucketQpc(absBucket) : 0;
}

uint64_t GraphView::ZoomSpan() const
{
    if (!m_an) return 1;
    return (uint64_t)(m_zoomSec * (double)m_an->Freq());
}

uint64_t GraphView::ZoomEnd() const
{
    uint64_t latest = BucketQpc(m_first + m_series.size());
    if (m_zoomEnd == 0 || m_zoomEnd > latest) return latest;
    uint64_t earliest = BucketQpc(m_first) + ZoomSpan();
    return m_zoomEnd < earliest && earliest < latest ? earliest : m_zoomEnd;
}

void GraphView::Update(Analyzer& an, const LiveHint* live)
{
    m_an = &an;
    size_t want = m_rangeSec > 0 ? (size_t)m_rangeSec * (1000 / kBucketMs) : 36000;
    an.GetSeries(want, m_series, m_first);
    an.GetThresholds(m_thrWait, m_thrDur);
    const size_t n = m_series.size();

    // 가장 최근에 꺼낸 메시지를 보낸 시각 뒤로는 측정한 큐 깊이가 없다 (꺼내야 알 수 있으므로).
    // 그 구간은 "지금 큐에 있는 수 + 그 뒤에 꺼낸 수 - 그 뒤에 들어온 수"로 추정한다.
    m_est.assign(n, -1);
    uint64_t frontier = 0;
    bool counting = false;
    bool found = an.GetFrontier(frontier, counting);
    int64_t liveTotal = 0;
    bool exact = false;
    if (counting && n > 0 && an.GetLiveQueue(liveTotal, exact)) {
        double fpos = -1.0;
        if (found && frontier > an.BaseQpc())
            fpos = (double)(frontier - an.BaseQpc()) * (1000.0 / kBucketMs) / (double)an.Freq();
        int64_t dq = 0, po = 0;
        for (size_t i = n; i-- > 0;) {
            if ((double)(m_first + i + 1) <= fpos) break;
            int64_t v = liveTotal + dq - po;
            m_est[i] = v < 0 ? 0 : (v > 0x7FFFFFFF ? 0x7FFFFFFF : (int32_t)v);
            dq += m_series[i].dqPosted;
            po += m_series[i].posted;
        }
    }

    FindIncidents(m_series, m_first, m_thrWait, m_thrDur, live, m_inc);
    m_incText.assign(m_inc.size(), std::wstring());

    if (m_mode == GV_TIMELINE && n > 0) {
        uint64_t z1 = ZoomEnd();
        uint64_t span = ZoomSpan();
        uint64_t z0 = z1 > span ? z1 - span : 0;
        an.GetSpans(z0, z1, m_spans);
        std::vector<StackSample> samples;
        an.GetSamplesIn(z0, z1, samples);
        m_sampleQpc.resize(samples.size());
        for (size_t i = 0; i < samples.size(); i++) m_sampleQpc[i] = samples[i].qpc;
    } else {
        m_spans.clear();
        m_sampleQpc.clear();
    }
    if (m_mode == GV_BYMSG && n > 0) {
        an.GetWindows(m_rangeSec > 0 ? (size_t)m_rangeSec + 1 : 3600, m_wins, m_winFirst);
        PickEntities();
    } else {
        m_wins.clear();
    }
}

size_t GraphView::TotalBuckets() const
{
    // 범위를 정했으면 데이터가 모자라도 같은 시간 축을 쓴다 (왼쪽을 비운다).
    size_t total = m_rangeSec > 0 ? (size_t)m_rangeSec * (1000 / kBucketMs) : m_series.size();
    if (total < m_series.size()) total = m_series.size();
    return total;
}

int GraphView::XofBucket(double absBucket) const
{
    size_t total = TotalBuckets();
    int width = m_right - m_left;
    if (total == 0 || width <= 0) return m_left;
    double pos = absBucket - (double)m_first + (double)(total - m_series.size());
    double x = (double)m_left + pos * (double)width / (double)total;
    if (x < (double)m_left) return m_left;
    if (x > (double)m_right) return m_right;
    return (int)(x + 0.5);
}

int64_t GraphView::BucketAtX(int x) const
{
    size_t total = TotalBuckets();
    int width = m_right - m_left;
    int px = x - m_left;
    if (total == 0 || width <= 0 || px < 0 || px >= width) return -1;
    int64_t idx = (int64_t)px * (int64_t)total / width - ((int64_t)total - (int64_t)m_series.size());
    if (idx < 0 || idx >= (int64_t)m_series.size()) return -1;
    return idx;
}

GraphView::Agg GraphView::AggregateAt(int px) const
{
    Agg a;
    a.any = false;
    a.maxWaitMs = a.maxDurUs = a.postFail = 0;
    a.shortPct = a.slowPct = a.sentPct = a.gapPct = 0;
    a.rateIn = a.rateOut = -1.0;
    a.cpuPct = -1.0;
    a.depth = a.est = -1;
    size_t total = TotalBuckets();
    int width = m_right - m_left;
    if (total == 0 || width <= 0) return a;
    const int64_t size = (int64_t)m_series.size();
    int64_t offset = (int64_t)total - size;
    int64_t p0 = (int64_t)px * (int64_t)total / width - offset;
    int64_t p1 = (int64_t)(px + 1) * (int64_t)total / width - offset;
    if (p1 <= p0) p1 = p0 + 1;
    uint64_t busy = 0, slow = 0, sent = 0, gap = 0, cpu = 0, cpuSpan = 0;
    int n = 0;
    for (int64_t i = p0; i < p1; i++) {
        if (i < 0 || i >= size) continue;
        const Bucket& b = m_series[(size_t)i];
        if (b.maxDurUs > a.maxDurUs) a.maxDurUs = b.maxDurUs;
        a.postFail += b.postFail;
        if (b.depth > a.depth) a.depth = b.depth;
        if (m_est[(size_t)i] >= 0) a.est = m_est[(size_t)i];
        busy += b.busyUs;
        slow += b.slowUs;
        sent += b.sentUs;
        gap += b.gapUs;
        cpu += b.cpuUs;
        cpuSpan += b.cpuSpanUs;
        n++;
    }
    if (cpuSpan > 0) {
        a.cpuPct = (double)cpu * 100.0 / (double)cpuSpan;
        if (a.cpuPct > 100.0) a.cpuPct = 100.0;
    }
    if (n > 0) {
        a.any = true;
        double span = (double)n * kBucketMs * 1000.0;  // us
        a.slowPct = (double)slow * 100.0 / span;
        a.shortPct = busy > slow ? (double)(busy - slow) * 100.0 / span : 0.0;
        a.sentPct = (double)sent * 100.0 / span;
        a.gapPct = (double)gap * 100.0 / span;
    }
    // 들어온 수와 꺼낸 수는 1초 이상을 묶어 초당 값으로 만든다 (100ms 칸 하나로는 들쭉날쭉하다).
    // 대기 시간도 같은 1초 동안의 최댓값으로 본다 (메시지가 띄엄띄엄 오면 빗살처럼 보여 읽기 어렵다).
    int64_t r0 = p1 - ((p1 - p0) > 10 ? (p1 - p0) : 10);
    uint64_t in = 0, out = 0;
    int nr = 0;
    for (int64_t i = r0; i < p1; i++) {
        if (i < 0 || i >= size) continue;
        if (m_series[(size_t)i].maxWaitMs > a.maxWaitMs) a.maxWaitMs = m_series[(size_t)i].maxWaitMs;
        in += m_series[(size_t)i].posted;
        out += m_series[(size_t)i].dqPosted;
        nr++;
    }
    if (nr > 0 && p1 > 0 && p0 < size) {
        double sec = (double)nr * kBucketMs / 1000.0;
        a.rateIn = (double)in / sec;
        a.rateOut = (double)out / sec;
    }
    return a;
}

std::wstring GraphView::EntityName(uint64_t key) const
{
    uint16_t type = (uint16_t)(key >> 32);
    uint32_t msg = (uint32_t)key;
    if (type == MQM_REC_GAP) return msg == MQM_GAP_INPUMP ? L"(펌프 안 지연)" : L"(펌프 밖 작업)";
    if (type == MQM_REC_SENT) return MsgName(msg) + L" (Sent)";
    if (msg == MQM_POSTCNT_OTHER) return L"(그 밖의 메시지)";
    return MsgName(msg);
}

std::wstring GraphView::IncidentText(int idx)
{
    if (idx < 0 || (size_t)idx >= m_inc.size() || !m_an) return std::wstring();
    if (m_incText[(size_t)idx].empty()) m_incText[(size_t)idx] = DescribeIncident(*m_an, m_inc[(size_t)idx]);
    return m_incText[(size_t)idx];
}

// ---------------------------------------------------------------------------------------------
// 그리기
// ---------------------------------------------------------------------------------------------
void GraphView::Draw(HDC dc, const RECT& rc, HFONT font, int dpi)
{
    m_dpi = dpi > 0 ? dpi : 96;
    FillR(dc, rc.left, rc.top, rc.right, rc.bottom, kBack);
    HGDIOBJ oldFont = font ? SelectObject(dc, font) : NULL;
    int oldMode = SetBkMode(dc, TRANSPARENT);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    m_lineH = tm.tmHeight + S(2);
    m_charW = tm.tmAveCharWidth;
    m_blocks.clear();

    int gutter = m_charW * 9;
    if (m_mode == GV_TIMELINE) {
        int need = TextW(dc, L"펌프 안 (Sent)") + S(10);
        if (need > gutter) gutter = need;
    }
    m_left = rc.left + gutter;
    m_right = rc.right - m_charW * 3;
    SetRectEmpty(&m_stripRc);
    SetRectEmpty(&m_plotsRc);
    SetRectEmpty(&m_overRc);
    SetRectEmpty(&m_lanesRc);

    if (m_right - m_left >= 40 && rc.bottom - rc.top >= m_lineH * 5) {
        if (!m_an || m_series.empty()) {
            DrawEmpty(dc, rc);
        } else {
            int width = m_right - m_left;
            m_px.resize((size_t)width);
            for (int x = 0; x < width; x++) m_px[(size_t)x] = AggregateAt(x);
            Tip tip;
            if (m_mode == GV_TIMELINE) {
                DrawTimeline(dc, rc);
                HoverTimeline(tip);
            } else if (m_mode == GV_BYMSG) {
                DrawByMsg(dc, rc);
                HoverByMsg(tip);
            } else {
                DrawRows(dc, rc);
                HoverRows(tip);
            }
            if (!tip.lines.empty()) {
                if (m_mode != GV_TIMELINE && m_hoverX >= m_left && m_hoverX < m_right && !IsRectEmpty(&m_plotsRc))
                    FillR(dc, m_hoverX, m_plotsRc.top, m_hoverX + 1, m_plotsRc.bottom, kInk2);
                DrawTip(dc, rc, tip);
            }
        }
    }
    SetBkMode(dc, oldMode);
    if (oldFont) SelectObject(dc, oldFont);
}

void GraphView::DrawEmpty(HDC dc, const RECT& rc)
{
    RECT box = {m_left, rc.top + m_lineH, m_right, rc.bottom - m_lineH};
    FrameR(dc, box, kFrame);
    std::wstring s = L"연결하거나 기록 파일을 열면 그래프가 표시됩니다.";
    SetTextColor(dc, RGB(150, 150, 150));
    DrawTextW(dc, s.c_str(), (int)s.size(), &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

// 원인 띠: 밀린 구간을 원인 색으로 칠한다.
void GraphView::DrawStrip(HDC dc, int top, int height, bool labels)
{
    FillR(dc, m_left, top, m_right, top + height, kTrack);
    int lastRight = m_left - 1000;
    for (size_t i = 0; i < m_inc.size(); i++) {
        const Incident& in = m_inc[i];
        int x0 = XofBucket((double)in.b0), x1 = XofBucket((double)in.b1);
        if (x1 - x0 < 3) x1 = x0 + 3;
        if (x1 > m_right) { x1 = m_right; if (x0 > x1 - 3) x0 = x1 - 3; }
        FillR(dc, x0, top, x1, top + height, CauseColor(in.cause));
        if (!labels) continue;
        std::wstring name = CauseName(in.cause);
        int w = TextW(dc, name);
        int tx = (x0 + x1 - w) / 2;
        if (tx + w > m_right) tx = m_right - w;
        if (tx < m_left) tx = m_left;
        if (tx < lastRight + m_charW) continue;  // 앞 이름과 겹친다
        TextAt(dc, tx, top + height + S(1), name, kInk);
        lastRight = tx + w;
    }
    if (labels) {
        TextRight(dc, m_left - S(5), top + (height - m_lineH) / 2, L"원인", kInk2);
        if (m_inc.empty()) TextAt(dc, m_left, top + height + S(1), L"밀린 구간 없음", kInk2);
        SetRect(&m_stripRc, m_left, top - S(2), m_right, top + height + m_lineH);
    }
}

void GraphView::DrawBands(HDC dc, const RECT& p)
{
    if (m_mode != GV_CAUSE) return;
    for (size_t i = 0; i < m_inc.size(); i++) {
        const Incident& in = m_inc[i];
        int x0 = XofBucket((double)in.b0), x1 = XofBucket((double)in.b1);
        if (x1 - x0 < 3) x1 = x0 + 3;
        if (x1 > m_right) x1 = m_right;
        FillR(dc, x0, p.top, x1, p.bottom, Tint(CauseColor(in.cause), 0.10));
    }
}

namespace {
// 눈금 숫자: 왼쪽 여백에 오른쪽 맞춤. 줄의 위아래를 벗어나지 않게 한다.
void YLabel(HDC dc, const RECT& p, int y, int lineH, int pad, const std::wstring& s)
{
    int ty = y - lineH / 2;
    if (ty < p.top - pad) ty = p.top - pad;
    if (ty > p.bottom - lineH + pad) ty = p.bottom - lineH + pad;
    TextRight(dc, p.left - pad - 2, ty, s, kInk2);
}
}  // namespace

void GraphView::DrawRowQueue(HDC dc, const RECT& p)
{
    const int width = p.right - p.left, h = p.bottom - p.top;
    std::vector<double> val((size_t)width, -1.0);
    std::vector<unsigned char> isEst((size_t)width, 0);
    double maxv = 0;
    bool anyFail = false, anyFull = false;
    int nEst = 0;
    for (int x = 0; x < width; x++) {
        const Agg& a = m_px[(size_t)x];
        if (a.est >= 0) {
            val[(size_t)x] = a.est > a.depth ? a.est : a.depth;
            isEst[(size_t)x] = 1;
        } else if (a.depth >= 0) {
            val[(size_t)x] = a.depth;
        }
        if (val[(size_t)x] > maxv) maxv = val[(size_t)x];
        if (a.postFail > 0) anyFail = true;
        if (a.depth >= kQueueLimit) anyFull = true;
    }
    // 표본 사이를 잇는다.
    int last = -1;
    for (int x = 0; x < width; x++) {
        if (val[(size_t)x] < 0) continue;
        if (last >= 0 && x - last > 1) {
            for (int k = last + 1; k < x; k++) {
                val[(size_t)k] = val[(size_t)last] + (val[(size_t)x] - val[(size_t)last]) * (k - last) / (double)(x - last);
                isEst[(size_t)k] = isEst[(size_t)x];
            }
        }
        last = x;
    }
    const bool limit = maxv >= 4000.0;
    double ymax = limit ? 12000.0 : NiceCeil(maxv < 10.0 ? 10.0 : maxv);
    if (limit && maxv > 12000.0) ymax = NiceCeil(maxv);

    // 제목
    int tx = p.left;
    TextAt(dc, tx, p.top - m_lineH, L"큐에 쌓인 수 (건)", kInk);
    tx += TextW(dc, L"큐에 쌓인 수 (건)") + m_charW * 3;

    DrawBands(dc, p);
    double t1 = limit ? 5000.0 : ymax / 2, t2 = limit ? 10000.0 : ymax;
    int y1 = p.bottom - (int)(t1 * h / ymax), y2 = p.bottom - (int)(t2 * h / ymax);
    FillR(dc, p.left, y1, p.right, y1 + 1, kGrid);

    std::vector<POINT> meas, est;
    for (int x = 0; x < width; x++) {
        double v = val[(size_t)x];
        if (v < 0) continue;
        int y = p.bottom - 1 - (int)(v * (h - 2) / ymax);
        if (y < p.top) y = p.top;
        FillR(dc, p.left + x, y, p.left + x + 1, p.bottom, isEst[(size_t)x] ? kLineFillEst : kLineFill);
        POINT pt = {p.left + x, y};
        if (isEst[(size_t)x]) {
            if (est.empty() && !meas.empty()) est.push_back(meas.back());
            est.push_back(pt);
            nEst++;
        } else {
            meas.push_back(pt);
        }
    }
    if (meas.size() == 1) FillR(dc, meas[0].x, meas[0].y, meas[0].x + 2, meas[0].y + 2, kLine);
    Polyline2(dc, meas, kLine, S(2), PS_SOLID);
    Polyline2(dc, est, kLine, 1, PS_DASH);

    if (limit) {
        DashH(dc, p.left, p.right, y2, kInk2);
        TextRight(dc, p.right - S(4), y2 + 1, L"큐 한도 10,000", kInk2);
    }
    // 한도에 닿았거나 post가 실패한 곳
    for (int x = 0; x < width; x++) {
        const Agg& a = m_px[(size_t)x];
        if (a.postFail > 0 || a.depth >= kQueueLimit) FillR(dc, p.left + x, p.top + 1, p.left + x + 1, p.top + 1 + S(3), kCrit);
    }
    if (nEst >= S(12)) {
        DashH(dc, tx, tx + m_charW * 3, p.top - m_lineH / 2, kLine);
        tx += m_charW * 3 + S(4);
        TextAt(dc, tx, p.top - m_lineH, L"추정 (아직 꺼내지 않은 것)", kInk2);
        tx += TextW(dc, L"추정 (아직 꺼내지 않은 것)") + m_charW * 3;
    }
    if (anyFail || anyFull) Legend(dc, tx, p.top - m_lineH, m_lineH, kCrit, anyFail ? L"post 실패 (한도 초과)" : L"한도 도달", m_charW * 3);

    FrameR(dc, p, kFrame);
    YLabel(dc, p, p.bottom, m_lineH, S(3), L"0");
    if (limit) {
        if (h >= m_lineH * 3) YLabel(dc, p, y1, m_lineH, S(3), L"5,000");
        YLabel(dc, p, y2, m_lineH, S(3), L"10,000");
    } else {
        if (h >= m_lineH * 3) YLabel(dc, p, y1, m_lineH, S(3), CountText(t1));
        YLabel(dc, p, p.top, m_lineH, S(3), CountText(ymax));
    }
}

void GraphView::DrawRowRate(HDC dc, const RECT& p)
{
    const int width = p.right - p.left, h = p.bottom - p.top;
    double maxv = 0;
    for (int x = 0; x < width; x++) {
        const Agg& a = m_px[(size_t)x];
        if (a.rateIn > maxv) maxv = a.rateIn;
        if (a.rateOut > maxv) maxv = a.rateOut;
    }
    double ymax = NiceCeil(maxv < 10.0 ? 10.0 : maxv);

    int tx = p.left;
    TextAt(dc, tx, p.top - m_lineH, L"초당 들어온 수 · 꺼낸 수", kInk);
    tx += TextW(dc, L"초당 들어온 수 · 꺼낸 수") + m_charW * 3;
    tx = Legend(dc, tx, p.top - m_lineH, m_lineH, kLine, L"들어온 수 (post 성공)", m_charW * 3);
    tx = Legend(dc, tx, p.top - m_lineH, m_lineH, kLine2, L"꺼낸 수", m_charW * 3);
    Legend(dc, tx, p.top - m_lineH, m_lineH, kPileUp, L"들어온 수가 더 많음 = 쌓이는 중", m_charW * 3);

    DrawBands(dc, p);
    int ymid = p.bottom - h / 2;
    FillR(dc, p.left, ymid, p.right, ymid + 1, kGrid);
    std::vector<POINT> in, out;
    for (int x = 0; x < width; x++) {
        const Agg& a = m_px[(size_t)x];
        if (a.rateIn < 0) continue;
        int yi = p.bottom - 1 - (int)(a.rateIn * (h - 2) / ymax);
        int yo = p.bottom - 1 - (int)(a.rateOut * (h - 2) / ymax);
        if (yi < yo - 1) FillR(dc, p.left + x, yi, p.left + x + 1, yo, kPileUp);
        POINT pi = {p.left + x, yi}, po = {p.left + x, yo};
        in.push_back(pi);
        out.push_back(po);
    }
    Polyline2(dc, out, kLine2, S(2), PS_SOLID);
    Polyline2(dc, in, kLine, S(2), PS_SOLID);
    FrameR(dc, p, kFrame);
    YLabel(dc, p, p.bottom, m_lineH, S(3), L"0");
    if (h >= m_lineH * 3) YLabel(dc, p, ymid, m_lineH, S(3), CountText(ymax / 2));
    YLabel(dc, p, p.top, m_lineH, S(3), CountText(ymax));
}

void GraphView::DrawRowWait(HDC dc, const RECT& p)
{
    const int width = p.right - p.left, h = p.bottom - p.top;
    uint32_t maxWait = m_thrWait;
    for (int x = 0; x < width; x++)
        if (m_px[(size_t)x].maxWaitMs > maxWait) maxWait = m_px[(size_t)x].maxWaitMs;
    // 로그 눈금: 10ms부터. 10초짜리와 300ms짜리가 한 화면에서 함께 보여야 한다.
    int decades = 2;
    while (decades < 6 && pow(10.0, decades + 1) < (double)maxWait) decades++;
    const double top = pow(10.0, decades + 1);

    TextAt(dc, p.left, p.top - m_lineH, L"큐 대기 시간 (로그 눈금)", kInk);
    DrawBands(dc, p);
    struct Y {
        static int Of(double ms, const RECT& p, int decades)
        {
            double f = ms <= 10.0 ? 0.0 : (log10(ms) - 1.0) / (double)decades;
            if (f > 1.0) f = 1.0;
            return p.bottom - 1 - (int)(f * (p.bottom - p.top - 2));
        }
    };
    for (int d = 1; d < decades; d++) {
        int y = Y::Of(pow(10.0, d + 1), p, decades);
        FillR(dc, p.left, y, p.right, y + 1, kGrid);
    }
    std::vector<POINT> line;
    for (int x = 0; x < width; x++) {
        const Agg& a = m_px[(size_t)x];
        if (!a.any) continue;
        int y = Y::Of((double)a.maxWaitMs, p, decades);
        if (y < p.bottom - 1) FillR(dc, p.left + x, y, p.left + x + 1, p.bottom, kLineFill);
        POINT pt = {p.left + x, y};
        line.push_back(pt);
    }
    Polyline2(dc, line, kLine, S(2), PS_SOLID);
    int yt = Y::Of((double)m_thrWait, p, decades);
    DashH(dc, p.left, p.right, yt, kInk2);
    TextAt(dc, p.left + S(4), yt - m_lineH + 1 < p.top ? yt + 1 : yt - m_lineH + 1, L"임계 " + WaitText((double)m_thrWait), kInk2);
    FrameR(dc, p, kFrame);
    YLabel(dc, p, p.bottom, m_lineH, S(3), L"10ms");
    YLabel(dc, p, p.top, m_lineH, S(3), WaitText(top));
    if (h >= m_lineH * (decades + 1)) {
        for (int d = 1; d < decades; d++) YLabel(dc, p, Y::Of(pow(10.0, d + 1), p, decades), m_lineH, S(3), WaitText(pow(10.0, d + 1)));
    }
}

void GraphView::DrawRowOcc(HDC dc, const RECT& p)
{
    const int width = p.right - p.left, h = p.bottom - p.top;
    int tx = p.left;
    TextAt(dc, tx, p.top - m_lineH, L"UI 스레드 점유 (%)", kInk);
    tx += TextW(dc, L"UI 스레드 점유 (%)") + m_charW * 3;
    tx = Legend(dc, tx, p.top - m_lineH, m_lineH, kBlue, L"짧은 메시지 처리", m_charW * 3);
    tx = Legend(dc, tx, p.top - m_lineH, m_lineH, kMagenta, L"느린 처리", m_charW * 3);
    tx = Legend(dc, tx, p.top - m_lineH, m_lineH, kOrange, L"펌프 안 (Sent)", m_charW * 3);
    tx = Legend(dc, tx, p.top - m_lineH, m_lineH, kAqua, L"펌프 밖", m_charW * 3);
    bool anyCpu = false;
    for (int x = 0; x < width && !anyCpu; x++) anyCpu = m_px[(size_t)x].any && m_px[(size_t)x].cpuPct >= 0;
    if (anyCpu) {
        // 선 모양의 범례: 점유는 높은데 이 선이 낮으면 CPU를 쓰지 않고 기다린 것이다.
        const int ly = p.top - m_lineH + m_lineH / 2;
        FillR(dc, tx, ly - S(1), tx + m_charW * 3, ly + S(1), kInk);
        TextAt(dc, tx + m_charW * 4, p.top - m_lineH, L"CPU 사용", kInk2);
    }

    DrawBands(dc, p);
    FillR(dc, p.left, p.bottom - h / 2, p.right, p.bottom - h / 2 + 1, kGrid);
    for (int x = 0; x < width; x++) {
        const Agg& a = m_px[(size_t)x];
        if (!a.any) continue;
        const double pct[4] = {a.shortPct, a.slowPct, a.sentPct, a.gapPct};
        const COLORREF col[4] = {kBlue, kMagenta, kOrange, kAqua};
        int base = p.bottom - 1;
        double used = 0;
        for (int k = 0; k < 4; k++) {
            double v = pct[k];
            if (used + v > 100.0) v = 100.0 - used;
            if (v <= 0.2) continue;
            int hh = (int)(v * (h - 2) / 100.0 + 0.5);
            if (hh < 1) hh = 1;
            if (base - hh < p.top + 1) hh = base - p.top - 1;
            if (hh > 0) FillR(dc, p.left + x, base - hh, p.left + x + 1, base, col[k]);
            base -= hh;
            used += v;
        }
    }
    // UI 스레드가 실제로 CPU를 쓴 비율. 재지 못한 곳에서는 선을 끊는다.
    std::vector<POINT> line;
    for (int x = 0; x <= width; x++) {
        const bool ok = x < width && m_px[(size_t)x].any && m_px[(size_t)x].cpuPct >= 0;
        if (ok) {
            POINT pt = {p.left + x, p.bottom - 1 - (int)(m_px[(size_t)x].cpuPct * (h - 2) / 100.0 + 0.5)};
            line.push_back(pt);
        } else {
            Polyline2(dc, line, kInk, S(2), PS_SOLID);
            line.clear();
        }
    }
    FrameR(dc, p, kFrame);
    YLabel(dc, p, p.bottom, m_lineH, S(3), L"0");
    YLabel(dc, p, p.top, m_lineH, S(3), L"100");
}

void GraphView::DrawTimeAxis(HDC dc, int y)
{
    if (!m_an || m_series.empty()) return;
    const int width = m_right - m_left;
    size_t total = TotalBuckets();
    int64_t offset = (int64_t)total - (int64_t)m_series.size();
    for (int k = 0; k <= 4; k++) {
        int x = (width - 1) * k / 4;
        int64_t idx = (int64_t)x * (int64_t)total / width - offset;
        if (idx < 0) continue;
        std::wstring w = m_an->WallTime(BucketQpc(m_first + (uint64_t)idx));
        if (w.size() > 8 && w[2] == L':') w = w.substr(0, 8);  // HH:MM:SS
        int tw = TextW(dc, w);
        TextAt(dc, m_left + x - (k == 0 ? 0 : (k == 4 ? tw : tw / 2)), y, w, kInk2);
    }
}

void GraphView::DrawRows(HDC dc, const RECT& rc)
{
    int mask = m_rows[m_mode] & GR_ALL;
    if (!mask) mask = GR_QUEUE;
    int nRows = 0;
    for (int b = 1; b <= GR_OCC; b <<= 1)
        if (mask & b) nRows++;

    int y = rc.top + S(4);
    if (m_mode == GV_CAUSE) {
        DrawStrip(dc, y, S(10), true);
        y += S(10) + m_lineH + S(4);
    }
    const int axisH = m_lineH + S(2);
    const int gap = S(4);
    int rowH = (rc.bottom - y - axisH - nRows * (m_lineH + gap)) / nRows;
    if (rowH < S(14)) rowH = S(14);
    m_plotsRc.left = m_left;
    m_plotsRc.right = m_right;
    m_plotsRc.top = y + m_lineH;
    for (int b = 1; b <= GR_OCC; b <<= 1) {
        if (!(mask & b)) continue;
        RECT p = {m_left, y + m_lineH, m_right, y + m_lineH + rowH};
        if (p.bottom > rc.bottom - axisH) break;
        if (b == GR_QUEUE) DrawRowQueue(dc, p);
        else if (b == GR_RATE) DrawRowRate(dc, p);
        else if (b == GR_WAIT) DrawRowWait(dc, p);
        else DrawRowOcc(dc, p);
        m_plotsRc.bottom = p.bottom;
        y = p.bottom + gap;
    }
    DrawTimeAxis(dc, m_plotsRc.bottom + S(2));
}

// ---------------------------------------------------------------------------------------------
// 스레드 시간표
// ---------------------------------------------------------------------------------------------
int GraphView::XofZoom(uint64_t qpc) const
{
    uint64_t z1 = ZoomEnd(), span = ZoomSpan();
    uint64_t z0 = z1 > span ? z1 - span : 0;
    double f = ((double)qpc - (double)z0) / (double)span;
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    return m_left + (int)(f * (m_right - m_left) + 0.5);
}

void GraphView::DrawTimeline(HDC dc, const RECT& rc)
{
    const int width = m_right - m_left;
    const uint64_t z1 = ZoomEnd(), span = ZoomSpan();
    const uint64_t z0 = z1 > span ? z1 - span : 0;
    const double freq = (double)m_an->Freq();
    const uint64_t thrTicks = (uint64_t)(m_thrDur * freq / 1000.0);

    // 전체 구간: 원인 띠 + 점유. 눌러서 확대할 곳을 고른다.
    int y = rc.top + S(3);
    TextAt(dc, m_left, y, L"전체 구간", kInk);
    std::wstring zoomText = m_zoomSec < 1.0 ? std::wstring(L"0.5") : Fmt(L"%.0f", m_zoomSec);
    std::wstring hint = Fmt(L"아래 띠를 누르면 그곳을 확대 · 휠로 확대 폭 조절 (지금 %ls초)%ls", zoomText.c_str(),
                            m_zoomEnd ? L" · 오른쪽 끝을 누르면 다시 실시간" : L"");
    // 좁으면 짧은 안내로 바꾸고, 그것도 안 들어가면 그리지 않는다.
    const int hintRoom = width - TextW(dc, L"전체 구간") - S(16);
    if (TextW(dc, hint) > hintRoom) hint = Fmt(L"휠로 확대 폭 조절 (지금 %ls초)", zoomText.c_str());
    if (TextW(dc, hint) <= hintRoom) TextRight(dc, m_right, y, hint, kInk2);
    y += m_lineH;
    const int overTop = y;
    DrawStrip(dc, y, S(5), false);
    y += S(5) + 1;
    RECT ov = {m_left, y, m_right, y + S(24)};
    for (int x = 0; x < width; x++) {
        const Agg& a = m_px[(size_t)x];
        if (!a.any) continue;
        const double pct[4] = {a.shortPct, a.slowPct, a.sentPct, a.gapPct};
        const COLORREF col[4] = {kBlue, kMagenta, kOrange, kAqua};
        int base = ov.bottom - 1;
        double used = 0;
        for (int k = 0; k < 4; k++) {
            double v = pct[k];
            if (used + v > 100.0) v = 100.0 - used;
            if (v <= 0.5) continue;
            int hh = (int)(v * (ov.bottom - ov.top - 2) / 100.0 + 0.5);
            if (hh < 1) hh = 1;
            FillR(dc, ov.left + x, base - hh, ov.left + x + 1, base, col[k]);
            base -= hh;
            used += v;
        }
    }
    FrameR(dc, ov, kFrame);
    SetRect(&m_overRc, m_left, overTop, m_right, ov.bottom);
    // 확대한 구간
    const double bucketsPerTick = (1000.0 / kBucketMs) / freq;
    const double base = (double)m_an->BaseQpc();
    int zx0 = XofBucket(((double)z0 - base) * bucketsPerTick), zx1 = XofBucket(((double)z1 - base) * bucketsPerTick);
    if (zx1 - zx0 < S(4)) zx0 = zx1 - S(4);
    if (zx0 < m_left) zx0 = m_left;
    RECT zr = {zx0 - 1, overTop - 2, zx1 + 1, ov.bottom + 2};
    FrameR(dc, zr, kInk);
    InflateRect(&zr, -1, -1);
    FrameR(dc, zr, kInk);
    y = ov.bottom + S(7);

    // 스택 표본
    const int sampH = S(7);
    TextRight(dc, m_left - S(5), y + (sampH - m_lineH) / 2, L"스택 표본", kInk2);
    for (size_t i = 0; i < m_sampleQpc.size(); i++) {
        int x = XofZoom(m_sampleQpc[i]);
        FillR(dc, x, y, x + 1, y + sampH, kInk);
    }
    y += sampH + S(2);

    // 차선 세 개와 (자리가 있으면) 큐에 쌓인 수
    const int axisH = m_lineH + S(2);
    const int remain = rc.bottom - y - axisH;
    int laneH = (remain * 6 / 10) / 3 - S(3);
    if (laneH > S(46)) laneH = S(46);
    if (laneH < S(14)) laneH = S(14);
    const wchar_t* laneName[3] = {L"메시지 처리", L"펌프 안 (Sent)", L"펌프 밖"};
    RECT lane[3];
    for (int k = 0; k < 3; k++) {
        SetRect(&lane[k], m_left, y, m_right, y + laneH);
        y += laneH + S(3);
    }
    SetRect(&m_lanesRc, m_left, lane[0].top, m_right, lane[2].bottom);

    // 짧은 메시지는 블록으로 그릴 수 없으니, 100ms마다 얼마나 바빴는지를 옅은 바탕으로 깐다.
    for (size_t i = 0; i < m_series.size(); i++) {
        uint64_t b0 = BucketQpc(m_first + i), b1 = BucketQpc(m_first + i + 1);
        if (b1 <= z0 || b0 >= z1) continue;
        const Bucket& b = m_series[i];
        double share = b.busyUs > b.slowUs ? (double)(b.busyUs - b.slowUs) / (kBucketMs * 1000.0) : 0.0;
        if (share < 0.03) continue;
        if (share > 1.0) share = 1.0;
        FillR(dc, XofZoom(b0), lane[0].top + 1, XofZoom(b1), lane[0].bottom - 1, Tint(kBlue, 0.08 + 0.30 * share));
    }
    const int inset = S(3);
    for (size_t i = 0; i < m_spans.size(); i++) {
        const WorkSpan& sp = m_spans[i];
        int k;
        COLORREF c;
        if (sp.type == MQM_REC_MSG) {
            if (sp.depth != 0) continue;  // 다른 처리 도중에 중첩된 것은 바깥 블록에 들어 있다
            k = 0;
            c = sp.dur >= thrTicks ? kMagenta : kBlue;
        } else if (sp.type == MQM_REC_SENT || (sp.flags & MQM_F_INPUMP)) {
            k = 1;
            c = kOrange;
        } else {
            k = 2;
            c = kAqua;
        }
        if (sp.qpc + sp.dur <= z0 || sp.qpc >= z1) continue;
        int x0 = XofZoom(sp.qpc), x1 = XofZoom(sp.qpc + sp.dur);
        if (x1 - x0 >= 3) x1--;  // 이웃 블록과 떨어져 보이게
        if (x1 <= x0) x1 = x0 + 1;
        RECT r = {x0, lane[k].top + inset, x1, lane[k].bottom - inset};
        FillR(dc, r.left, r.top, r.right, r.bottom, c);
        Block bl;
        bl.rc = r;
        bl.span = i;
        m_blocks.push_back(bl);
        // 이름표: 블록에 들어가는 가장 긴 것 (이름과 시간 > 번호를 뺀 이름과 시간 > 시간만)
        const std::wstring durText = FmtMs((double)sp.dur * 1000.0 / freq) + L"ms";
        std::wstring name = sp.type == MQM_REC_GAP ? std::wstring() : MsgName(sp.message);
        std::wstring label = name.empty() ? durText : name + L" " + durText;
        const int room = r.right - r.left - S(8);
        if (TextW(dc, label) > room && !name.empty()) {
            size_t paren = name.find(L" (0x");
            if (paren != std::wstring::npos) label = name.substr(0, paren) + L" " + durText;
            if (TextW(dc, label) > room) label = durText;
        }
        if (TextW(dc, label) <= room && r.bottom - r.top >= m_lineH - S(4)) {
            RECT tr = r;
            SetTextColor(dc, c == kBlue ? RGB(255, 255, 255) : kInk);
            DrawTextW(dc, label.c_str(), (int)label.size(), &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }
    for (int k = 0; k < 3; k++) {
        FrameR(dc, lane[k], kFrame);
        TextRight(dc, m_left - S(5), lane[k].top + (laneH - m_lineH) / 2, laneName[k], kInk2);
    }

    // 확대한 구간의 큐에 쌓인 수
    int axisY = y;
    if (rc.bottom - axisH - y >= m_lineH + S(24)) {
        RECT p = {m_left, y + m_lineH, m_right, rc.bottom - axisH - S(2)};
        TextAt(dc, m_left, y, L"큐에 쌓인 수 (건)", kInk);
        double maxv = 10.0;
        std::vector<std::pair<uint64_t, double> > pts;
        for (size_t i = 0; i < m_series.size(); i++) {
            uint64_t b0 = BucketQpc(m_first + i), b1 = BucketQpc(m_first + i + 1);
            if (b1 <= z0 || b0 >= z1) continue;
            double v = m_est[i] >= 0 ? (double)(m_est[i] > m_series[i].depth ? m_est[i] : m_series[i].depth)
                                     : (double)m_series[i].depth;
            if (v < 0) continue;
            if (v > maxv) maxv = v;
            pts.push_back(std::make_pair(b0 + (b1 - b0) / 2, v));
        }
        double ymax = NiceCeil(maxv);
        std::vector<POINT> line;
        const int h = p.bottom - p.top;
        for (size_t i = 0; i < pts.size(); i++) {
            POINT pt = {XofZoom(pts[i].first), p.bottom - 1 - (int)(pts[i].second * (h - 2) / ymax)};
            if (!line.empty() && pt.x > line.back().x + 1) {
                for (int x = line.back().x; x < pt.x; x++) {
                    int yy = line.back().y + (pt.y - line.back().y) * (x - line.back().x) / (pt.x - line.back().x);
                    FillR(dc, x, yy, x + 1, p.bottom, kLineFill);
                }
            }
            line.push_back(pt);
        }
        Polyline2(dc, line, kLine, S(2), PS_SOLID);
        FrameR(dc, p, kFrame);
        YLabel(dc, p, p.bottom, m_lineH, S(3), L"0");
        YLabel(dc, p, p.top, m_lineH, S(3), CountText(ymax));
        axisY = p.bottom + S(2);
    }
    // 시간 축 (확대한 구간)
    for (int k = 0; k <= 5; k++) {
        uint64_t q = z0 + span * (uint64_t)k / 5;
        std::wstring w = m_an->WallTime(q);
        if (m_zoomSec >= 20.0 && w.size() > 8 && w[2] == L':') w = w.substr(0, 8);
        int tw = TextW(dc, w);
        int x = m_left + width * k / 5;
        TextAt(dc, x - (k == 0 ? 0 : (k == 5 ? tw : tw / 2)), axisY, w, kInk2);
    }
}

// ---------------------------------------------------------------------------------------------
// 메시지별
// ---------------------------------------------------------------------------------------------
void GraphView::PickEntities()
{
    struct Sc {
        double peakQ, us;
    };
    std::map<uint64_t, Sc> agg;
    double maxTotQ = 0, totUs = 0;
    for (size_t i = 0; i < m_wins.size(); i++) {
        double totQ = 0;
        for (size_t k = 0; k < m_wins[i].size(); k++) {
            const WinEntry& e = m_wins[i][k];
            std::map<uint64_t, Sc>::iterator it = agg.find(e.key);
            if (it == agg.end()) {
                Sc z = {0, 0};
                it = agg.insert(std::make_pair(e.key, z)).first;
            }
            if ((double)e.queued > it->second.peakQ) it->second.peakQ = (double)e.queued;
            it->second.us += (double)e.us;
            totQ += e.queued;
            totUs += (double)e.us;
        }
        if (totQ > maxTotQ) maxTotQ = totQ;
    }
    std::vector<std::pair<double, uint64_t> > rank;
    for (std::map<uint64_t, Sc>::const_iterator it = agg.begin(); it != agg.end(); ++it) {
        double score = (maxTotQ > 0 ? it->second.peakQ / maxTotQ : 0) + (totUs > 0 ? it->second.us / totUs : 0);
        if (score > 0.005) rank.push_back(std::make_pair(score, it->first));
    }
    std::sort(rank.begin(), rank.end(), [](const std::pair<double, uint64_t>& a, const std::pair<double, uint64_t>& b) {
        if (a.first != b.first) return a.first > b.first;
        return a.second < b.second;
    });
    m_others = rank.size() > 5 || agg.size() > rank.size();
    if (rank.size() > 5) rank.resize(5);
    // 색은 메시지를 따라간다. 순위가 바뀌어도 이미 받은 색을 그대로 쓴다.
    for (int s = 0; s < 5; s++) {
        bool keep = false;
        for (size_t i = 0; i < rank.size(); i++)
            if (rank[i].second == m_slotKey[s]) keep = true;
        if (!keep) m_slotKey[s] = 0;
    }
    for (size_t i = 0; i < rank.size(); i++) {
        bool has = false;
        for (int s = 0; s < 5; s++)
            if (m_slotKey[s] == rank[i].second) has = true;
        if (has) continue;
        for (int s = 0; s < 5; s++) {
            if (m_slotKey[s] == 0) {
                m_slotKey[s] = rank[i].second;
                break;
            }
        }
    }
}

// 1초 창마다 메시지별 값을 쌓아 그린다. queue = 큐에 쌓인 수, 아니면 스레드 점유(%).
void GraphView::DrawStack(HDC dc, const RECT& p, bool queue, double ymax)
{
    const int h = p.bottom - p.top;
    for (size_t i = 0; i < m_wins.size(); i++) {
        uint64_t win = m_winFirst + i;
        int x0 = XofBucket((double)(win * kWinBuckets)), x1 = XofBucket((double)((win + 1) * kWinBuckets));
        if (x1 <= x0) continue;
        double v[6] = {0, 0, 0, 0, 0, 0};
        for (size_t k = 0; k < m_wins[i].size(); k++) {
            const WinEntry& e = m_wins[i][k];
            int slot = 5;
            for (int s = 0; s < 5; s++)
                if (m_slotKey[s] == e.key) slot = s;
            v[slot] += queue ? (double)e.queued : (double)e.us / 10000.0;  // us / 1초 = %
        }
        int base = p.bottom - 1;
        double used = 0;
        for (int s = 0; s < 6; s++) {
            double val = v[s];
            if (used + val > ymax) val = ymax - used;
            if (val <= 0) continue;
            int hh = (int)(val * (h - 2) / ymax + 0.5);
            if (hh < 1) {
                if (val < ymax / 200.0) continue;
                hh = 1;
            }
            if (base - hh < p.top + 1) hh = base - p.top - 1;
            if (hh > 0) FillR(dc, x0, base - hh, x1, base, s < 5 ? kSlotColor[s] : kOtherColor);
            base -= hh;
            used += val;
        }
    }
}

void GraphView::DrawByMsg(HDC dc, const RECT& rc)
{
    // 범례
    int y = rc.top + S(3);
    int tx = m_left;
    for (int s = 0; s < 5; s++) {
        if (m_slotKey[s] == 0) continue;
        std::wstring name = EntityName(m_slotKey[s]);
        if (tx + TextW(dc, name) + m_lineH > m_right) break;
        tx = Legend(dc, tx, y, m_lineH, kSlotColor[s], name, m_charW * 3);
    }
    if (m_others) Legend(dc, tx, y, m_lineH, kOtherColor, L"그 밖", m_charW * 3);
    if (tx == m_left && !m_others) TextAt(dc, m_left, y, L"아직 그릴 메시지가 없음", kInk2);
    y += m_lineH + S(2);

    const int axisH = m_lineH + S(2);
    const int gap = S(4);
    int rowH = (rc.bottom - y - axisH - 2 * (m_lineH + gap)) / 2;
    if (rowH < S(14)) rowH = S(14);

    double maxQ = 0;
    for (size_t i = 0; i < m_wins.size(); i++) {
        double t = 0;
        for (size_t k = 0; k < m_wins[i].size(); k++) t += m_wins[i][k].queued;
        if (t > maxQ) maxQ = t;
    }
    const bool limit = maxQ >= 4000.0;
    double qmax = limit ? 12000.0 : NiceCeil(maxQ < 10.0 ? 10.0 : maxQ);
    if (limit && maxQ > 12000.0) qmax = NiceCeil(maxQ);

    RECT p = {m_left, y + m_lineH, m_right, y + m_lineH + rowH};
    m_plotsRc = p;
    TextAt(dc, m_left, y, L"큐에 쌓인 메시지 (메시지별, 건)", kInk);
    {
        double t1 = limit ? 5000.0 : qmax / 2;
        int y1 = p.bottom - (int)(t1 * rowH / qmax);
        FillR(dc, p.left, y1, p.right, y1 + 1, kGrid);
        DrawStack(dc, p, true, qmax);
        if (limit) {
            int y2 = p.bottom - (int)(10000.0 * rowH / qmax);
            DashH(dc, p.left, p.right, y2, kInk2);
            TextRight(dc, p.right - S(4), y2 + 1, L"큐 한도 10,000", kInk2);
            YLabel(dc, p, y2, m_lineH, S(3), L"10,000");
            if (rowH >= m_lineH * 3) YLabel(dc, p, y1, m_lineH, S(3), L"5,000");
        } else {
            YLabel(dc, p, p.top, m_lineH, S(3), CountText(qmax));
            if (rowH >= m_lineH * 3) YLabel(dc, p, y1, m_lineH, S(3), CountText(t1));
        }
        FrameR(dc, p, kFrame);
        YLabel(dc, p, p.bottom, m_lineH, S(3), L"0");
    }
    y = p.bottom + gap;
    RECT o = {m_left, y + m_lineH, m_right, y + m_lineH + rowH};
    if (o.bottom <= rc.bottom - axisH + S(2)) {
        TextAt(dc, m_left, y, L"UI 스레드 점유 (메시지별, %)", kInk);
        FillR(dc, o.left, o.bottom - rowH / 2, o.right, o.bottom - rowH / 2 + 1, kGrid);
        DrawStack(dc, o, false, 100.0);
        FrameR(dc, o, kFrame);
        YLabel(dc, o, o.bottom, m_lineH, S(3), L"0");
        YLabel(dc, o, o.top, m_lineH, S(3), L"100");
        m_plotsRc.bottom = o.bottom;
    }
    DrawTimeAxis(dc, m_plotsRc.bottom + S(2));
}

// ---------------------------------------------------------------------------------------------
// 마우스
// ---------------------------------------------------------------------------------------------
void GraphView::DrawTip(HDC dc, const RECT& rc, const Tip& tip)
{
    const int pad = S(6);
    int maxW = rc.right - rc.left - S(16);
    int w = 0;
    for (size_t i = 0; i < tip.lines.size(); i++) {
        int tw = TextW(dc, tip.lines[i]);
        if (tw > w) w = tw;
    }
    if (w > maxW - pad * 2) w = maxW - pad * 2;
    const int bw = w + pad * 2, bh = (int)tip.lines.size() * m_lineH + pad;
    int bx = m_hoverX + S(14);
    if (bx + bw > rc.right - S(4)) bx = m_hoverX - S(14) - bw;
    if (bx < rc.left + S(4)) bx = rc.left + S(4);
    int by = m_hoverY + S(16);
    if (by + bh > rc.bottom - S(2)) by = m_hoverY - S(10) - bh;
    if (by < rc.top + S(2)) by = rc.top + S(2);
    RECT box = {bx, by, bx + bw, by + bh};
    FillR(dc, box.left, box.top, box.right, box.bottom, kTipBack);
    FrameR(dc, box, kInk2);
    for (size_t i = 0; i < tip.lines.size(); i++) {
        RECT tr = {bx + pad, by + pad / 2 + (int)i * m_lineH, bx + pad + w, by + pad / 2 + (int)(i + 1) * m_lineH};
        SetTextColor(dc, kInk);
        DrawTextW(dc, tip.lines[i].c_str(), (int)tip.lines[i].size(), &tr, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
}

void GraphView::HoverRows(Tip& tip)
{
    if (m_hoverX < m_left || m_hoverX >= m_right || m_hoverY < 0) return;
    // 원인 띠 위: 그 구간의 설명
    int hit = -1;
    for (size_t i = 0; i < m_inc.size(); i++) {
        int x0 = XofBucket((double)m_inc[i].b0), x1 = XofBucket((double)m_inc[i].b1);
        if (x1 - x0 < 3) x1 = x0 + 3;
        if (m_hoverX >= x0 - 1 && m_hoverX <= x1) hit = (int)i;
    }
    if (m_mode == GV_CAUSE && PtIn(m_stripRc, m_hoverX, m_hoverY)) {
        if (hit < 0) return;
        const Incident& in = m_inc[(size_t)hit];
        tip.lines.push_back(Fmt(L"%ls  %ls부터 %.1f초%ls", CauseName(in.cause), m_an->WallTime(BucketQpc(in.b0)).c_str(),
                                (double)(in.b1 - in.b0) * kBucketMs / 1000.0, in.ongoing ? L" (진행 중)" : L""));
        tip.lines.push_back(IncidentText(hit));
        if (in.cpuOfBusyPct >= 0)
            tip.lines.push_back(Fmt(L"멈춘 방식  %ls (차지한 시간 중 CPU 사용 %.0f%%)", StallKindName(in.cpuOfBusyPct), in.cpuOfBusyPct));
        tip.lines.push_back(Fmt(L"최대 대기 %ls · 누르면 문제 구간 목록으로", WaitText((double)in.maxWaitMs).c_str()));
        return;
    }
    if (!PtIn(m_plotsRc, m_hoverX, m_hoverY)) return;
    const Agg& a = m_px[(size_t)(m_hoverX - m_left)];
    int64_t idx = BucketAtX(m_hoverX);
    if (!a.any || idx < 0) return;
    tip.lines.push_back(m_an->WallTime(BucketQpc(m_first + (uint64_t)idx)));
    if (a.est >= 0) tip.lines.push_back(Fmt(L"큐에 쌓인 수  약 %ls건 (추정)", FmtCount((uint64_t)(a.est > a.depth ? a.est : a.depth)).c_str()));
    else if (a.depth >= 0) tip.lines.push_back(Fmt(L"큐에 쌓인 수  %ls건", FmtCount((uint64_t)a.depth).c_str()));
    if (a.rateIn >= 0)
        tip.lines.push_back(Fmt(L"초당  들어옴 %ls · 꺼냄 %ls", CountText(a.rateIn).c_str(), CountText(a.rateOut).c_str()));
    if (a.postFail > 0) tip.lines.push_back(Fmt(L"post 실패  %ls건", FmtCount(a.postFail).c_str()));
    tip.lines.push_back(Fmt(L"큐 대기  최대 %ls ms (앞 1초 동안)", FmtCount(a.maxWaitMs).c_str()));
    tip.lines.push_back(Fmt(L"점유  짧은 처리 %.0f%% · 느린 처리 %.0f%% · 펌프 안 %.0f%% · 펌프 밖 %.0f%%", a.shortPct, a.slowPct,
                            a.sentPct, a.gapPct));
    if (a.cpuPct >= 0) tip.lines.push_back(Fmt(L"CPU 사용  %.0f%% (UI 스레드)", a.cpuPct));
    if (a.maxDurUs > 0) tip.lines.push_back(Fmt(L"가장 긴 처리  %ls ms", FmtMs(a.maxDurUs / 1000.0).c_str()));
    if (m_mode == GV_CAUSE && hit >= 0) tip.lines.push_back(Fmt(L"원인  %ls", CauseName(m_inc[(size_t)hit].cause)));
}

void GraphView::HoverTimeline(Tip& tip)
{
    if (m_hoverX < m_left || m_hoverX >= m_right || m_hoverY < 0) return;
    if (PtIn(m_overRc, m_hoverX, m_hoverY)) {
        int64_t idx = BucketAtX(m_hoverX);
        if (idx < 0) return;
        tip.lines.push_back(m_an->WallTime(BucketQpc(m_first + (uint64_t)idx)));
        for (size_t i = 0; i < m_inc.size(); i++) {
            if (m_first + (uint64_t)idx >= m_inc[i].b0 && m_first + (uint64_t)idx < m_inc[i].b1) {
                tip.lines.push_back(Fmt(L"%ls  %ls", CauseName(m_inc[i].cause), IncidentText((int)i).c_str()));
            }
        }
        tip.lines.push_back(L"누르면 이 시각을 확대");
        return;
    }
    for (size_t i = m_blocks.size(); i-- > 0;) {
        RECT r = m_blocks[i].rc;
        r.left -= 1;
        r.right += 1;
        if (!PtIn(r, m_hoverX, m_hoverY)) continue;
        const WorkSpan& sp = m_spans[m_blocks[i].span];
        std::wstring name = sp.type == MQM_REC_GAP ? GapName(sp.message)
                                                   : MsgName(sp.message) + (sp.type == MQM_REC_SENT ? L" (Sent)" : L"");
        tip.lines.push_back(name);
        tip.lines.push_back(Fmt(L"%ls부터 %ls ms", m_an->WallTime(sp.qpc).c_str(), FmtMs(m_an->TicksToMs(sp.dur)).c_str()));
        if (sp.type == MQM_REC_MSG && sp.waitMs > 0) tip.lines.push_back(Fmt(L"큐 대기  %ls ms", FmtCount(sp.waitMs).c_str()));
        size_t ns = 0;
        for (size_t k = 0; k < m_sampleQpc.size(); k++)
            if (m_sampleQpc[k] >= sp.qpc && m_sampleQpc[k] <= sp.qpc + sp.dur) ns++;
        tip.lines.push_back(ns ? Fmt(L"스택 표본 %ls개 · 누르면 호출 스택", FmtCount(ns).c_str()) : std::wstring(L"누르면 그 시각의 로그"));
        return;
    }
}

void GraphView::HoverByMsg(Tip& tip)
{
    if (!PtIn(m_plotsRc, m_hoverX, m_hoverY) || m_wins.empty()) return;
    int64_t idx = BucketAtX(m_hoverX);
    if (idx < 0) return;
    uint64_t win = (m_first + (uint64_t)idx) / kWinBuckets;
    if (win < m_winFirst || win >= m_winFirst + m_wins.size()) return;
    const std::vector<WinEntry>& w = m_wins[(size_t)(win - m_winFirst)];
    std::wstring t = m_an->WallTime(BucketQpc(win * kWinBuckets));
    if (t.size() > 8 && t[2] == L':') t = t.substr(0, 8);
    tip.lines.push_back(t + L" 부터 1초");
    double q[6] = {0, 0, 0, 0, 0, 0}, o[6] = {0, 0, 0, 0, 0, 0};
    for (size_t k = 0; k < w.size(); k++) {
        int slot = 5;
        for (int s = 0; s < 5; s++)
            if (m_slotKey[s] == w[k].key) slot = s;
        q[slot] += w[k].queued;
        o[slot] += (double)w[k].us / 10000.0;
    }
    for (int s = 0; s < 6; s++) {
        if (q[s] < 0.5 && o[s] < 0.5) continue;
        std::wstring name = s < 5 ? EntityName(m_slotKey[s]) : std::wstring(L"그 밖");
        tip.lines.push_back(Fmt(L"%ls  큐 %ls건 · 점유 %.0f%%", name.c_str(), CountText(q[s]).c_str(), o[s]));
    }
}

bool GraphView::SetHover(int x, int y)
{
    if (x == m_hoverX && y == m_hoverY) return false;
    m_hoverX = x;
    m_hoverY = y;
    return true;
}

GraphHit GraphView::Click(int x, int y)
{
    GraphHit hit;
    if (!m_an || m_series.empty() || x < m_left || x >= m_right) return hit;
    if (m_mode == GV_TIMELINE) {
        const uint64_t span = ZoomSpan();
        if (PtIn(m_overRc, x, y)) {
            // 누른 곳이 가운데 오게 옮긴다. 오른쪽 끝이면 다시 최근을 따라간다.
            int64_t idx = BucketAtX(x);
            uint64_t latest = BucketQpc(m_first + m_series.size());
            if (idx < 0) return hit;
            uint64_t end = BucketQpc(m_first + (uint64_t)idx) + span / 2;
            m_zoomEnd = (end >= latest || x >= m_right - S(6)) ? 0 : end;
            return hit;
        }
        if (!PtIn(m_lanesRc, x, y)) return hit;
        for (size_t i = m_blocks.size(); i-- > 0;) {
            RECT r = m_blocks[i].rc;
            r.left -= 1;
            r.right += 1;
            if (!PtIn(r, x, y)) continue;
            const WorkSpan& sp = m_spans[m_blocks[i].span];
            hit.kind = GraphHit::SPAN;
            hit.qpc = sp.qpc;
            hit.qpcTo = sp.qpc + sp.dur;
            return hit;
        }
        uint64_t z1 = ZoomEnd();
        uint64_t z0 = z1 > span ? z1 - span : 0;
        hit.kind = GraphHit::TIME;
        hit.qpc = z0 + (uint64_t)((double)span * (x - m_left) / (double)(m_right - m_left));
        return hit;
    }
    if (m_mode == GV_CAUSE && PtIn(m_stripRc, x, y)) {
        for (size_t i = 0; i < m_inc.size(); i++) {
            int x0 = XofBucket((double)m_inc[i].b0), x1 = XofBucket((double)m_inc[i].b1);
            if (x1 - x0 < 3) x1 = x0 + 3;
            if (x < x0 - 2 || x > x1 + 2) continue;
            hit.kind = GraphHit::INCIDENT;
            hit.incident = (int)i;
            hit.qpc = BucketQpc(m_inc[i].peakBucket);
            return hit;
        }
        return hit;
    }
    int64_t idx = BucketAtX(x);
    if (idx < 0) return hit;
    hit.kind = GraphHit::TIME;
    hit.qpc = BucketQpc(m_first + (uint64_t)idx);
    return hit;
}

bool GraphView::Wheel(int delta)
{
    if (m_mode != GV_TIMELINE || delta == 0) return false;
    double z = delta > 0 ? m_zoomSec / 2 : m_zoomSec * 2;
    if (z < 0.5) z = 0.5;
    if (z > 60.0) z = 60.0;
    if (z == m_zoomSec) return false;
    m_zoomSec = z;
    return true;
}

}  // namespace mqm
