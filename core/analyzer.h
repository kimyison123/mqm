// analyzer.h - 레코드를 받아 통계, 시계열, 이력을 유지한다 (스레드 안전)
#pragma once

#include "util.h"
#include "../shared/mqm_shared.h"
#include <deque>
#include <map>

namespace mqm {

// 메시지 ID별 집계 (종류별로 따로 센다)
struct MsgStat {
    uint32_t message;
    uint16_t type;     // MQM_REC_MSG / MQM_REC_SENT / MQM_REC_GAP
    uint64_t count;
    uint64_t sumDur;   // QPC 틱
    uint64_t maxDur;
    uint64_t sumWait;  // ms
    uint32_t maxWait;
    uint64_t over;     // 임계 초과 건수
};

// 송신자별 집계
struct PostStat {
    uint32_t message;
    uint32_t tid;
    uint64_t c0, c1, c2;  // 호출 주소 (c0 = PostMessage를 부른 곳)
    uint64_t count;
    uint64_t fail;
    uint64_t quota;       // 큐 한도 초과로 실패한 수
};

// 시계열 한 칸 (100ms)
struct Bucket {
    uint32_t maxWaitMs;  // 이 구간에 꺼낸 메시지(프로브 포함)의 최대 대기 시간
    uint32_t maxDurUs;   // 최대 처리 시간
    uint32_t busyUs;     // 메시지 처리에 쓴 시간
    uint32_t slowUs;     // busyUs 가운데 처리 시간 임계를 넘은 메시지가 쓴 시간
    uint32_t sentUs;     // 펌프 호출 안에서 쓴 시간 (다른 스레드가 보낸 Sent 메시지 처리 등)
    uint32_t gapUs;      // 펌프 밖에서 쓴 시간
    uint32_t dequeued;   // 꺼낸 메시지 수
    uint32_t dqPosted;   // 그중 PostMessage로 큐에 들어왔던 것 (입력, 타이머, 그리기 제외)
    uint32_t posted;     // 큐에 들어온 수 (성공한 post). 대상 프로세스 안에서 보낸 것만 센다.
    uint32_t postFail;   // 실패한 post 수 (송신자 추적을 켰을 때만 안다)
    int32_t  depth;      // 이 구간의 큐 깊이 (-1 = 표본 없음)
    uint32_t cpuUs;      // UI 스레드가 실제로 CPU를 쓴 시간
    uint32_t cpuSpanUs;  // 그것을 잰 시간 (0 = 재지 못함)
};

// 1ms 넘게 걸린 일 하나 (스레드 시간표용)
struct WorkSpan {
    uint64_t qpc;      // 시작 시각
    uint64_t dur;      // QPC 틱
    uint32_t message;  // GAP은 MQM_GAP_OUTSIDE / MQM_GAP_INPUMP
    uint16_t type;     // MQM_REC_MSG / MQM_REC_SENT / MQM_REC_GAP
    uint16_t depth;    // 0 = 펌프가 직접 돌린 것, 1 이상 = 다른 처리 도중에 중첩된 것
    uint32_t flags;
    uint32_t waitMs;
};

// 1초 창 하나에서 메시지 하나가 차지한 몫. key = (종류 << 32) | 메시지 ID
struct WinEntry {
    uint64_t key;
    uint32_t count;     // 처리가 끝난 건수
    uint32_t over;      // 그중 처리 시간 임계를 넘은 건수
    uint32_t maxUs;     // 최대 처리 시간
    uint64_t us;        // 이 창에서 쓴 시간 (창을 넘는 처리는 걸친 만큼만)
    uint32_t queued;    // 창이 끝나는 순간 큐에 있던 수
    uint32_t posted;    // 이 창에서 큐에 들어온 수
    uint32_t peakPosted;  // 여러 창을 합쳤을 때: 한 창에서 들어온 수의 최댓값
};
inline uint64_t WinKey(uint16_t type, uint32_t message) { return ((uint64_t)type << 32) | message; }
const uint32_t kWinBuckets = 10;  // 창 하나 = 시계열 10칸 = 1초

struct Totals {
    uint64_t records;
    uint64_t msgCount, sentCount, postCount, gapCount, probeCount;
    uint64_t postFail, postQuota;
    uint64_t lost;
    uint64_t overCount;
    uint32_t maxWaitMs;
    uint64_t maxDur;         // QPC 틱
    int32_t  lastDepth;      // 가장 최근 시점의 큐 깊이 (-1 = 없음)
    int32_t  maxDepth;
    uint64_t lastDepthQpc;   // lastDepth가 가리키는 시각
    uint64_t lastProbeDelay; // QPC 틱
    uint64_t firstQpc, lastQpc;
};

// 어떤 시각에 큐에 쌓여 있던 메시지 (메시지 ID별)
struct QueueItem {
    uint32_t message;
    uint32_t count;          // 기준 시각에 큐에 있던 수
    uint64_t oldestPostQpc;  // 그중 가장 먼저 보낸 것의 시각
    int64_t  liveCount;      // 지금 큐에 있다고 추정한 수
};

// 큐 내용. 값이 두 가지다.
//   지금:      가장 최근에 꺼낸 메시지보다 나중에 post된 수. 큐는 넣은 순서대로 나오므로 그것들은 아직 큐에 있다.
//              대상 프로세스 안에서 보낸 것만 셀 수 있고, 세기 시작하기 전에 쌓인 것은 다 빠질 때까지 모른다.
//   기준 시각: 그 시각에 큐에 있던 것. 꺼낸 기록으로 되짚으므로 정확하지만 큐 대기 시간만큼 과거의 모습이다.
struct QueueSnapshot {
    uint64_t atQpc;          // 기준 시각 (0 = 아직 알 수 없음)
    uint32_t total;          // 기준 시각에 큐에 있던 전체 수
    bool     liveKnown;      // post 수를 세고 있어 '지금' 값을 추정할 수 있다
    bool     liveExact;      // 세기 시작하기 전에 쌓인 메시지가 다 빠졌다 (false면 liveTotal은 하한)
    int64_t  liveTotal;
    std::vector<QueueItem> items;  // 지금 값이 큰 순 (모르면 기준 시각 값이 큰 순)
};

// 대기 사슬의 한 마디 (Windows의 Wait Chain Traversal이 알려 준 것). 스레드와 그것이 기다리는 대상이 번갈아 나온다.
struct WaitNode {
    uint8_t  type;     // WCT_OBJECT_TYPE (1 임계 영역, 2 SendMessage, 3 뮤텍스, 4 ALPC, 5 COM, 6 스레드 대기, 7 프로세스 대기, 8 스레드 ...)
    uint8_t  status;   // WCT_OBJECT_STATUS (2 실행 중, 3 대기 중, 6 누가 쥐고 있음, 7 쥔 스레드 없음 ...)
    uint32_t pid, tid; // 스레드 마디일 때
    std::wstring name; // 대상의 이름 (없으면 빈 문자열). 다른 프로세스의 스레드면 그 실행 파일 이름
    WaitNode() : type(0), status(0), pid(0), tid(0) {}
};

// 오래 걸리는 처리 도중에 채집한 호출 스택 1건
struct StackSample {
    uint64_t seq;       // 1부터 시작하는 일련번호 (세션 안에서 유일)
    uint64_t qpc;       // 채집한 시각
    uint64_t startQpc;  // 그때 하고 있던 일(메시지 처리 등)의 시작 시각
    std::vector<uint64_t> frames;  // frames[0]이 그 순간 실행 중이던 곳, 뒤로 갈수록 호출한 쪽
    // 멈춘 방식: 앞 표본(또는 그 일의 시작)부터 이 표본까지 지난 시간과 그동안 UI 스레드가 쓴 CPU 시간
    uint32_t spanUs;    // 0 = 재지 못함
    uint32_t cpuUs;
    uint32_t flags;     // MQM_SI_*
    // 기다리고 있었다면 그 대기 사슬. chain[0]이 UI 스레드. 알아내지 못했으면 비어 있다.
    std::vector<WaitNode> chain;
    uint32_t ownerTid;                  // UI 스레드를 막고 있던 스레드 (같은 프로세스일 때만, 0 = 없음)
    std::vector<uint64_t> ownerFrames;  // 그 스레드의 호출 스택
    StackSample() : seq(0), qpc(0), startQpc(0), spanUs(0), cpuUs(0), flags(0), ownerTid(0) {}
};

struct LogFilter {
    bool     byMessage;
    uint32_t message;
    uint32_t typeMask;   // 1 << MqmRecType 의 조합
    double   minDurMs;
    uint32_t minWaitMs;
    bool     onlyOver;   // 임계를 넘은 레코드만
    LogFilter() : byMessage(false), message(0), typeMask(0xFFFFFFFFu), minDurMs(0), minWaitMs(0), onlyOver(false) {}
};

const uint32_t kBucketMs = 100;

class Analyzer {
public:
    Analyzer();

