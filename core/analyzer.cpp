#include "analyzer.h"
#include <string.h>
#include <algorithm>

namespace mqm {

namespace {
const size_t kBucketCap = 36000;  // 100ms x 36000 = 1시간
enum { F_BUSY = 0, F_SENT = 1, F_GAP = 2, F_SLOW = 3 };
const size_t kWinCap = kBucketCap / kWinBuckets;
const size_t kSpanCap = 500000;         // 메모리에 유지할 1ms 이상 걸린 일의 수
const uint32_t kTimeSlackMs = 16;       // MSG.time의 단위
const size_t kDqTimesCap = 100000;      // 큐 한도(10,000)보다 넉넉하게
const size_t kPostCntCap = 300000;      // 메모리에 유지할 post 수 기록
const size_t kSampleCap = 50000;        // 메모리에 유지할 스택 표본 수

// PostMessage로 큐에 들어가는 메시지인지. 입력, 타이머, 그리기는 큐에 쌓이지 않고 필요할 때 만들어지며
// 순서도 posted 메시지 뒤로 밀리므로 깊이 계산에서 뺀다.
bool IsQueuedPost(uint32_t msg)
{
    if (msg == WM_TIMER || msg == WM_PAINT || msg == 0x0118 /* WM_SYSTIMER */) return false;
    if (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) return false;
    if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) return false;
    if (msg >= 0x00A0 && msg <= 0x00AD) return false;  // WM_NCMOUSEMOVE ~ WM_NCXBUTTONDBLCLK
    if (msg == 0x00FF /* WM_INPUT */ || (msg >= 0x0240 && msg <= 0x024F) /* 터치, 포인터 */) return false;
    return true;
}

void ClearBucket(Bucket& b)
{
    memset(&b, 0, sizeof(b));
    b.depth = -1;
}
}  // namespace

Analyzer::Analyzer()
    : m_freq(1), m_baseQpc(0), m_baseWall(0), m_thrWaitMs(200), m_thrDurMs(50), m_thrDurTicks(0),
      m_sampleSeq(0), m_sampleClearSeq(0), m_unfinishedEnd(0), m_pendTotal(0), m_cntStartQpc(0), m_cntNative(false), m_histCap(0), m_histHead(0), m_histCount(0), m_bucketFirst(0), m_bucketLast(0), m_bucketAny(false),
      m_winFirst(0), m_winLast(0), m_winAny(false), m_trigPending(false), m_trigQpc(0)
{
    memset(&m_tot, 0, sizeof(m_tot));
    m_tot.lastDepth = -1;
    m_tot.maxDepth = -1;
    Reset(QpcFreq(), QpcNow(), 0, 1000);
}

void Analyzer::Reset(int64_t qpcFreq, uint64_t baseQpc, uint64_t baseWallFt, size_t historyCap)
{
    AutoLock lk(m_lock);
    m_freq = qpcFreq > 0 ? qpcFreq : 1;
    m_baseQpc = baseQpc;
    m_baseWall = baseWallFt;
    m_thrDurTicks = (uint64_t)(m_thrDurMs * (double)m_freq / 1000.0);
    if (historyCap < 1000) historyCap = 1000;
    m_histCap = historyCap;
    m_hist.clear();
    m_hist.resize(m_histCap);
    m_histHead = 0;
    m_histCount = 0;
    m_dqTimes.clear();
    m_postCnts.clear();
    m_cntStartQpc = 0;
    m_cntNative = false;
    m_stacks.clear();
    m_samples.clear();
    m_unfinishedEnd = 0;
    m_sampleSeq = 0;
    m_sampleClearSeq = 0;
    m_pendTotal = 0;
    m_stats.clear();
    m_posts.clear();
    m_buckets.clear();
    m_buckets.resize(kBucketCap);
    for (size_t i = 0; i < kBucketCap; i++) ClearBucket(m_buckets[i]);
    m_bucketFirst = 0;
    m_bucketLast = 0;
    m_bucketAny = false;
    m_wins.clear();
    m_wins.resize(kWinCap);
    m_winFirst = 0;
    m_winLast = 0;
    m_winAny = false;
    m_spans.clear();
    memset(&m_tot, 0, sizeof(m_tot));
    m_tot.lastDepth = -1;
    m_tot.maxDepth = -1;
    m_trigPending = false;
    m_trigQpc = 0;
}

void Analyzer::ClearStats()
{
    AutoLock lk(m_lock);
    m_stats.clear();
    m_posts.clear();
    m_sampleClearSeq = m_sampleSeq;
    uint64_t lost = m_tot.lost;
    memset(&m_tot, 0, sizeof(m_tot));
    m_tot.lost = lost;
    m_tot.lastDepth = -1;
    m_tot.maxDepth = -1;
}

void Analyzer::SetThresholds(uint32_t waitMs, double durMs)
{
    AutoLock lk(m_lock);
    m_thrWaitMs = waitMs;
    m_thrDurMs = durMs;
    m_thrDurTicks = (uint64_t)(durMs * (double)m_freq / 1000.0);
}

void Analyzer::GetThresholds(uint32_t& waitMs, double& durMs)
{
    AutoLock lk(m_lock);
    waitMs = m_thrWaitMs;
    durMs = m_thrDurMs;
}

uint64_t Analyzer::BucketIndex(uint64_t qpc) const
{
    if (qpc <= m_baseQpc) return 0;
    // (qpc - base) / freq 초 * (1000 / kBucketMs)
    return (uint64_t)((double)(qpc - m_baseQpc) * (1000.0 / kBucketMs) / (double)m_freq);
}

Bucket* Analyzer::BucketAt(uint64_t idx)
{
    if (!m_bucketAny) {
        m_bucketAny = true;
        m_bucketFirst = idx;
        m_bucketLast = idx;
        ClearBucket(m_buckets[idx % kBucketCap]);
        return &m_buckets[idx % kBucketCap];
    }
    if (idx > m_bucketLast) {
        uint64_t gap = idx - m_bucketLast;
        if (gap >= kBucketCap) {
            for (size_t i = 0; i < kBucketCap; i++) ClearBucket(m_buckets[i]);
        } else {
            for (uint64_t j = m_bucketLast + 1; j <= idx; j++) ClearBucket(m_buckets[j % kBucketCap]);
        }
        m_bucketLast = idx;
        if (m_bucketLast - m_bucketFirst >= kBucketCap) m_bucketFirst = m_bucketLast - kBucketCap + 1;
    }
    if (idx < m_bucketFirst) return NULL;
    return &m_buckets[idx % kBucketCap];
}

