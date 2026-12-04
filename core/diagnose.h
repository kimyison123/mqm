// diagnose.h - 시계열에서 "큐가 밀린 구간"을 찾아 원인별로 나눈다
#pragma once

#include "analyzer.h"

namespace mqm {

// 큐가 밀린 동안 UI 스레드의 시간을 가장 많이 차지한 것이 원인이다.
enum Cause {
    CAUSE_NONE = 0,
    CAUSE_FLOOD,    // 짧은 메시지가 처리 속도보다 많이 들어옴
    CAUSE_SLOW,     // 처리 시간 임계를 넘는 메시지 처리
    CAUSE_SENT,     // 펌프 호출 안에서 지연 (다른 스레드가 보낸 Sent 메시지 처리 등)
    CAUSE_OUTSIDE,  // 펌프 밖 작업 (OnIdle 등)
    CAUSE_UNKNOWN,  // 대기는 길었는데 그럴 만한 처리가 기록되지 않음
    CAUSE_COUNT
};

struct Incident {
    int      cause;
    uint64_t b0, b1;        // 시계열 칸 번호 [b0, b1)
    bool     ongoing;       // 마지막 칸까지 이어져 있다
    uint32_t maxWaitMs;
    int32_t  maxDepth;      // -1 = 모름
    uint64_t peakBucket;    // 큐가 가장 깊었던 칸 (모르면 대기가 가장 길었던 칸)
    uint32_t maxDurUs;
    uint64_t posted, dqPosted, postFail;
    double   shortPct, slowPct, sentPct, gapPct;  // 구간 전체에서 스레드 시간을 차지한 비율
    // UI 스레드가 실제로 CPU를 쓴 비율 (-1 = 재지 못함). 일하느라 바빴는지 무언가를 기다렸는지를 가른다.
    double   cpuPct;        // 구간 전체 시간에 대해
    double   cpuOfBusyPct;  // 위의 "차지한 시간"에 대해 (70 이상 = CPU 사용, 30 이하 = 대기)
};

// 아직 레코드로 오지 않은 "지금" 상태 (처리가 끝나야 레코드가 오므로, 멈춰 있는 동안에는 이것으로 안다)
struct LiveHint {
    double   pendingMs;     // 응답 없는 프로브를 보낸 지 지난 시간 (0 = 없음)
    bool     curActive;     // 지금 처리 중인 메시지가 있다
    double   curElapsedMs;
    uint32_t curMessage;
    LiveHint() : pendingMs(0), curActive(false), curElapsedMs(0), curMessage(0) {}
};

const wchar_t* CauseName(int cause);

// series[i]는 칸 first + i. 대기 시간이 thrWaitMs를 넘은 구간을 찾는다 (시간순).
void FindIncidents(const std::vector<Bucket>& series, uint64_t first, uint32_t thrWaitMs, double thrDurMs,
                   const LiveHint* live, std::vector<Incident>& out);

// 한 줄 설명: 어떤 메시지가 얼마나.
std::wstring DescribeIncident(Analyzer& an, const Incident& in);

}  // namespace mqm