    // 새 세션 또는 파일 로드 전에 호출한다.
    void Reset(int64_t qpcFreq, uint64_t baseQpc, uint64_t baseWallFt, size_t historyCap);
    void ClearStats();  // 이력과 시계열은 두고 집계만 지운다
    void SetThresholds(uint32_t waitMs, double durMs);
    void GetThresholds(uint32_t& waitMs, double& durMs);

    void Add(const MqmRecord* recs, size_t n, uint64_t lost);
    void Tick(uint64_t nowQpc);  // 레코드가 없어도 시계열을 현재 시각까지 전진시킨다

    // 스냅샷
    void GetStats(std::vector<MsgStat>& out);
    void GetPostStats(std::vector<PostStat>& out);
    Totals GetTotals();
    // 다른 방법으로 알아낸 큐 깊이를 기록한다 (예: 큐가 가득 차 프로브를 넣지 못했을 때).
    void NoteDepth(uint64_t qpc, int32_t depth);
    // atQpc 시각에 큐에 쌓여 있던 메시지를 종류별로 센다. 0이면 알 수 있는 가장 최근 시각.
    // 큐에서 꺼낸 뒤에야 "언제 보냈는지"를 알 수 있으므로, 기준 시각은 현재보다 큐 대기 시간만큼 늦다.
    void GetQueueSnapshot(uint64_t atQpc, QueueSnapshot& out);
    // 지금 큐에 있다고 추정한 전체 수만 구한다 (상태 표시용). 알 수 없으면 false.
    bool GetLiveQueue(int64_t& total, bool& exact);
    // 성공한 post 수를 받는다 (메시지 ID별, [qpc0, qpc1] 사이에 count건). 시간순으로 들어온다.
    void BeginPostCounts(uint64_t startQpc);  // 대상이 세기 시작한 시각. 이 뒤로는 POST 레코드로 세지 않는다.
    void AddPostCount(uint64_t qpc0, uint64_t qpc1, uint32_t message, uint32_t count);
    // [qpcFrom, qpcTo]에 걸친 post 수를 레코드로 되돌린다 (기록 파일에 함께 저장하는 용도).
    void GetPostCountRecords(uint64_t qpcFrom, uint64_t qpcTo, std::vector<MqmRecord>& out);
    // 송신자의 호출 스택 (c0가 PostMessage를 부른 곳, 뒤로 갈수록 위). 훅이 보낸 뒷부분이 있으면 이어 붙인다.
    void GetStack(uint64_t c0, uint64_t c1, uint64_t c2, std::vector<uint64_t>& out);
    // 알고 있는 호출 스택 뒷부분을 레코드로 되돌린다 (기록 파일에 함께 저장하는 용도).
    void GetStackRecords(uint64_t qpc, std::vector<MqmRecord>& out);
    // 채집한 호출 스택. 시간순으로 들어온다.
    void AddSample(uint64_t qpc, uint64_t startQpc, const std::vector<uint64_t>& frames);
    void AddSample(const StackSample& s);  // seq는 여기서 매긴다
    // UI 스레드가 [qpc0, qpc1] 사이에 쓴 CPU 시간. 시간순으로, 짧은 간격(수십 ms)으로 들어온다.
    void AddCpu(uint64_t qpc0, uint64_t qpc1, uint32_t cpuUs);
    void GetCpuRecords(uint64_t qpcFrom, uint64_t qpcTo, std::vector<MqmRecord>& out);
    uint64_t SampleSeq();       // 지금까지 들어온 표본 수 (= 마지막 표본의 일련번호)
    uint64_t SampleClearSeq();  // 집계를 지운 시점의 일련번호. 그 뒤 표본만 집계에 쓴다.
    // 일련번호가 afterSeq보다 큰 표본 (메모리에 남아 있는 것만)
    void GetSamplesAfter(uint64_t afterSeq, std::vector<StackSample>& out);
    // [qpcFrom, qpcTo] 사이에 채집한 표본
    void GetSamplesIn(uint64_t qpcFrom, uint64_t qpcTo, std::vector<StackSample>& out);
    size_t CountSamplesIn(uint64_t qpcFrom, uint64_t qpcTo);
    bool GetSample(uint64_t seq, StackSample& out);
    bool GetLastSample(StackSample& out);
    // '끝나지 않음' 레코드가 있으면 그것이 끝난 칸 번호
    bool UnfinishedBucket(uint64_t& bucket);
    // 표본을 레코드로 되돌린다 (기록 파일에 함께 저장하는 용도).
    void GetSampleRecords(uint64_t qpcFrom, uint64_t qpcTo, std::vector<MqmRecord>& out);
    // 마지막 n칸. firstIndex는 out[0]의 칸 번호 (시각 = firstIndex * 100ms)
    void GetSeries(size_t n, std::vector<Bucket>& out, uint64_t& firstIndex);
    // 가장 최근에 꺼낸 (큐를 거친) 메시지를 보낸 시각. 그 뒤에 들어온 것은 아직 큐에 있다.
    // counting = 큐에 들어온 수를 세고 있다 (그 시각 뒤의 큐 깊이를 추정할 수 있다).
    bool GetFrontier(uint64_t& qpc, bool& counting);
    // 마지막 n개의 1초 창. out[i]는 창 firstWin + i 에 있던 메시지별 몫 (창 번호 = 칸 번호 / kWinBuckets).
    // queued에는 아직 꺼내지 않아 기록에 없는 메시지(들어온 수로 추정)도 더해 준다.
    void GetWindows(size_t n, std::vector<std::vector<WinEntry> >& out, uint64_t& firstWin);
    // 창 [win0, win1)을 합친 메시지별 몫 (queued는 그 사이의 최댓값)
    void GetWindowTotals(uint64_t win0, uint64_t win1, std::vector<WinEntry>& out);
    // [qpcFrom, qpcTo]에 걸친 일 (1ms 넘게 걸린 것만, 끝난 순서대로)
    void GetSpans(uint64_t qpcFrom, uint64_t qpcTo, std::vector<WorkSpan>& out);
    uint64_t BucketQpc(uint64_t idx) const;  // 칸이 시작하는 시각
    // 필터에 맞는 최근 maxRows건 (시간순)
    void CopyHistory(std::vector<MqmRecord>& out, const LogFilter& f, size_t maxRows);
    void CopyRange(uint64_t qpcFrom, uint64_t qpcTo, std::vector<MqmRecord>& out);
    void CopyAll(std::vector<MqmRecord>& out);