// [startQpc, startQpc + dur) 구간을 걸치는 칸마다 겹친 시간만큼 더한다.
void Analyzer::AddSpan(uint64_t startQpc, uint64_t dur, int field)
{
    if (dur == 0) return;
    if (startQpc < m_baseQpc) startQpc = m_baseQpc;
    const double ticksPerBucket = (double)m_freq * kBucketMs / 1000.0;
    uint64_t endQpc = startQpc + dur;
    uint64_t b0 = BucketIndex(startQpc);
    uint64_t b1 = BucketIndex(endQpc);
    if (b1 - b0 > kBucketCap) b0 = b1 - kBucketCap;
    BucketAt(b1);  // 범위를 먼저 전진시킨다
    for (uint64_t b = b0; b <= b1; b++) {
        double bs = (double)m_baseQpc + (double)b * ticksPerBucket;
        double be = bs + ticksPerBucket;
        // windows.h의 min/max 매크로와 부딪히지 않게 직접 비교한다.
        double s = bs > (double)startQpc ? bs : (double)startQpc;
        double e = be < (double)endQpc ? be : (double)endQpc;
        if (e <= s) continue;
        Bucket* bk = BucketAt(b);
        if (!bk) continue;
        uint32_t us = (uint32_t)((e - s) * 1000000.0 / (double)m_freq);
        if (field == F_BUSY) bk->busyUs += us;
        else if (field == F_SLOW) bk->slowUs += us;
        else if (field == F_SENT) bk->sentUs += us;
        else bk->gapUs += us;
    }
}

uint64_t Analyzer::BucketQpc(uint64_t idx) const
{
    return m_baseQpc + (uint64_t)((double)idx * (double)m_freq * kBucketMs / 1000.0);
}

Analyzer::Win* Analyzer::WinAt(uint64_t win)
{
    if (!m_winAny) {
        m_winAny = true;
        m_winFirst = win;
        m_winLast = win;
        m_wins[win % kWinCap].clear();
        return &m_wins[win % kWinCap];
    }
    if (win > m_winLast) {
        uint64_t gap = win - m_winLast;
        if (gap >= kWinCap) {
            for (size_t i = 0; i < kWinCap; i++) m_wins[i].clear();
        } else {
            for (uint64_t j = m_winLast + 1; j <= win; j++) m_wins[j % kWinCap].clear();
        }
        m_winLast = win;
        if (m_winLast - m_winFirst >= kWinCap) m_winFirst = m_winLast - kWinCap + 1;
    }
    if (win < m_winFirst) return NULL;
    return &m_wins[win % kWinCap];
}

// [startQpc, startQpc + dur) 구간을 걸치는 1초 창마다 겹친 시간만큼 더한다.
void Analyzer::AddWinSpan(uint64_t key, uint64_t startQpc, uint64_t dur)
{
    if (dur == 0) return;
    if (startQpc < m_baseQpc) startQpc = m_baseQpc;
    const double ticksPerWin = (double)m_freq * kBucketMs * kWinBuckets / 1000.0;
    uint64_t endQpc = startQpc + dur;
    uint64_t w0 = BucketIndex(startQpc) / kWinBuckets;
    uint64_t w1 = BucketIndex(endQpc) / kWinBuckets;
    if (w1 - w0 > kWinCap) w0 = w1 - kWinCap;
    WinAt(w1);
    for (uint64_t w = w0; w <= w1; w++) {
        double ws = (double)m_baseQpc + (double)w * ticksPerWin;
        double we = ws + ticksPerWin;
        double s = ws > (double)startQpc ? ws : (double)startQpc;
        double e = we < (double)endQpc ? we : (double)endQpc;
        if (e <= s) continue;
        Win* wn = WinAt(w);
        if (!wn) continue;
        (*wn)[key].us += (uint64_t)((e - s) * 1000000.0 / (double)m_freq);
    }
}

bool Analyzer::IsOver(const MqmRecord& r) const
{
    if (r.type == MQM_REC_MSG) return r.waitMs >= m_thrWaitMs || r.dur >= m_thrDurTicks;
    if (r.type == MQM_REC_SENT || r.type == MQM_REC_GAP) return r.dur >= m_thrDurTicks;
    if (r.type == MQM_REC_POST) return (r.flags & MQM_F_POSTFAILED) != 0;
    return false;
}

