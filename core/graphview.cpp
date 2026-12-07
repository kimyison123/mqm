#include "graphview.h"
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
// 메시지마다 색을 하나씩 준다 (순위가 바뀌어도 색은 메시지를 따라간다).
const COLORREF kBlue = RGB(0x25, 0x7d, 0xe0);
const COLORREF kMagenta = RGB(0xe8, 0x5d, 0x96);
const COLORREF kOrange = RGB(0xf4, 0x72, 0x30);
const COLORREF kAqua = RGB(0x00, 0xb8, 0x94);
const COLORREF kYellow = RGB(0xf2, 0xa6, 0x00);
const COLORREF kTipBack = RGB(255, 255, 240);
const COLORREF kSelBack = RGB(255, 243, 200);  // 고른 구간의 바탕
const COLORREF kMark = RGB(70, 70, 70);        // 구간 표시 세로줄

const COLORREF kSlotColor[5] = {kBlue, kOrange, kAqua, kYellow, kMagenta};
const COLORREF kOtherColor = RGB(190, 190, 190);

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

void DashV(HDC dc, int x, int t, int b, COLORREF c)
{
    for (int y = t; y < b; y += 6) FillR(dc, x, y, x + 1, y + 4 < b ? y + 4 : b, c);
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

std::wstring CountText(double v)
{
    return FmtCount((uint64_t)(v < 0 ? 0 : v + 0.5));
}

bool PtIn(const RECT& r, int x, int y)
{
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

}  // namespace

GraphView::GraphView()
    : m_rangeSec(60), m_an(NULL), m_first(0), m_winFirst(0), m_others(false), m_dpi(96), m_lineH(16), m_charW(7),
      m_left(0), m_right(0), m_hoverX(-1), m_hoverY(-1)
{
    m_selOn = false;
    m_selFrom = 0;
    m_queueLimit = MQM_POST_LIMIT_DEFAULT;
    for (int i = 0; i < 5; i++) m_slotKey[i] = 0;
    SetRectEmpty(&m_plotsRc);
}

void GraphView::SetRangeSec(int sec)
{
    m_rangeSec = sec < 0 ? 0 : sec;
}

void GraphView::Reset()
{
    m_series.clear();
    m_wins.clear();
    for (int i = 0; i < 5; i++) m_slotKey[i] = 0;
    m_others = false;
    m_sections.clear();
    m_selOn = false;
    m_selFrom = 0;
}

void GraphView::SetSelection(bool on, uint64_t fromQpc)
{
    m_selOn = on;
    m_selFrom = fromQpc;
}

uint64_t GraphView::BucketQpc(uint64_t absBucket) const
{
    return m_an ? m_an->BucketQpc(absBucket) : 0;
}

void GraphView::Update(Analyzer& an)
{
    m_an = &an;
    size_t want = m_rangeSec > 0 ? (size_t)m_rangeSec * (1000 / kBucketMs) : 36000;
    an.GetSeries(want, m_series, m_first);
    an.GetSections(m_sections);
    m_queueLimit = an.QueueLimit();
    if (m_series.empty()) {
        m_wins.clear();
        return;
    }
    an.GetWindows(m_rangeSec > 0 ? (size_t)m_rangeSec + 1 : 3600, m_wins, m_winFirst);
    PickEntities();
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

int GraphView::XofQpc(uint64_t qpc) const
{
    if (!m_an) return m_left;
    double ticksPerBucket = (double)m_an->Freq() * kBucketMs / 1000.0;
    double base = (double)m_an->BaseQpc();
    return XofBucket(((double)qpc - base) / ticksPerBucket);
}

uint64_t GraphView::QpcAtX(int x) const
{
    size_t total = TotalBuckets();
    int width = m_right - m_left;
    int px = x - m_left;
    if (!m_an || total == 0 || width <= 0 || px < 0 || px >= width) return 0;
    double pos = ((double)px + 0.5) * (double)total / (double)width - (double)(total - m_series.size());
    if (pos < 0 || pos >= (double)m_series.size()) return 0;
    double ticksPerBucket = (double)m_an->Freq() * kBucketMs / 1000.0;
    return m_an->BaseQpc() + (uint64_t)(((double)m_first + pos) * ticksPerBucket);
}

const Section* GraphView::SectionAt(uint64_t qpc) const
{
    for (size_t i = 0; i < m_sections.size(); i++)
        if (qpc >= m_sections[i].from && qpc < m_sections[i].to) return &m_sections[i];
    return NULL;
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

    m_left = rc.left + m_charW * 9;
    m_right = rc.right - m_charW * 3;
    SetRectEmpty(&m_plotsRc);

    if (m_right - m_left >= 40 && rc.bottom - rc.top >= m_lineH * 5) {
        if (!m_an || m_series.empty()) {
            DrawEmpty(dc, rc);
        } else {
            DrawByMsg(dc, rc);
            Tip tip;
            HoverByMsg(tip);
            if (!tip.lines.empty()) {
                if (m_hoverX >= m_left && m_hoverX < m_right && !IsRectEmpty(&m_plotsRc))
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
    // 큐 한도의 40%를 넘으면 한도 선을 함께 그린다 (한도는 대상 PC의 레지스트리 값, 기본 10,000).
    const double cap = (double)m_queueLimit;
    const bool limit = maxQ >= cap * 0.4;
    double qmax = limit ? cap * 1.2 : NiceCeil(maxQ < 10.0 ? 10.0 : maxQ);
    if (limit && maxQ > qmax) qmax = NiceCeil(maxQ);

    RECT p = {m_left, y + m_lineH, m_right, y + m_lineH + rowH};
    m_plotsRc = p;
    TextAt(dc, m_left, y, L"큐에 쌓인 메시지 (메시지별, 건)", kInk);
    {
        double t1 = limit ? cap / 2 : qmax / 2;
        int y1 = p.bottom - (int)(t1 * rowH / qmax);
        DrawSelection(dc, p);
        FillR(dc, p.left, y1, p.right, y1 + 1, kGrid);
        DrawStack(dc, p, true, qmax);
        if (limit) {
            int y2 = p.bottom - (int)(cap * rowH / qmax);
            DashH(dc, p.left, p.right, y2, kInk2);
            TextRight(dc, p.right - S(4), y2 + 1, L"큐 한도 " + CountText(cap), kInk2);
            YLabel(dc, p, y2, m_lineH, S(3), CountText(cap));
            if (rowH >= m_lineH * 3) YLabel(dc, p, y1, m_lineH, S(3), CountText(t1));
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
        DrawSelection(dc, o);
        FillR(dc, o.left, o.bottom - rowH / 2, o.right, o.bottom - rowH / 2 + 1, kGrid);
        DrawStack(dc, o, false, 100.0);
        FrameR(dc, o, kFrame);
        YLabel(dc, o, o.bottom, m_lineH, S(3), L"0");
        YLabel(dc, o, o.top, m_lineH, S(3), L"100");
        m_plotsRc.bottom = o.bottom;
    }
    DrawMarkers(dc);
    DrawTimeAxis(dc, m_plotsRc.bottom + S(2));
}

// 고른 구간의 바탕색. 막대보다 먼저 칠한다.
void GraphView::DrawSelection(HDC dc, const RECT& p)
{
    if (!m_selOn) return;
    for (size_t i = 0; i < m_sections.size(); i++) {
        const Section& s = m_sections[i];
        if (s.from != m_selFrom) continue;
        int x0 = s.from == 0 ? m_left : XofQpc(s.from);
        int x1 = s.to == kOpenEnd ? m_right : XofQpc(s.to);
        if (x1 <= x0) x1 = x0 + 1;
        FillR(dc, x0, p.top + 1, x1 < p.right ? x1 : p.right, p.bottom - 1, kSelBack);
        return;
    }
}

// 구간 표시: 보낸 시각에 세로줄, 그 옆에 구간 번호. 촘촘하면 줄과 번호를 건너뛴다.
void GraphView::DrawMarkers(HDC dc)
{
    if (m_sections.empty() || IsRectEmpty(&m_plotsRc) || m_series.empty()) return;
    const uint64_t firstQpc = BucketQpc(m_first);
    int lastLine = -1000, lastLabelRight = -1000;
    for (size_t i = 0; i < m_sections.size(); i++) {
        const Section& s = m_sections[i];
        if (!s.marked || s.from < firstQpc) continue;  // 그래프 왼쪽 밖
        int x = XofQpc(s.from);
        if (x >= m_right) continue;
        if (x - lastLine < S(3)) continue;
        lastLine = x;
        const bool sel = m_selOn && s.from == m_selFrom;
        if (sel) FillR(dc, x, m_plotsRc.top, x + 1, m_plotsRc.bottom, kMark);
        else DashV(dc, x, m_plotsRc.top, m_plotsRc.bottom, kMark);
        std::wstring label = Fmt(L"%u", s.number);
        int tw = TextW(dc, label);
        int lx = x + S(3);
        if (lx < lastLabelRight + S(4) || lx + tw + S(4) > m_right) continue;
        RECT box = {lx - S(2), m_plotsRc.top + S(2), lx + tw + S(2), m_plotsRc.top + S(2) + m_lineH};
        FillR(dc, box.left, box.top, box.right, box.bottom, sel ? kMark : kBack);
        FrameR(dc, box, kMark);
        TextAt(dc, lx, box.top + S(1), label, sel ? kBack : kInk);
        lastLabelRight = box.right;
    }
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
    const Section* sec = SectionAt(QpcAtX(m_hoverX));
    if (sec) {
        const bool sel = m_selOn && sec->from == m_selFrom;
        tip.lines.push_back(SectionName(*sec) + (sel ? L"  (누르면 전체 보기로)" : L"  (누르면 이 구간만 집계)"));
    }
}

bool GraphView::SetHover(int x, int y)
{
    if (x == m_hoverX && y == m_hoverY) return false;
    m_hoverX = x;
    m_hoverY = y;
    return true;
}

// 누른 곳의 시각. 그래프 밖이면 0.
uint64_t GraphView::Click(int x, int y)
{
    if (!m_an || m_series.empty() || !PtIn(m_plotsRc, x, y)) return 0;
    return QpcAtX(x);
}

}  // namespace mqm