    // 임계 초과가 생겼으면 그 시각을 돌려주고 플래그를 내린다.
    bool TakeTrigger(uint64_t& qpc);

    // 시간 변환
    int64_t  Freq() const { return m_freq; }
    uint64_t BaseQpc() const { return m_baseQpc; }
    uint64_t BaseWall() const { return m_baseWall; }
    double   TicksToMs(uint64_t ticks) const { return (double)ticks * 1000.0 / (double)m_freq; }
    double   RelSec(uint64_t qpc) const;
    std::wstring WallTime(uint64_t qpc) const;  // HH:MM:SS.mmm (현지 시각)
    bool Match(const MqmRecord& r, const LogFilter& f) const;
    bool IsOver(const MqmRecord& r) const;

private:
    Bucket* BucketAt(uint64_t idx);
    uint64_t BucketIndex(uint64_t qpc) const;
    void AddSpan(uint64_t startQpc, uint64_t dur, int field);
    struct WinItem {
        uint32_t count, over, maxUs, queued, posted;
        uint64_t us;
        WinItem() : count(0), over(0), maxUs(0), queued(0), posted(0), us(0) {}
    };
    typedef std::map<uint64_t, WinItem> Win;
    Win* WinAt(uint64_t win);
    void AddWinSpan(uint64_t key, uint64_t startQpc, uint64_t dur);
    void AddOne(const MqmRecord& r);
    void SetDepth(uint64_t qpc, int32_t depth);
    void PushSample(const StackSample& s);
    size_t SampleLower(uint64_t qpc) const;  // qpc 이상인 첫 표본의 위치
    uint64_t PostQpc(const MqmRecord& r) const;  // 메시지를 보낸 시각 (추정)
    bool FindFrontier(uint64_t& frontier) const;  // 가장 최근에 꺼낸 (큐를 거친) 메시지를 보낸 시각
    void LiveCounts(bool found, uint64_t frontier, std::map<uint32_t, double>& live) const;