void Analyzer::AddOne(const MqmRecord& r)
{
    // 기록 파일에서 읽은 덧붙임: 바로 앞에 나온 표본에 붙인다.
    if (r.type == MQM_REC_SAMPLEINFO || r.type == MQM_REC_WAITNODE || r.type == MQM_REC_OWNERSTACK) {
        if (m_samples.empty() || m_samples.back().qpc != r.qpc) return;
        StackSample& s = m_samples.back();
        if (r.type == MQM_REC_SAMPLEINFO) {
            s.spanUs = (uint32_t)r.wParam;
            s.cpuUs = (uint32_t)r.lParam;
            s.flags = r.flags;
        } else if (r.type == MQM_REC_WAITNODE) {
            if (r.depth != s.chain.size()) return;
            WaitNode n;
            n.type = (uint8_t)(r.message & 0xFF);
            n.status = (uint8_t)((r.message >> 8) & 0xFF);
            n.pid = r.hwnd;
            n.tid = r.tid;
            wchar_t name[MQM_WAITNODE_NAME + 1];
            memcpy(name, MqmPayloadC(&r), MQM_WAITNODE_NAME * sizeof(wchar_t));
            name[MQM_WAITNODE_NAME] = 0;
            n.name = name;
            s.chain.push_back(n);
        } else {
            if ((size_t)r.depth * MQM_STACK_PER_REC != s.ownerFrames.size()) return;
            s.ownerTid = (uint32_t)r.dur;
            uint32_t total = r.flags > MQM_SAMPLE_MAX_FRAMES ? MQM_SAMPLE_MAX_FRAMES : r.flags;
            uint64_t f[MQM_STACK_PER_REC];
            MqmStackGet(&r, f);
            for (int k = 0; k < MQM_STACK_PER_REC && s.ownerFrames.size() < total; k++) s.ownerFrames.push_back(f[k]);
        }
        return;
    }
    if (r.type == MQM_REC_CPU) {
        uint32_t us[MQM_CPU_PER_REC];
        memcpy(us, MqmPayloadC(&r), sizeof(us));
        if (r.qpc < m_baseQpc) return;
        uint64_t idx = BucketIndex(r.qpc + (uint64_t)m_freq / 100);  // 칸의 시작에서 조금 안쪽 (반올림 오차를 피한다)
        for (int k = 0; k < MQM_CPU_PER_REC; k++) {
            if (!(r.flags & (1u << k))) continue;
            Bucket* b = BucketAt(idx + (uint64_t)k);
            if (!b) continue;
            b->cpuUs = us[k];
            b->cpuSpanUs = kBucketMs * 1000;
        }
        return;
    }
    if (r.type == MQM_REC_SAMPLE) {
        // 기록 파일에서 읽은 스택 표본. 조각을 모아 하나로 되돌린다. 히스토리와 통계에는 넣지 않는다.
        if (r.depth == 0) {
            m_pendSample = StackSample();
            m_pendSample.qpc = r.qpc;
            m_pendSample.startQpc = r.dur;
            m_pendTotal = r.flags > MQM_SAMPLE_MAX_FRAMES ? MQM_SAMPLE_MAX_FRAMES : r.flags;
        } else if (m_pendTotal == 0 || r.qpc != m_pendSample.qpc ||
                   (size_t)r.depth * MQM_STACK_PER_REC != m_pendSample.frames.size()) {
            m_pendTotal = 0;  // 짝이 맞지 않는 조각
            return;
        }
        uint64_t f[MQM_STACK_PER_REC];
        MqmStackGet(&r, f);
        for (int k = 0; k < MQM_STACK_PER_REC && m_pendSample.frames.size() < m_pendTotal; k++)
            m_pendSample.frames.push_back(f[k]);
        if (m_pendTotal != 0 && m_pendSample.frames.size() >= m_pendTotal) {
            PushSample(m_pendSample);
            m_pendTotal = 0;
        }
        return;
    }
    if (r.type == MQM_REC_POSTCNT) {
        // 기록 파일에서 읽은 post 수. 이 파일에는 표에서 센 값이 있으므로 POST 레코드로 채운 것은 버린다.
        if (!m_cntNative) {
            m_cntNative = true;
            m_postCnts.clear();
            m_cntStartQpc = 0;
        }
        PushPostCount(r.qpc, r.qpc + r.dur, r.message, (uint32_t)r.wParam);
        return;
    }
    if (r.type == MQM_REC_STACK) {
        // 호출 스택의 뒷부분. 통계나 로그에는 넣지 않고 따로 보관한다.
        if (r.depth < MQM_STACK_MAX_RECS) {
            std::vector<uint64_t>& v = m_stacks[r.dur];
            size_t base = (size_t)r.depth * MQM_STACK_PER_REC;
            if (v.size() < base + MQM_STACK_PER_REC) v.resize(base + MQM_STACK_PER_REC, 0);
            MqmStackGet(&r, &v[base]);
        }
        return;
    }
    m_tot.records++;
    if (m_tot.firstQpc == 0) m_tot.firstQpc = r.qpc;
    if (r.qpc > m_tot.lastQpc) m_tot.lastQpc = r.qpc;

    m_hist[m_histHead] = r;
    m_histHead = (m_histHead + 1) % m_histCap;
    if (m_histCount < m_histCap) m_histCount++;

    switch (r.type) {
    case MQM_REC_MSG:
    case MQM_REC_SENT:
    case MQM_REC_GAP: {
        uint64_t key = ((uint64_t)r.type << 32) | r.message;  // GAP의 message는 펌프 밖/안 구분이다
        MsgStat& st = m_stats[key];
        if (st.count == 0) {
            st.message = r.message;
            st.type = r.type;
        }
        st.count++;
        st.sumDur += r.dur;
        if (r.dur > st.maxDur) st.maxDur = r.dur;
        bool over = IsOver(r);
        if (over) st.over++;

        uint64_t endQpc = r.qpc + r.dur;
        if (r.flags & MQM_F_UNFINISHED) {
            // 끝나지 않은 일: 그동안 큐에 들어온 것은 그만큼 기다린 셈이다. 밀린 구간으로 잡히게 적어 둔다.
            m_unfinishedEnd = endQpc;
            if (endQpc > m_tot.lastQpc) m_tot.lastQpc = endQpc;  // 관찰한 구간은 이 일이 이어진 데까지다
            Bucket* b = BucketAt(BucketIndex(endQpc));
            const double ms = TicksToMs(r.dur);
            const uint32_t waitMs = ms >= 4000000000.0 ? 4000000000u : (uint32_t)ms;
            if (b && waitMs > b->maxWaitMs) b->maxWaitMs = waitMs;
        }
        const uint64_t wkey = WinKey(r.type, r.message);
        uint64_t durUs64 = (uint64_t)((double)r.dur * 1000000.0 / (double)m_freq);
        const uint32_t durUs = durUs64 > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)durUs64;
        if (r.type == MQM_REC_MSG) {
            m_tot.msgCount++;
            st.sumWait += r.waitMs;
            if (r.waitMs > st.maxWait) st.maxWait = r.waitMs;
            if (r.waitMs > m_tot.maxWaitMs) m_tot.maxWaitMs = r.waitMs;
            if (r.dur > m_tot.maxDur) m_tot.maxDur = r.dur;
            const bool queued = IsQueuedPost(r.message);
            Bucket* b = BucketAt(BucketIndex(endQpc));
            if (b) {
                if (r.waitMs > b->maxWaitMs) b->maxWaitMs = r.waitMs;
                if (durUs > b->maxDurUs) b->maxDurUs = durUs;
                b->dequeued++;
            }
            // 꺼낸 수는 꺼낸 시각의 칸에 센다 (들어온 수와 견주는 값이라 처리가 끝난 시각이 아니다).
            b = BucketAt(BucketIndex(r.qpc));
            if (b && queued) b->dqPosted++;
            AddSpan(r.qpc, r.dur, F_BUSY);
            if (r.dur >= m_thrDurTicks) AddSpan(r.qpc, r.dur, F_SLOW);

            // posted 큐는 들어온 순서대로 나간다. 그러므로 이 메시지가 기다리는 동안 꺼내진 메시지 수가
            // 곧 이 메시지를 보낸 시점의 큐 깊이다. 모든 메시지가 프로브 역할을 하는 셈이라, 큐가 밀려
            // 프로브가 돌아오지 못할 때도 깊이를 알 수 있다. MSG.time은 약 16ms 단위이므로 그만큼 빼서
            // 실제보다 크게 나오지 않게 한다.
            if (queued) {
                uint64_t postQpc = PostQpc(r);
                // 보낸 뒤 꺼낼 때까지 걸친 1초 창마다 "그 창이 끝나는 순간 큐에 있었다"고 센다.
                if (postQpc >= m_baseQpc) {
                    uint64_t wp = BucketIndex(postQpc) / kWinBuckets, wd = BucketIndex(r.qpc) / kWinBuckets;
                    if (wd - wp > kWinCap) wp = wd - kWinCap;
                    for (uint64_t w = wp; w < wd; w++) {
                        Win* wn = WinAt(w);
                        if (wn) (*wn)[wkey].queued++;
                    }
                }
                size_t ahead = (size_t)(m_dqTimes.end() - std::upper_bound(m_dqTimes.begin(), m_dqTimes.end(), postQpc));
                SetDepth(postQpc, ahead > 0x7FFFFFFFu ? 0x7FFFFFFF : (int32_t)ahead);
                m_dqTimes.push_back(r.qpc);
                if (m_dqTimes.size() > kDqTimesCap) m_dqTimes.pop_front();
            }
        } else if (r.type == MQM_REC_SENT) {
            m_tot.sentCount++;
            // 다른 메시지 처리 도중에 끼어든 것은 그 메시지의 처리 시간에 이미 들어 있다.
            if (!(r.flags & MQM_F_INHANDLER)) AddSpan(r.qpc, r.dur, F_SENT);
        } else {
            m_tot.gapCount++;
            // 펌프 호출 안에서 막혀 있던 시간은 Sent 메시지 처리와 같은 것이다 (Sent 측정을 끄면 이쪽으로 잡힌다).
            AddSpan(r.qpc, r.dur, (r.flags & MQM_F_INPUMP) ? F_SENT : F_GAP);
        }
        // 1초 창의 메시지별 몫
        {
            Win* wn = WinAt(BucketIndex(endQpc) / kWinBuckets);
            if (wn) {
                WinItem& wi = (*wn)[wkey];
                wi.count++;
                if (r.dur >= m_thrDurTicks) wi.over++;
                if (durUs > wi.maxUs) wi.maxUs = durUs;
            }
            if (!(r.type == MQM_REC_SENT && (r.flags & MQM_F_INHANDLER))) AddWinSpan(wkey, r.qpc, r.dur);
        }
        // 스레드 시간표에 그릴 만큼 긴 것
        if (r.dur >= (uint64_t)m_freq / 1000) {
            WorkSpan sp;
            sp.qpc = r.qpc;
            sp.dur = r.dur;
            sp.message = r.message;
            sp.type = r.type;
            sp.depth = r.depth;
            sp.flags = r.flags;
            sp.waitMs = r.type == MQM_REC_MSG ? r.waitMs : 0;
            m_spans.push_back(sp);
            if (m_spans.size() > kSpanCap) m_spans.pop_front();
        }
        // 펌프 밖 시간은 정상적인 유휴 작업일 수 있어 임계 초과로 세지 않는다. 펌프 안 지연은 Sent 처리와 같은 것이므로 센다.
        if (over && (r.type != MQM_REC_GAP || (r.flags & MQM_F_INPUMP))) {
            m_tot.overCount++;
            if (!m_trigPending) {
                m_trigPending = true;
                m_trigQpc = endQpc;
            }
        }
        break;
    }
    case MQM_REC_POST: {
        m_tot.postCount++;
        PostKey k;
        k.message = r.message;
        k.tid = r.tid;
        k.c0 = r.dur;
        k.c1 = r.c1;
        k.c2 = r.c2;
        PostStat& ps = m_posts[k];
        if (ps.count == 0) {
            ps.message = r.message;
            ps.tid = r.tid;
            ps.c0 = r.dur;
            ps.c1 = r.c1;
            ps.c2 = r.c2;
        }
        ps.count++;
        if (r.flags & MQM_F_POSTFAILED) { ps.fail++; m_tot.postFail++; }
        else if (!m_cntNative) {
            PushPostCount(r.qpc, r.qpc, r.message, 1);  // 카운터 표가 없던 때의 기록
        }
        if (r.flags & MQM_F_QUOTA) { ps.quota++; m_tot.postQuota++; }
        if (r.flags & MQM_F_POSTFAILED) {
            Bucket* b = BucketAt(BucketIndex(r.qpc));
            if (b) b->postFail++;
        }
        break;
    }
    case MQM_REC_PROBE: {
        m_tot.probeCount++;
        int32_t depth = r.wParam > 0x7FFFFFFFull ? 0x7FFFFFFF : (int32_t)r.wParam;
        m_tot.lastProbeDelay = r.dur;
        SetDepth(r.qpc, depth);
        // 프로브도 큐를 거쳐 온 메시지다. 그 지연이 곧 "지금 post하면 얼마나 기다리는가"이므로 대기 시간에 넣는다.
        // 다른 메시지가 없어도 느린 처리 뒤에 밀린 것이 드러난다.
        {
            double ms = TicksToMs(r.dur);
            uint32_t waitMs = ms > 4.0e9 ? 0xFFFFFFFFu : (uint32_t)ms;
            Bucket* b = BucketAt(BucketIndex(r.qpc + r.dur));
            if (b && waitMs > b->maxWaitMs) b->maxWaitMs = waitMs;
        }
        break;
    }
    default:
        break;
    }
}

