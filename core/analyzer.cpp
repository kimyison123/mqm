#include "analyzer.h"
#include <string.h>
#include <algorithm>

namespace mqm {

namespace {
const size_t kBucketCap = 36000;  // 100ms x 36000 = 1시간
enum { F_BUSY = 0, F_SENT = 1, F_GAP = 2 };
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
      m_sampleSeq(0), m_sampleClearSeq(0), m_pendTotal(0), m_cntStartQpc(0), m_cntNative(false), m_lastPostRecQpc(0), m_histCap(0), m_histHead(0), m_histCount(0), m_bucketFirst(0), m_bucketLast(0), m_bucketAny(false),
      m_trigPending(false), m_trigQpc(0)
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
    m_lastPostRecQpc = 0;
    m_stacks.clear();
    m_samples.clear();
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
        else if (field == F_SENT) bk->sentUs += us;
        else bk->gapUs += us;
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
        if (r.type == MQM_REC_MSG) {
            m_tot.msgCount++;
            st.sumWait += r.waitMs;
            if (r.waitMs > st.maxWait) st.maxWait = r.waitMs;
            if (r.waitMs > m_tot.maxWaitMs) m_tot.maxWaitMs = r.waitMs;
            if (r.dur > m_tot.maxDur) m_tot.maxDur = r.dur;
            Bucket* b = BucketAt(BucketIndex(endQpc));
            if (b) {
                if (r.waitMs > b->maxWaitMs) b->maxWaitMs = r.waitMs;
                uint64_t us = (uint64_t)((double)r.dur * 1000000.0 / (double)m_freq);
                if (us > 0xFFFFFFFFull) us = 0xFFFFFFFFull;
                if ((uint32_t)us > b->maxDurUs) b->maxDurUs = (uint32_t)us;
                b->dequeued++;
            }
            AddSpan(r.qpc, r.dur, F_BUSY);

            // posted 큐는 들어온 순서대로 나간다. 그러므로 이 메시지가 기다리는 동안 꺼내진 메시지 수가
            // 곧 이 메시지를 보낸 시점의 큐 깊이다. 모든 메시지가 프로브 역할을 하는 셈이라, 큐가 밀려
            // 프로브가 돌아오지 못할 때도 깊이를 알 수 있다. MSG.time은 약 16ms 단위이므로 그만큼 빼서
            // 실제보다 크게 나오지 않게 한다.
            if (IsQueuedPost(r.message)) {
                uint64_t postQpc = PostQpc(r);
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
            AddSpan(r.qpc, r.dur, F_GAP);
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
        m_lastPostRecQpc = r.qpc;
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
        Bucket* b = BucketAt(BucketIndex(r.qpc));
        if (b) b->posted++;
        break;
    }
    case MQM_REC_PROBE: {
        m_tot.probeCount++;
        int32_t depth = r.wParam > 0x7FFFFFFFull ? 0x7FFFFFFF : (int32_t)r.wParam;
        m_tot.lastProbeDelay = r.dur;
        SetDepth(r.qpc, depth);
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
    // 시계열의 post 수. 송신자 추적이 켜져 있으면 POST 레코드가 (실패한 것까지) 세므로 여기서는 넣지 않는다.
    if (m_cntNative && (m_lastPostRecQpc == 0 || c.qpc1 > m_lastPostRecQpc + (uint64_t)m_freq)) {
        Bucket* b = BucketAt(BucketIndex(c.qpc1));
        if (b) b->posted += count;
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