    CsLock   m_lock;
    int64_t  m_freq;
    uint64_t m_baseQpc;
    uint64_t m_baseWall;
    uint32_t m_thrWaitMs;
    double   m_thrDurMs;
    uint64_t m_thrDurTicks;

    std::map<uint64_t, std::vector<uint64_t> > m_stacks;  // MqmStackKey -> c2 위의 호출 주소
    std::deque<StackSample> m_samples;  // 시간순
    uint64_t m_sampleSeq, m_sampleClearSeq;
    uint64_t m_unfinishedEnd;
    StackSample m_pendSample;           // 파일에서 읽는 중인 표본 (조각을 모으는 중)
    uint32_t m_pendTotal;
    std::deque<uint64_t> m_dqTimes;  // 최근에 큐에서 꺼낸 posted 메시지의 시각 (큐 깊이 계산용)
    // 성공한 post 수 (시간순). 카운터 표에서 온 것이 없으면 POST 레코드(송신자 추적, 예전 기록 파일)로 채운다.
    struct PostCnt {
        uint64_t qpc0, qpc1;
        uint32_t message, count;
    };
    std::deque<PostCnt> m_postCnts;
    uint64_t m_cntStartQpc;  // 세기 시작한 시각 (0 = 세지 않음)
    bool     m_cntNative;    // 카운터 표에서 받고 있다
    void PushPostCount(uint64_t qpc0, uint64_t qpc1, uint32_t message, uint32_t count);