uint64_t Analyzer::PostQpc(const MqmRecord& r) const
{
    uint32_t wait = r.waitMs > kTimeSlackMs ? r.waitMs - kTimeSlackMs : 0;
    uint64_t back = (uint64_t)wait * (uint64_t)m_freq / 1000;
    return r.qpc > back ? r.qpc - back : 0;
}

// posted 큐는 들어온 순서대로 나가므로, 가장 최근에 꺼낸 메시지를 보낸 시각까지는 그때 큐에 있던
// 메시지가 모두 이미 꺼내져 기록에 있다. 그 시각이 알 수 있는 가장 최근 시각이다.
bool Analyzer::FindFrontier(uint64_t& frontier) const
{
    for (size_t i = 0; i < m_histCount; i++) {
        size_t pos = (m_histHead + m_histCap - 1 - i) % m_histCap;
        const MqmRecord& r = m_hist[pos];
        if (r.type == MQM_REC_MSG && IsQueuedPost(r.message)) {
            frontier = PostQpc(r);
            return true;
        }
        if (r.type == MQM_REC_PROBE) {
            // 프로브도 큐를 거쳐 온 메시지다 (qpc = 보낸 시각). 큐가 비어 한가할 때는 프로브가 기준 시각을 끌고 간다.
            frontier = r.qpc;
            return true;
        }
    }
    return false;
}

// frontier보다 나중에 post된 수 (메시지 ID별). 그 시각에 걸친 구간은 걸친 만큼만 센다.
void Analyzer::LiveCounts(bool found, uint64_t frontier, std::map<uint32_t, double>& live) const
{
    for (size_t i = m_postCnts.size(); i-- > 0;) {
        const PostCnt& c = m_postCnts[i];
        if (found && c.qpc1 <= frontier) break;  // 시간순이므로 더 볼 필요가 없다
        double w = 1.0;
        if (found && c.qpc0 < frontier) w = (double)(c.qpc1 - frontier) / (double)(c.qpc1 - c.qpc0);
        live[c.message] += (double)c.count * w;
    }
}

bool Analyzer::GetLiveQueue(int64_t& total, bool& exact)
{
    AutoLock lk(m_lock);
    total = 0;
    exact = false;
    if (m_cntStartQpc == 0) return false;
    uint64_t frontier = 0;
    bool found = FindFrontier(frontier);
    exact = found && frontier >= m_cntStartQpc;
    std::map<uint32_t, double> live;
    LiveCounts(found, frontier, live);
    for (std::map<uint32_t, double>::const_iterator it = live.begin(); it != live.end(); ++it)
        total += (int64_t)(it->second + 0.5);
    return true;
}

