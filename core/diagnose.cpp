#include "diagnose.h"
#include "format.h"
#include "msgnames.h"
#include <algorithm>

namespace mqm {

namespace {
const int kQueueLimitDiag = 10000;  // 스레드당 posted 메시지 한도 (Windows 기본값)

struct WinSum {
    bool     problem;
    uint64_t shortUs, slowUs, sentUs, gapUs;
    uint32_t buckets;
    bool     liveOnly;  // 레코드 없이 "지금" 상태만으로 표시된 창
};
}  // namespace

const wchar_t* CauseName(int cause)
{
    switch (cause) {
    case CAUSE_FLOOD:   return L"폭주";
    case CAUSE_SLOW:    return L"느린 처리";
    case CAUSE_SENT:    return L"Sent 끼어들기";
    case CAUSE_OUTSIDE: return L"펌프 밖 작업";
    case CAUSE_UNKNOWN: return L"원인 불명";
    }
    return L"";
}

void FindIncidents(const std::vector<Bucket>& series, uint64_t first, uint32_t thrWaitMs, double thrDurMs,
                   const LiveHint* live, std::vector<Incident>& out)
{
    out.clear();
    const size_t n = series.size();
    if (n == 0) return;
    if (thrWaitMs == 0) thrWaitMs = 1;

    // 1) 밀린 칸 표시. t에 꺼낸 메시지가 W만큼 기다렸다면 [t - W, t] 동안 큐가 밀려 있었다.
    std::vector<unsigned char> mark(n, 0);
    {
        size_t reach = n;  // 이 위치부터 표시해야 한다
        for (size_t i = n; i-- > 0;) {
            uint32_t w = series[i].maxWaitMs;
            if (w >= thrWaitMs) {
                size_t back = (size_t)(w / kBucketMs);
                size_t lo = back > i ? 0 : i - back;
                if (lo < reach) reach = lo;
            }
            if (i >= reach) mark[i] = 1;
        }
    }
    // 지금 멈춰 있는 중이면 레코드가 아직 없다. 프로브가 돌아오지 않은 시간과 처리 중인 메시지의 경과 시간으로 안다.
    size_t liveStart = n;
    bool liveSlow = false;
    if (live) {
        double ms = live->pendingMs;
        if (live->curActive && live->curElapsedMs > ms) ms = live->curElapsedMs;
        liveSlow = live->curActive && live->curElapsedMs >= thrDurMs && live->curElapsedMs >= (double)thrWaitMs / 2;
        if (ms >= (double)thrWaitMs) {
            size_t back = (size_t)(ms / kBucketMs) + 1;
            liveStart = back > n ? 0 : n - back;
            for (size_t i = liveStart; i < n; i++) mark[i] = 2 | mark[i];
        }
    }

    // 2) 1초 창마다 원인을 정한다. 창은 칸 번호의 배수에 맞춰 시간이 흘러도 경계가 움직이지 않게 한다.
    const uint64_t w0 = first / kWinBuckets;
    const uint64_t w1 = (first + n - 1) / kWinBuckets;
    const size_t m = (size_t)(w1 - w0 + 1);
    std::vector<WinSum> ws(m);
    for (size_t k = 0; k < m; k++) {
        ws[k].problem = false;
        ws[k].shortUs = ws[k].slowUs = ws[k].sentUs = ws[k].gapUs = 0;
        ws[k].buckets = 0;
        ws[k].liveOnly = true;
    }
    for (size_t i = 0; i < n; i++) {
        WinSum& w = ws[(size_t)((first + i) / kWinBuckets - w0)];
        const Bucket& b = series[i];
        w.buckets++;
        if (mark[i]) w.problem = true;
        if (mark[i] & 1) w.liveOnly = false;
        w.slowUs += b.slowUs;
        w.shortUs += b.busyUs > b.slowUs ? b.busyUs - b.slowUs : 0;
        w.sentUs += b.sentUs;
        w.gapUs += b.gapUs;
    }
    std::vector<int> cause(m, CAUSE_NONE);
    for (size_t k = 0; k < m; k++) {
        const WinSum& w = ws[k];
        if (!w.problem) continue;
        uint64_t span = (uint64_t)w.buckets * kBucketMs * 1000;
        uint64_t best = w.shortUs;
        int c = CAUSE_FLOOD;
        if (w.slowUs > best) { best = w.slowUs; c = CAUSE_SLOW; }
        if (w.sentUs > best) { best = w.sentUs; c = CAUSE_SENT; }
        if (w.gapUs > best) { best = w.gapUs; c = CAUSE_OUTSIDE; }
        // 스레드가 한가했는데 대기만 길었다면 원인을 말할 수 없다.
        if (best * 10 < span) c = (w.liveOnly && liveSlow) ? CAUSE_SLOW : CAUSE_UNKNOWN;
        cause[k] = c;
    }
    // 3) 다듬기: 원인 불명은 옆의 원인에 붙이고, 1초짜리 틈과 튀는 값은 메운다.
    for (size_t k = 0; k < m; k++) {
        if (cause[k] != CAUSE_UNKNOWN) continue;
        if (k > 0 && cause[k - 1] != CAUSE_NONE && cause[k - 1] != CAUSE_UNKNOWN) cause[k] = cause[k - 1];
    }
    for (size_t k = m; k-- > 0;) {
        if (cause[k] != CAUSE_UNKNOWN) continue;
        if (k + 1 < m && cause[k + 1] != CAUSE_NONE && cause[k + 1] != CAUSE_UNKNOWN) cause[k] = cause[k + 1];
    }
    for (size_t k = 1; k + 1 < m; k++) {
        if (cause[k - 1] != CAUSE_NONE && cause[k - 1] == cause[k + 1] && cause[k] != cause[k - 1]) cause[k] = cause[k - 1];
    }

    // 4) 같은 원인이 이어진 창을 한 구간으로 묶는다. 양 끝은 실제로 밀린 칸에 맞춰 다듬는다.
    for (size_t k = 0; k < m;) {
        if (cause[k] == CAUSE_NONE) { k++; continue; }
        size_t e = k;
        while (e + 1 < m && cause[e + 1] == cause[k]) e++;
        uint64_t b0 = (w0 + k) * kWinBuckets, b1 = (w0 + e + 1) * kWinBuckets;
        if (b0 < first) b0 = first;
        if (b1 > first + n) b1 = first + n;
        while (b0 < b1 && !mark[(size_t)(b0 - first)]) b0++;
        while (b1 > b0 && !mark[(size_t)(b1 - 1 - first)]) b1--;
        if (b1 > b0) {
            Incident in;
            in.cause = cause[k];
            in.b0 = b0;
            in.b1 = b1;
            in.ongoing = b1 == first + n;
            in.maxWaitMs = 0;
            in.maxDepth = -1;
            in.peakBucket = b0;
            in.maxDurUs = 0;
            in.posted = in.dqPosted = in.postFail = 0;
            uint64_t sh = 0, sl = 0, se = 0, ga = 0;
            uint64_t cpu = 0, cpuSpan = 0, cpuBusy = 0;  // CPU 시간을 잰 칸만
            uint64_t waitBucket = b0;
            for (uint64_t b = b0; b < b1; b++) {
                const Bucket& bk = series[(size_t)(b - first)];
                if (bk.maxWaitMs > in.maxWaitMs) { in.maxWaitMs = bk.maxWaitMs; waitBucket = b; }
                if (bk.depth > in.maxDepth) { in.maxDepth = bk.depth; in.peakBucket = b; }
                if (bk.maxDurUs > in.maxDurUs) in.maxDurUs = bk.maxDurUs;
                in.posted += bk.posted;
                in.dqPosted += bk.dqPosted;
                in.postFail += bk.postFail;
                sl += bk.slowUs;
                sh += bk.busyUs > bk.slowUs ? bk.busyUs - bk.slowUs : 0;
                se += bk.sentUs;
                ga += bk.gapUs;
                if (bk.cpuSpanUs) {
                    cpu += bk.cpuUs;
                    cpuSpan += bk.cpuSpanUs;
                    cpuBusy += (uint64_t)bk.busyUs + bk.sentUs + bk.gapUs;
                }
            }
            if (in.maxDepth <= 0) in.peakBucket = waitBucket;
            double span = (double)(b1 - b0) * kBucketMs * 1000.0;
            in.shortPct = (double)sh * 100.0 / span;
            in.slowPct = (double)sl * 100.0 / span;
            in.sentPct = (double)se * 100.0 / span;
            in.gapPct = (double)ga * 100.0 / span;
            in.cpuPct = cpuSpan ? (double)cpu * 100.0 / (double)cpuSpan : -1.0;
            in.cpuOfBusyPct = -1.0;
            if (cpuSpan && cpuBusy >= cpuSpan / 20) {
                in.cpuOfBusyPct = (double)cpu * 100.0 / (double)cpuBusy;
                if (in.cpuOfBusyPct > 100.0) in.cpuOfBusyPct = 100.0;
            }
            out.push_back(in);
        }
        k = e + 1;
    }
}

std::wstring DescribeIncident(Analyzer& an, const Incident& in)
{
    std::vector<WinEntry> ent;
    an.GetWindowTotals(in.b0 / kWinBuckets, (in.b1 + kWinBuckets - 1) / kWinBuckets, ent);
    const double sec = (double)(in.b1 - in.b0) * kBucketMs / 1000.0;
    std::wstring s;

    if (in.cause == CAUSE_FLOOD) {
        uint64_t posted = 0;
        for (size_t i = 0; i < ent.size(); i++)
            if ((ent[i].key >> 32) == MQM_REC_MSG) posted += ent[i].posted;
        const WinEntry* top = NULL;
        for (size_t i = 0; i < ent.size(); i++) {
            const WinEntry& e = ent[i];
            if ((e.key >> 32) != MQM_REC_MSG) continue;
            if (!top || (posted ? e.posted > top->posted : e.count > top->count)) top = &e;
        }
        if (top && (top->count > 0 || top->posted > 0)) {
            std::wstring name = MsgName((uint32_t)top->key);
            double avgMs = top->count ? (double)top->us / 1000.0 / (double)top->count : 0.0;
            double rate = sec > 0 ? (double)top->count / sec : 0.0;
            if (top->posted > 0)
                s = Fmt(L"%ls: 초당 최대 %ls건 들어옴, 처리는 초당 %ls건 (건당 평균 %ls ms)", name.c_str(),
                        FmtCount(top->peakPosted).c_str(), FmtCount((uint64_t)(rate + 0.5)).c_str(), FmtMs(avgMs).c_str());
            else
                s = Fmt(L"%ls: 초당 %ls건 처리 (건당 평균 %ls ms)", name.c_str(), FmtCount((uint64_t)(rate + 0.5)).c_str(),
                        FmtMs(avgMs).c_str());
        } else {
            s = L"짧은 메시지가 처리 속도보다 많이 들어옴";
        }
    } else if (in.cause == CAUSE_SLOW) {
        const WinEntry* top = NULL;
        for (size_t i = 0; i < ent.size(); i++) {
            const WinEntry& e = ent[i];
            if ((e.key >> 32) != MQM_REC_MSG || e.over == 0) continue;
            if (!top || e.us > top->us) top = &e;
        }
        if (top)
            s = Fmt(L"%ls 처리에 최대 %ls ms, %ls회", MsgName((uint32_t)top->key).c_str(),
                    FmtMs(top->maxUs / 1000.0).c_str(), FmtCount(top->over).c_str());
        else
            s = L"오래 걸리는 처리가 아직 끝나지 않음";
    } else if (in.cause == CAUSE_SENT) {
        const WinEntry* top = NULL;
        const WinEntry* pump = NULL;
        for (size_t i = 0; i < ent.size(); i++) {
            const WinEntry& e = ent[i];
            if ((e.key >> 32) == MQM_REC_SENT && (!top || e.us > top->us)) top = &e;
            if (e.key == WinKey(MQM_REC_GAP, MQM_GAP_INPUMP)) pump = &e;
        }
        if (top && (!pump || top->us >= pump->us))
            s = Fmt(L"다른 스레드가 보낸 %ls 처리에 최대 %ls ms, %ls회", MsgName((uint32_t)top->key).c_str(),
                    FmtMs(top->maxUs / 1000.0).c_str(), FmtCount(top->count).c_str());
        else if (pump)
            s = Fmt(L"펌프 호출 안에서 최대 %ls ms씩 %ls회 멈춤 (다른 스레드가 보낸 메시지 처리 등)",
                    FmtMs(pump->maxUs / 1000.0).c_str(), FmtCount(pump->count).c_str());
        else
            s = L"펌프 호출 안에서 멈춤";
    } else if (in.cause == CAUSE_OUTSIDE) {
        const WinEntry* gap = NULL;
        for (size_t i = 0; i < ent.size(); i++)
            if (ent[i].key == WinKey(MQM_REC_GAP, MQM_GAP_OUTSIDE)) gap = &ent[i];
        if (gap)
            s = Fmt(L"메시지 처리 밖에서 최대 %ls ms씩 %ls회 (OnIdle 등)", FmtMs(gap->maxUs / 1000.0).c_str(),
                    FmtCount(gap->count).c_str());
        else
            s = L"메시지 처리 밖에서 시간을 씀";
    } else {
        s = L"그동안 오래 걸린 처리가 기록되지 않음";
    }

    // 마지막 처리가 끝나지 않은 채로 관찰이 끝났다 (영영 멈췄거나, 멈춘 대상을 끝냈거나).
    uint64_t ub = 0;
    if (an.UnfinishedBucket(ub) && ub + 1 >= in.b0 && ub <= in.b1) s += L" - 끝나지 않음 (관찰을 마칠 때까지 돌아오지 않음)";
    if (in.maxDepth > 0) s += Fmt(L", 큐 최대 %ls건", FmtCount((uint64_t)in.maxDepth).c_str());
    if (in.postFail > 0) s += Fmt(L", post 실패 %ls건", FmtCount(in.postFail).c_str());
    else if (in.maxDepth >= kQueueLimitDiag) s += L" (한도 도달)";
    return s;
}

}  // namespace mqm