    std::vector<MqmRecord> m_hist;
    size_t   m_histCap, m_histHead, m_histCount;

    std::map<uint64_t, MsgStat> m_stats;
    // 같은 메시지라도 보낸 스레드나 호출 경로(3단계)가 다르면 따로 센다. PostMessage를 감싼 공용 함수를
    // 여러 곳에서 부르는 경우에도 어느 쪽이 많이 보내는지 구분하기 위해서다.
    struct PostKey {
        uint32_t message, tid;
        uint64_t c0, c1, c2;
        bool operator<(const PostKey& o) const
        {
            if (message != o.message) return message < o.message;
            if (tid != o.tid) return tid < o.tid;
            if (c0 != o.c0) return c0 < o.c0;
            if (c1 != o.c1) return c1 < o.c1;
            return c2 < o.c2;
        }
    };
    std::map<PostKey, PostStat> m_posts;

    std::vector<Bucket> m_buckets;
    uint64_t m_bucketFirst, m_bucketLast;
    bool     m_bucketAny;

    std::vector<Win> m_wins;  // 1초 창 (메시지별), 원형
    uint64_t m_winFirst, m_winLast;
    bool     m_winAny;
    std::deque<WorkSpan> m_spans;  // 끝난 순서대로

    Totals   m_tot;
    bool     m_trigPending;
    uint64_t m_trigQpc;
};

}  // namespace mqm