void Analyzer::GetQueueSnapshot(uint64_t atQpc, QueueSnapshot& out)
{
    AutoLock lk(m_lock);
    out.atQpc = 0;
    out.total = 0;
    out.liveKnown = m_cntStartQpc != 0;
    out.liveExact = false;
    out.liveTotal = 0;
    out.items.clear();

    std::map<uint32_t, QueueItem> agg;

    uint64_t frontier = 0;
    bool found = FindFrontier(frontier);
    if (found) {
        uint64_t at = (atQpc == 0 || atQpc > frontier) ? frontier : atQpc;
        out.atQpc = at;
        // 기준 시각보다 늦게 꺼냈고 그 전에 보낸 메시지가 그때 큐에 있던 것이다.
        for (size_t i = 0; i < m_histCount; i++) {
            size_t pos = (m_histHead + m_histCap - 1 - i) % m_histCap;
            const MqmRecord& r = m_hist[pos];
            if (r.type != MQM_REC_MSG) continue;
            if (r.qpc <= at) break;  // 꺼낸 순서대로 기록되므로 더 볼 필요가 없다
            if (!IsQueuedPost(r.message)) continue;
            uint64_t posted = PostQpc(r);
            if (posted > at) continue;
            QueueItem& q = agg[r.message];
            if (q.count == 0) {
                q.message = r.message;
                q.oldestPostQpc = posted;
                q.liveCount = 0;
            }
            q.count++;
            if (posted < q.oldestPostQpc) q.oldestPostQpc = posted;
            out.total++;
        }
    }

    // 지금 큐에 있는 것: 가장 최근에 꺼낸 메시지를 보낸 시각(frontier)보다 나중에 post된 것.
    // 그 시각에 걸친 구간은 걸친 만큼만 센다.
    if (out.liveKnown) {
        out.liveExact = found && frontier >= m_cntStartQpc;
        std::map<uint32_t, double> live;
        LiveCounts(found, frontier, live);
        for (std::map<uint32_t, double>::const_iterator it = live.begin(); it != live.end(); ++it) {
            int64_t n = (int64_t)(it->second + 0.5);
            if (n <= 0) continue;
            QueueItem& q = agg[it->first];
            if (q.count == 0) {
                q.message = it->first;
                q.oldestPostQpc = 0;
            }
            q.liveCount = n;
            out.liveTotal += n;
        }
    }

    out.items.reserve(agg.size());
    for (std::map<uint32_t, QueueItem>::const_iterator it = agg.begin(); it != agg.end(); ++it)
        out.items.push_back(it->second);
    const bool byLive = out.liveKnown && atQpc == 0;  // 과거 시각을 골랐으면 그 시각의 건수순
    std::sort(out.items.begin(), out.items.end(), [byLive](const QueueItem& a, const QueueItem& b) {
        if (byLive && a.liveCount != b.liveCount) return a.liveCount > b.liveCount;
        if (a.count != b.count) return a.count > b.count;
        if (a.liveCount != b.liveCount) return a.liveCount > b.liveCount;
        return a.message < b.message;
    });
}

void Analyzer::PushPostCount(uint64_t qpc0, uint64_t qpc1, uint32_t message, uint32_t count)
{
    if (count == 0) return;
    if (m_cntStartQpc == 0) m_cntStartQpc = qpc0 ? qpc0 : 1;
    PostCnt c;
    c.qpc0 = qpc0;
    c.qpc1 = qpc1 < qpc0 ? qpc0 : qpc1;
    c.message = message;
    c.count = count;
    m_postCnts.push_back(c);
    if (m_postCnts.size() > kPostCntCap) m_postCnts.pop_front();
    // 시계열과 1초 창의 "들어온 수"
    if (c.qpc1 >= m_baseQpc) {
        uint64_t bi = BucketIndex(c.qpc1);
        Bucket* b = BucketAt(bi);
        if (b) b->posted += count;
        Win* wn = WinAt(bi / kWinBuckets);
        if (wn) (*wn)[WinKey(MQM_REC_MSG, message)].posted += count;
    }
}

void Analyzer::BeginPostCounts(uint64_t startQpc)
{
    AutoLock lk(m_lock);
    m_cntNative = true;
    m_postCnts.clear();
    m_cntStartQpc = startQpc ? startQpc : 1;
}

void Analyzer::AddPostCount(uint64_t qpc0, uint64_t qpc1, uint32_t message, uint32_t count)
{
    AutoLock lk(m_lock);
    PushPostCount(qpc0, qpc1, message, count);
}

void Analyzer::GetPostCountRecords(uint64_t qpcFrom, uint64_t qpcTo, std::vector<MqmRecord>& out)
{
    AutoLock lk(m_lock);
    if (!m_cntNative) return;  // POST 레코드로 채운 것은 그 레코드가 이미 기록에 있다
    for (size_t i = 0; i < m_postCnts.size(); i++) {
        const PostCnt& c = m_postCnts[i];
        if (c.qpc1 < qpcFrom) continue;
        if (c.qpc0 > qpcTo) break;
        MqmRecord r;
        memset(&r, 0, sizeof(r));
        r.type = MQM_REC_POSTCNT;
        r.qpc = c.qpc0;
        r.dur = c.qpc1 - c.qpc0;
        r.message = c.message;
        r.wParam = c.count;
        out.push_back(r);
    }
}

void Analyzer::GetStack(uint64_t c0, uint64_t c1, uint64_t c2, std::vector<uint64_t>& out)
{
    out.clear();
    if (c0) out.push_back(c0);
    if (c1) out.push_back(c1);
    if (c2) out.push_back(c2);
    if (!c2) return;
    AutoLock lk(m_lock);
    std::map<uint64_t, std::vector<uint64_t> >::const_iterator it = m_stacks.find(MqmStackKey(c0, c1, c2));
    if (it == m_stacks.end()) return;
    for (size_t i = 0; i < it->second.size() && it->second[i] != 0; i++) out.push_back(it->second[i]);
}

void Analyzer::GetStackRecords(uint64_t qpc, std::vector<MqmRecord>& out)
{
    AutoLock lk(m_lock);
    for (std::map<uint64_t, std::vector<uint64_t> >::const_iterator it = m_stacks.begin(); it != m_stacks.end(); ++it) {
        const std::vector<uint64_t>& v = it->second;
        for (size_t base = 0; base + MQM_STACK_PER_REC <= v.size(); base += MQM_STACK_PER_REC) {
            if (v[base] == 0) break;
            MqmRecord r;
            memset(&r, 0, sizeof(r));
            r.type = MQM_REC_STACK;
            r.qpc = qpc;
            r.dur = it->first;
            r.depth = (uint16_t)(base / MQM_STACK_PER_REC);
            MqmStackPut(&r, &v[base]);
            out.push_back(r);
        }
    }
}

// 잠금을 잡은 상태에서 호출한다.
void Analyzer::PushSample(const StackSample& s)
{
    m_samples.push_back(s);
    m_samples.back().seq = ++m_sampleSeq;
    if (m_samples.size() > kSampleCap) m_samples.pop_front();
}

size_t Analyzer::SampleLower(uint64_t qpc) const
{
    size_t lo = 0, hi = m_samples.size();
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (m_samples[mid].qpc < qpc) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

void Analyzer::AddSample(uint64_t qpc, uint64_t startQpc, const std::vector<uint64_t>& frames)
{
    if (frames.empty()) return;
    AutoLock lk(m_lock);
    StackSample s;
    s.qpc = qpc;
    s.startQpc = startQpc;
    s.frames = frames;
    PushSample(s);
}

void Analyzer::AddSample(const StackSample& s)
{
    if (s.frames.empty()) return;
    AutoLock lk(m_lock);
    PushSample(s);
}

void Analyzer::AddCpu(uint64_t qpc0, uint64_t qpc1, uint32_t cpuUs)
{
    if (qpc1 <= qpc0 || qpc1 < m_baseQpc) return;
    AutoLock lk(m_lock);
    // 간격이 칸(100ms)보다 훨씬 짧으므로 끝 시각의 칸에 통째로 넣는다.
    Bucket* b = BucketAt(BucketIndex(qpc1));
    if (!b) return;
    uint64_t spanUs = (qpc1 - qpc0) * 1000000ull / (uint64_t)m_freq;
    if (cpuUs > spanUs) cpuUs = (uint32_t)spanUs;
    b->cpuUs += cpuUs;
    b->cpuSpanUs += (uint32_t)spanUs;
}

void Analyzer::GetCpuRecords(uint64_t qpcFrom, uint64_t qpcTo, std::vector<MqmRecord>& out)
{
    AutoLock lk(m_lock);
    if (!m_bucketAny || qpcTo < m_baseQpc) return;
    if (qpcFrom < m_baseQpc) qpcFrom = m_baseQpc;
    uint64_t b0 = BucketIndex(qpcFrom), b1 = BucketIndex(qpcTo);
    if (b0 < m_bucketFirst) b0 = m_bucketFirst;
    if (b1 > m_bucketLast) b1 = m_bucketLast;
    b0 -= b0 % MQM_CPU_PER_REC;
    for (uint64_t base = b0; base <= b1; base += MQM_CPU_PER_REC) {
        uint32_t us[MQM_CPU_PER_REC];
        uint32_t mask = 0;
        for (int k = 0; k < MQM_CPU_PER_REC; k++) {
            us[k] = 0;
            uint64_t idx = base + (uint64_t)k;
            if (idx < m_bucketFirst || idx > m_bucketLast) continue;
            const Bucket& b = m_buckets[idx % kBucketCap];
            if (b.cpuSpanUs < kBucketMs * 500) continue;  // 절반도 재지 못한 칸은 뺀다
            // 잰 시간이 칸과 조금 어긋나므로 칸 길이에 맞춰 환산한다.
            uint64_t v = (uint64_t)b.cpuUs * (kBucketMs * 1000) / b.cpuSpanUs;
            us[k] = v > kBucketMs * 1000 ? kBucketMs * 1000 : (uint32_t)v;
            mask |= 1u << k;
        }
        if (!mask) continue;
        MqmRecord r;
        memset(&r, 0, sizeof(r));
        r.type = MQM_REC_CPU;
        r.qpc = BucketQpc(base);
        r.flags = mask;
        memcpy(MqmPayload(&r), us, sizeof(us));
        out.push_back(r);
    }
}

uint64_t Analyzer::SampleSeq()
{
    AutoLock lk(m_lock);
    return m_sampleSeq;
}

uint64_t Analyzer::SampleClearSeq()
{
    AutoLock lk(m_lock);
    return m_sampleClearSeq;
}

void Analyzer::GetSamplesAfter(uint64_t afterSeq, std::vector<StackSample>& out)
{
    AutoLock lk(m_lock);
    out.clear();
    if (m_samples.empty() || afterSeq >= m_sampleSeq) return;
    uint64_t first = m_samples.front().seq;
    size_t i = afterSeq + 1 > first ? (size_t)(afterSeq + 1 - first) : 0;
    for (; i < m_samples.size(); i++) out.push_back(m_samples[i]);
}

void Analyzer::GetSamplesIn(uint64_t qpcFrom, uint64_t qpcTo, std::vector<StackSample>& out)
{
    AutoLock lk(m_lock);
    out.clear();
    for (size_t i = SampleLower(qpcFrom); i < m_samples.size() && m_samples[i].qpc <= qpcTo; i++)
        out.push_back(m_samples[i]);
}

bool Analyzer::UnfinishedBucket(uint64_t& bucket)
{
    AutoLock lk(m_lock);
    if (!m_unfinishedEnd) return false;
    bucket = BucketIndex(m_unfinishedEnd);
    return true;
}

bool Analyzer::GetLastSample(StackSample& out)
{
    AutoLock lk(m_lock);
    if (m_samples.empty()) return false;
    out = m_samples.back();
    return true;
}

size_t Analyzer::CountSamplesIn(uint64_t qpcFrom, uint64_t qpcTo)
{
    AutoLock lk(m_lock);
    if (m_samples.empty() || qpcTo < qpcFrom) return 0;
    size_t a = SampleLower(qpcFrom), b = SampleLower(qpcTo + 1);
    return b > a ? b - a : 0;
}

bool Analyzer::GetSample(uint64_t seq, StackSample& out)
{
    AutoLock lk(m_lock);
    if (m_samples.empty() || seq < m_samples.front().seq || seq > m_sampleSeq) return false;
    out = m_samples[(size_t)(seq - m_samples.front().seq)];
    return true;
}

void Analyzer::GetSampleRecords(uint64_t qpcFrom, uint64_t qpcTo, std::vector<MqmRecord>& out)
{
    AutoLock lk(m_lock);
    for (size_t i = SampleLower(qpcFrom); i < m_samples.size() && m_samples[i].qpc <= qpcTo; i++) {
        const StackSample& s = m_samples[i];
        size_t total = s.frames.size();
        if (total > MQM_SAMPLE_MAX_FRAMES) total = MQM_SAMPLE_MAX_FRAMES;
        for (size_t base = 0; base < total; base += MQM_STACK_PER_REC) {
            uint64_t f[MQM_STACK_PER_REC];
            for (size_t k = 0; k < MQM_STACK_PER_REC; k++) f[k] = base + k < total ? s.frames[base + k] : 0;
            MqmRecord r;
            memset(&r, 0, sizeof(r));
            r.type = MQM_REC_SAMPLE;
            r.qpc = s.qpc;
            r.dur = s.startQpc;
            r.depth = (uint16_t)(base / MQM_STACK_PER_REC);
            r.flags = (uint32_t)total;
            MqmStackPut(&r, f);
            out.push_back(r);
        }
        // 덧붙임: 멈춘 방식, 대기 사슬, 막고 있던 스레드의 스택
        if (s.spanUs || s.flags) {
            MqmRecord r;
            memset(&r, 0, sizeof(r));
            r.type = MQM_REC_SAMPLEINFO;
            r.qpc = s.qpc;
            r.wParam = s.spanUs;
            r.lParam = s.cpuUs;
            r.flags = s.flags;
            out.push_back(r);
        }
        for (size_t k = 0; k < s.chain.size() && k < 16; k++) {
            const WaitNode& n = s.chain[k];
            MqmRecord r;
            memset(&r, 0, sizeof(r));
            r.type = MQM_REC_WAITNODE;
            r.qpc = s.qpc;
            r.depth = (uint16_t)k;
            r.hwnd = n.pid;
            r.tid = n.tid;
            r.message = (uint32_t)n.type | ((uint32_t)n.status << 8);
            wchar_t name[MQM_WAITNODE_NAME];
            memset(name, 0, sizeof(name));
            for (size_t c = 0; c < MQM_WAITNODE_NAME && c < n.name.size(); c++) name[c] = n.name[c];
            memcpy(MqmPayload(&r), name, sizeof(name));
            out.push_back(r);
        }
        size_t ototal = s.ownerFrames.size();
        if (ototal > MQM_SAMPLE_MAX_FRAMES) ototal = MQM_SAMPLE_MAX_FRAMES;
        for (size_t base = 0; base < ototal; base += MQM_STACK_PER_REC) {
            uint64_t f[MQM_STACK_PER_REC];
            for (size_t k = 0; k < MQM_STACK_PER_REC; k++) f[k] = base + k < ototal ? s.ownerFrames[base + k] : 0;
            MqmRecord r;
            memset(&r, 0, sizeof(r));
            r.type = MQM_REC_OWNERSTACK;
            r.qpc = s.qpc;
            r.dur = s.ownerTid;
            r.depth = (uint16_t)(base / MQM_STACK_PER_REC);
            r.flags = (uint32_t)ototal;
            MqmStackPut(&r, f);
            out.push_back(r);
        }
    }
}

void Analyzer::SetDepth(uint64_t qpc, int32_t depth)
{
    if (depth > m_tot.maxDepth) m_tot.maxDepth = depth;
    if (qpc >= m_tot.lastDepthQpc) {
        m_tot.lastDepthQpc = qpc;
        m_tot.lastDepth = depth;
    }
    if (qpc < m_baseQpc) return;  // 연결하기 전에 보낸 메시지
    Bucket* b = BucketAt(BucketIndex(qpc));
    if (b && depth > b->depth) b->depth = depth;
}

void Analyzer::NoteDepth(uint64_t qpc, int32_t depth)
{
    AutoLock lock(m_lock);
    SetDepth(qpc, depth);
}

void Analyzer::Add(const MqmRecord* recs, size_t n, uint64_t lost)
{
    AutoLock lk(m_lock);
    m_tot.lost += lost;
    for (size_t i = 0; i < n; i++) AddOne(recs[i]);
}

void Analyzer::Tick(uint64_t nowQpc)
{
    AutoLock lk(m_lock);
    BucketAt(BucketIndex(nowQpc));
}

void Analyzer::GetStats(std::vector<MsgStat>& out)
{
    AutoLock lk(m_lock);
    out.clear();
    out.reserve(m_stats.size());
    for (std::map<uint64_t, MsgStat>::iterator it = m_stats.begin(); it != m_stats.end(); ++it)
        out.push_back(it->second);
}

void Analyzer::GetPostStats(std::vector<PostStat>& out)
{
    AutoLock lk(m_lock);
    out.clear();
    out.reserve(m_posts.size());
    for (std::map<PostKey, PostStat>::iterator it = m_posts.begin(); it != m_posts.end(); ++it)
        out.push_back(it->second);
}

Totals Analyzer::GetTotals()
{
    AutoLock lk(m_lock);
    return m_tot;
}

void Analyzer::GetSeries(size_t n, std::vector<Bucket>& out, uint64_t& firstIndex)
{
    AutoLock lk(m_lock);
    out.clear();
    firstIndex = 0;
    if (!m_bucketAny || n == 0) return;
    uint64_t have = m_bucketLast - m_bucketFirst + 1;
    if (n > have) n = (size_t)have;
    firstIndex = m_bucketLast - n + 1;
    out.resize(n);
    for (size_t i = 0; i < n; i++) out[i] = m_buckets[(firstIndex + i) % kBucketCap];
}

bool Analyzer::GetFrontier(uint64_t& qpc, bool& counting)
{
    AutoLock lk(m_lock);
    counting = m_cntStartQpc != 0;
    qpc = 0;
    return FindFrontier(qpc);
}

namespace {
void PutEntry(std::vector<WinEntry>& out, uint64_t key, uint32_t count, uint32_t over, uint32_t maxUs, uint64_t us,
              uint32_t queued, uint32_t posted)
{
    WinEntry e;
    e.key = key;
    e.count = count;
    e.over = over;
    e.maxUs = maxUs;
    e.us = us;
    e.queued = queued;
    e.posted = posted;
    e.peakPosted = posted;
    out.push_back(e);
}
}  // namespace

void Analyzer::GetWindows(size_t n, std::vector<std::vector<WinEntry> >& out, uint64_t& firstWin)
{
    AutoLock lk(m_lock);
    out.clear();
    firstWin = 0;
    if (!m_winAny || !m_bucketAny || n == 0) return;
    // 시계열과 같은 끝에 맞춘다 (레코드가 없어도 Tick이 시계열을 전진시킨다).
    uint64_t last = m_bucketLast / kWinBuckets;
    if (last < m_winLast) last = m_winLast;
    uint64_t have = last - m_winFirst + 1;
    if (n > have) n = (size_t)have;
    firstWin = last - n + 1;
    out.resize(n);

    // 아직 꺼내지 않은 메시지: 가장 최근에 꺼낸 메시지를 보낸 시각(frontier) 뒤에 들어온 것. 창마다 그때까지 들어온 수를 더한다.
    std::vector<std::map<uint32_t, double> > live;
    uint64_t frontier = 0;
    bool found = FindFrontier(frontier);
    uint64_t liveFrom = last + 1;
    if (m_cntStartQpc != 0) {
        live.resize(n);
        liveFrom = found ? BucketIndex(frontier) / kWinBuckets : firstWin;
        if (liveFrom < firstWin) liveFrom = firstWin;
        for (size_t i = m_postCnts.size(); i-- > 0;) {
            const PostCnt& c = m_postCnts[i];
            if (found && c.qpc1 <= frontier) break;
            double w = 1.0;
            if (found && c.qpc0 < frontier) w = (double)(c.qpc1 - frontier) / (double)(c.qpc1 - c.qpc0);
            uint64_t win = BucketIndex(c.qpc1) / kWinBuckets;
            if (win < liveFrom) win = liveFrom;
            if (win > last) win = last;
            live[(size_t)(win - firstWin)][c.message] += (double)c.count * w;
        }
        // 누적: 창이 끝나는 순간까지 들어온 수
        for (size_t i = 1; i < n; i++) {
            for (std::map<uint32_t, double>::const_iterator it = live[i - 1].begin(); it != live[i - 1].end(); ++it)
                live[i][it->first] += it->second;
        }
    }

    for (size_t i = 0; i < n; i++) {
        uint64_t w = firstWin + i;
        std::vector<WinEntry>& dst = out[i];
        std::map<uint32_t, double>* lv = live.empty() ? NULL : &live[i];
        if (w <= m_winLast && w >= m_winFirst) {
            const Win& src = m_wins[w % kWinCap];
            dst.reserve(src.size());
            for (Win::const_iterator it = src.begin(); it != src.end(); ++it) {
                const WinItem& v = it->second;
                uint32_t queued = v.queued;
                if (lv && (it->first >> 32) == MQM_REC_MSG) {
                    std::map<uint32_t, double>::iterator f = lv->find((uint32_t)it->first);
                    if (f != lv->end()) {
                        queued += (uint32_t)(f->second + 0.5);
                        f->second = -1.0;  // 넣었다는 표시
                    }
                }
                PutEntry(dst, it->first, v.count, v.over, v.maxUs, v.us, queued, v.posted);
            }
        }
        if (lv) {
            for (std::map<uint32_t, double>::const_iterator it = lv->begin(); it != lv->end(); ++it) {
                if (it->second < 0.5) continue;
                PutEntry(dst, WinKey(MQM_REC_MSG, it->first), 0, 0, 0, 0, (uint32_t)(it->second + 0.5), 0);
            }
        }
    }
}

void Analyzer::GetWindowTotals(uint64_t win0, uint64_t win1, std::vector<WinEntry>& out)
{
    AutoLock lk(m_lock);
    out.clear();
    if (!m_winAny) return;
    if (win0 < m_winFirst) win0 = m_winFirst;
    if (win1 > m_winLast + 1) win1 = m_winLast + 1;
    std::map<uint64_t, WinEntry> agg;
    for (uint64_t w = win0; w < win1; w++) {
        const Win& src = m_wins[w % kWinCap];
        for (Win::const_iterator it = src.begin(); it != src.end(); ++it) {
            const WinItem& v = it->second;
            std::map<uint64_t, WinEntry>::iterator f = agg.find(it->first);
            if (f == agg.end()) {
                WinEntry e;
                memset(&e, 0, sizeof(e));
                e.key = it->first;
                f = agg.insert(std::make_pair(it->first, e)).first;
            }
            WinEntry& e = f->second;
            e.count += v.count;
            e.over += v.over;
            if (v.maxUs > e.maxUs) e.maxUs = v.maxUs;
            e.us += v.us;
            if (v.queued > e.queued) e.queued = v.queued;
            e.posted += v.posted;
            if (v.posted > e.peakPosted) e.peakPosted = v.posted;
        }
    }
    out.reserve(agg.size());
    for (std::map<uint64_t, WinEntry>::const_iterator it = agg.begin(); it != agg.end(); ++it) out.push_back(it->second);
}

void Analyzer::GetSpans(uint64_t qpcFrom, uint64_t qpcTo, std::vector<WorkSpan>& out)
{
    AutoLock lk(m_lock);
    out.clear();
    // 끝난 시각 순서로 들어 있다. qpcFrom 뒤에 끝난 첫 항목부터 본다.
    size_t lo = 0, hi = m_spans.size();
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (m_spans[mid].qpc + m_spans[mid].dur < qpcFrom) lo = mid + 1;
        else hi = mid;
    }
    for (size_t i = lo; i < m_spans.size(); i++) {
        const WorkSpan& sp = m_spans[i];
        if (sp.qpc <= qpcTo) out.push_back(sp);
        // 펌프가 직접 돌린 일은 겹치지 않고 차례로 끝나므로, 그런 것이 범위 뒤에서 시작했으면 더 볼 것이 없다.
        else if (sp.depth == 0 && !(sp.flags & MQM_F_INHANDLER)) break;
    }
}

bool Analyzer::Match(const MqmRecord& r, const LogFilter& f) const
{
    if (!(f.typeMask & (1u << r.type))) return false;
    if (f.byMessage && r.message != f.message) return false;
    if (f.onlyOver && !IsOver(r)) return false;
    if (f.minWaitMs && (r.type != MQM_REC_MSG || r.waitMs < f.minWaitMs)) return false;
    if (f.minDurMs > 0) {
        if (r.type == MQM_REC_POST) return false;
        if (TicksToMs(r.dur) < f.minDurMs) return false;
    }
    return true;
}

void Analyzer::CopyHistory(std::vector<MqmRecord>& out, const LogFilter& f, size_t maxRows)
{
    AutoLock lk(m_lock);
    out.clear();
    if (m_histCount == 0 || maxRows == 0) return;
    // 최신 것부터 거꾸로 모은 뒤 뒤집는다.
    for (size_t i = 0; i < m_histCount && out.size() < maxRows; i++) {
        size_t pos = (m_histHead + m_histCap - 1 - i) % m_histCap;
        const MqmRecord& r = m_hist[pos];
        if (Match(r, f)) out.push_back(r);
    }
    std::reverse(out.begin(), out.end());
}

void Analyzer::CopyRange(uint64_t qpcFrom, uint64_t qpcTo, std::vector<MqmRecord>& out)
{
    AutoLock lk(m_lock);
    out.clear();
    for (size_t i = 0; i < m_histCount; i++) {
        size_t pos = (m_histHead + m_histCap - m_histCount + i) % m_histCap;
        const MqmRecord& r = m_hist[pos];
        if (r.qpc >= qpcFrom && r.qpc <= qpcTo) out.push_back(r);
    }
}

void Analyzer::CopyAll(std::vector<MqmRecord>& out)
{
    AutoLock lk(m_lock);
    out.clear();
    out.reserve(m_histCount);
    for (size_t i = 0; i < m_histCount; i++) {
        size_t pos = (m_histHead + m_histCap - m_histCount + i) % m_histCap;
        out.push_back(m_hist[pos]);
    }
}

bool Analyzer::TakeTrigger(uint64_t& qpc)
{
    AutoLock lk(m_lock);
    if (!m_trigPending) return false;
    m_trigPending = false;
    qpc = m_trigQpc;
    return true;
}

double Analyzer::RelSec(uint64_t qpc) const
{
    if (qpc <= m_baseQpc) return 0.0;
    return (double)(qpc - m_baseQpc) / (double)m_freq;
}

std::wstring Analyzer::WallTime(uint64_t qpc) const
{
    if (m_baseWall == 0) return Fmt(L"%.3f", RelSec(qpc));
    // FILETIME은 100ns 단위
    uint64_t ft = m_baseWall + (uint64_t)(RelSec(qpc) * 10000000.0);
    FILETIME utc, local;
    utc.dwLowDateTime = (DWORD)(ft & 0xFFFFFFFFu);
    utc.dwHighDateTime = (DWORD)(ft >> 32);
    SYSTEMTIME st;
    if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &st))
        return Fmt(L"%.3f", RelSec(qpc));
    return Fmt(L"%02u:%02u:%02u.%03u", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

}  // namespace mqm
