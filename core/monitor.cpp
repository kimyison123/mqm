#include "monitor.h"
#include "msgnames.h"
#include "targets.h"
#include "waitinfo.h"
#include <deque>
#include <map>
#include <string.h>

#ifndef ERROR_NOT_ENOUGH_QUOTA
#define ERROR_NOT_ENOUGH_QUOTA 1816L
#endif

namespace mqm {

Monitor::Monitor()
    : m_hThread(NULL), m_hStop(NULL), m_hSampler(NULL), m_hTargetThread(NULL), m_running(false), m_offline(false),
      m_paused(false), m_targetExited(false), m_unfinishedDone(0), m_pid(0), m_tid(0), m_bits(0), m_queueFull(false), m_sampleCount(0),
      m_sampleSumStopUs(0), m_sampleMaxStopUs(0), m_capPending(false), m_capQpc(0), m_capCooldownUntil(0),
      m_capCount(0)
{
}

Monitor::~Monitor()
{
    Stop();
}

bool Monitor::Start(DWORD pid, DWORD tid, const MonitorConfig& cfg, std::wstring& err)
{
    Stop();
    {
        AutoLock lk(m_lock);
        m_cfg = cfg;
        m_captures.clear();
    }
    if (!m_sess.Attach(pid, tid, cfg.opt, err)) return false;

    m_offline = false;
    m_paused = false;
    m_targetExited = false;
    m_unfinishedDone = 0;
    m_pid = pid;
    m_tid = tid;
    m_bits = IsSelf64() ? 64 : 32;
    m_exe = ProcessPath(pid);

    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t baseQpc = QpcNow();
    uint64_t baseWall = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    m_an.SetThresholds(cfg.thrWaitMs, cfg.thrDurMs);
    m_an.Reset(QpcFreq(), baseQpc, baseWall, cfg.historyCap);
    m_sym.AttachLive(m_sess.ProcessHandle());

    {
        AutoLock lk(m_lock);
        m_probes.clear();
    }
    m_queueFull = false;
    memset(m_cntPrev, 0, sizeof(m_cntPrev));
    m_cntOtherPrev = 0;
    m_cntPollQpc = 0;
    m_cntBegun = false;
    m_capPending = false;
    m_capCooldownUntil = 0;
    m_capCount = 0;
    m_seenAddrs.clear();
    InterlockedExchange64(&m_sampleCount, 0);
    InterlockedExchange64(&m_sampleSumStopUs, 0);
    InterlockedExchange(&m_sampleMaxStopUs, 0);

    m_hStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    m_hThread = CreateThread(NULL, 0, ThreadEntry, this, 0, NULL);
    if (!m_hStop || !m_hThread) {
        err = L"읽기 스레드를 만들 수 없습니다.";
        if (m_hStop) { CloseHandle(m_hStop); m_hStop = NULL; }
        m_sess.Detach();
        m_sym.Detach();
        return false;
    }
    // 스택 채집용. 열지 못하면(권한 등) 채집만 하지 않는다.
    m_hTargetThread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (m_hTargetThread) m_hSampler = CreateThread(NULL, 0, SampleEntry, this, 0, NULL);
    m_running = true;
    return true;
}

// 지금 하고 있는 일이 임계보다 오래 걸리고 있으면 그것을 레코드로 만든다.
bool Monitor::UnfinishedRecord(uint64_t now, MqmRecord& out)
{
    MqmHeader* h = m_sess.Header();
    if (!h) return false;
    memset(&out, 0, sizeof(out));
    uint64_t start = 0;
    if (h->curActive) {
        start = (uint64_t)ReadI64(&h->curStartQpc);
        out.type = MQM_REC_MSG;
        out.message = h->curMessage;
        out.hwnd = h->curHwnd;
        out.depth = (uint16_t)h->curDepth;
        if (!out.hwnd) out.flags |= MQM_F_THREADMSG;
    } else if ((start = (uint64_t)ReadI64(&h->gapStartQpc)) != 0) {
        out.type = MQM_REC_GAP;  // 펌프 밖
    } else if ((start = (uint64_t)ReadI64(&h->sentStartQpc)) != 0) {
        // 다른 스레드가 보낸 메시지를 처리하다 멈췄다. 어떤 메시지인지는 대상이 끝낸 뒤에야 알려 준다.
        out.type = MQM_REC_GAP;
        out.message = MQM_GAP_INPUMP;
        out.flags |= MQM_F_INPUMP;
    }
    if (!start || now <= start) return false;
    uint32_t thrWait = 0;
    double thrDur = 0;
    m_an.GetThresholds(thrWait, thrDur);
    if (thrDur < 100.0) thrDur = 100.0;
    if (m_an.TicksToMs(now - start) < thrDur) return false;
    out.qpc = start;
    out.dur = now - start;
    out.flags |= MQM_F_UNFINISHED;
    return true;
}

void Monitor::MarkUnfinished()
{
    if (!m_running || m_offline || m_paused) return;
    if (InterlockedExchange(&m_unfinishedDone, 1)) return;
    MqmRecord r;
    if (UnfinishedRecord(QpcNow(), r)) m_an.Add(&r, 1, 0);
}

void Monitor::Stop()
{
    MarkUnfinished();
    if (m_hStop) SetEvent(m_hStop);
    if (m_hSampler) {
        WaitForSingleObject(m_hSampler, INFINITE);
        CloseHandle(m_hSampler);
        m_hSampler = NULL;
    }
    if (m_hTargetThread) {
        CloseHandle(m_hTargetThread);
        m_hTargetThread = NULL;
    }
    if (m_hThread) {
        WaitForSingleObject(m_hThread, INFINITE);
        CloseHandle(m_hThread);
        m_hThread = NULL;
    }
    if (m_hStop) {
        CloseHandle(m_hStop);
        m_hStop = NULL;
    }
    m_sess.Detach();
    m_sym.Detach();
    m_running = false;
}

void Monitor::ApplyConfig(const MonitorConfig& cfg)
{
    {
        AutoLock lk(m_lock);
        m_cfg = cfg;
    }
    m_an.SetThresholds(cfg.thrWaitMs, cfg.thrDurMs);
    if (m_running) m_sess.SetOptions(cfg.opt);
}

void Monitor::SetPaused(bool paused)
{
    m_paused = paused;
}

DWORD WINAPI Monitor::ThreadEntry(LPVOID p)
{
    ((Monitor*)p)->ThreadLoop();
    return 0;
}

std::wstring Monitor::CaptureDir()
{
    std::wstring dir;
    {
        AutoLock lk(m_lock);
        dir = m_cfg.captureDir;
    }
    if (dir.empty()) dir = ExeDir() + L"captures";
    if (!dir.empty() && dir[dir.size() - 1] != L'\\' && dir[dir.size() - 1] != L'/') dir += L'\\';
    return dir;
}

void Monitor::WarmSymbols(const std::vector<MqmRecord>& batch)
{
    // 대상이 끝난 뒤에는 주소를 변환할 수 없으므로 새 호출 주소를 보는 즉시 변환해 둔다.
    int budget = 30;
    for (size_t i = 0; i < batch.size() && budget > 0; i++) {
        const MqmRecord& r = batch[i];
        if (r.type != MQM_REC_POST) continue;
        const uint64_t a[3] = {r.dur, r.c1, r.c2};
        for (int k = 0; k < 3; k++) {
            if (a[k] && m_seenAddrs.insert(a[k]).second) {
                m_sym.Resolve(a[k]);
                budget--;
            }
        }
    }
}

// 대상이 메시지 ID별로 세어 둔 "성공한 post 수"를 읽어, 지난번 뒤로 늘어난 만큼을 분석기에 넘긴다.
void Monitor::PollPostCounts()
{
    MqmHeader* h = m_sess.Header();
    if (!h) return;
    if (!m_cntBegun) {
        uint64_t start = (uint64_t)ReadI64(&h->cntStartQpc);
        if (!start) return;  // DLL이 아직 세기 시작하지 않았다
        m_an.BeginPostCounts(start);
        m_cntPollQpc = start;
        m_cntBegun = true;
    }
    uint64_t now = QpcNow();
    for (int i = 0; i < MQM_POSTCNT_SLOTS; i++) {
        LONG key = h->postCnt[i].key;
        if (!key) continue;
        uint32_t ok = (uint32_t)h->postCnt[i].ok;
        uint32_t d = ok - m_cntPrev[i];
        if (!d) continue;
        m_cntPrev[i] = ok;
        m_an.AddPostCount(m_cntPollQpc, now, (uint32_t)key - 1, d);
    }
    uint32_t other = (uint32_t)h->postCntOther;
    if (other != m_cntOtherPrev) {
        m_an.AddPostCount(m_cntPollQpc, now, MQM_POSTCNT_OTHER, other - m_cntOtherPrev);
        m_cntOtherPrev = other;
    }
    m_cntPollQpc = now;
}

void Monitor::ThreadLoop()
{
    std::vector<MqmRecord> batch;
    batch.reserve(8192);
    const int64_t freq = QpcFreq();
    DWORD lastProbeTick = 0;
    bool exitSeen = false;

    for (;;) {
        DWORD w = WaitForSingleObject(m_hStop, 15);
        if (w != WAIT_TIMEOUT) break;

        int probeMs, preSec, postSec, maxCaps;
        bool autoCap;
        {
            AutoLock lk(m_lock);
            probeMs = m_cfg.probeIntervalMs;
            preSec = m_cfg.preSec;
            postSec = m_cfg.postSec;
            maxCaps = m_cfg.maxCaptures;
            autoCap = m_cfg.autoCapture;
        }

        // 1) 링버퍼 비우기
        batch.clear();
        uint64_t lost = 0;
        m_sess.Drain(batch, lost);
        uint64_t now = QpcNow();

        for (size_t i = 0; i < batch.size(); i++) {
            if (batch[i].type != MQM_REC_PROBE) continue;
            // 큐는 넣은 순서대로 나오므로, 이 프로브보다 먼저 보낸 것이 아직 남아 있다면 중간에 사라진 것이다
            // (시스템 내부 루프가 꺼내 간 경우 등).
            AutoLock lk(m_lock);
            LONG id = (LONG)batch[i].lParam;
            bool known = false;
            for (size_t k = 0; k < m_probes.size(); k++)
                if (m_probes[k].id == id) known = true;
            if (known) {
                while (!m_probes.empty() && m_probes.front().id != id) m_probes.pop_front();
                if (!m_probes.empty()) m_probes.pop_front();
            }
            m_queueFull = false;
        }
        if (!m_paused) {
            if (!batch.empty() || lost) m_an.Add(batch.empty() ? NULL : batch.data(), batch.size(), lost);
            m_an.Tick(now);
            PollPostCounts();
            WarmSymbols(batch);
        } else {
            // 호출 스택은 대상이 한 번만 보내므로 일시 정지 중에도 받아 둔다.
            for (size_t i = 0; i < batch.size(); i++)
                if (batch[i].type == MQM_REC_STACK) m_an.Add(&batch[i], 1, 0);
        }

        // 2) 대상 종료 확인
        if (!exitSeen && !m_sess.TargetAlive()) {
            exitSeen = true;
            // 처리 도중에 대상이 죽었다(멈춘 프로그램을 강제로 끝낸 경우 등). 그 처리를 기록에 남긴다.
            MarkUnfinished();
            m_targetExited = true;
            AutoLock lk(m_lock);
            m_probes.clear();
        }

        // 3) 프로브. 앞서 보낸 것이 아직 큐에 있어도(큐가 밀려 있음) 1초마다 새로 보낸다.
        //    밀려 있는 동안에도 큐 깊이를 계속 알 수 있고, 프로브가 중간에 사라져도 다음 것으로 회복한다.
        MqmHeader* h = m_sess.Header();
        if (!exitSeen && h) {
            size_t out;
            {
                AutoLock lk(m_lock);
                // 큐 한도(10,000)보다 훨씬 많이 꺼냈는데도 안 왔으면 잃은 것으로 본다.
                int64_t dqNow = ReadI64(&h->dequeueCount);
                while (!m_probes.empty() && dqNow - m_probes.front().postCount > 30000) m_probes.pop_front();
                out = m_probes.size();
            }
            // 돌아오지 않은 것이 많을수록 천천히 보낸다 (멈춰 있는 대상의 큐에 프로브를 쌓지 않도록).
            DWORD tick = GetTickCount();
            DWORD every = (DWORD)probeMs;
            if (out > 0) every = (DWORD)(probeMs > 1000 ? probeMs : 1000) * (DWORD)(1 + out / 8);
            if (probeMs > 0 && out < MQM_PROBE_SLOTS - 16 && (lastProbeTick == 0 || tick - lastProbeTick >= every)) {
                lastProbeTick = tick ? tick : 1;
                LONG id = 0;
                DWORD e = 0;
                ProbeOut po;
                po.postCount = ReadI64(&h->dequeueCount);
                po.postQpc = QpcNow();
                if (m_sess.SendProbe(id, e)) {
                    po.id = id;
                    AutoLock lk(m_lock);
                    m_probes.push_back(po);
                } else if (e == ERROR_NOT_ENOUGH_QUOTA) {
                    // 프로브조차 넣을 수 없다 = 지금 큐가 한도까지 차 있다.
                    m_queueFull = true;
                    m_an.NoteDepth(po.postQpc, kQueueLimit);
                }
            }
        }

        // 4) 자동 기록
        uint64_t trig = 0;
        bool haveTrig = m_an.TakeTrigger(trig);
        if (autoCap && !m_paused) {
            if (haveTrig && !m_capPending && m_capCount < maxCaps && now >= m_capCooldownUntil) {
                m_capPending = true;
                m_capQpc = trig;
            }
            bool due = m_capPending && (now >= m_capQpc + (uint64_t)postSec * (uint64_t)freq || exitSeen);
            if (due) {
                m_capPending = false;
                m_capCooldownUntil = now + (uint64_t)5 * (uint64_t)freq;
                std::vector<MqmRecord> recs;
                uint64_t pre = (uint64_t)preSec * (uint64_t)freq;
                uint64_t from = m_capQpc > pre ? m_capQpc - pre : 0;
                m_an.CopyRange(from, m_capQpc + (uint64_t)postSec * (uint64_t)freq, recs);
                if (!recs.empty()) {
                    LogData d;
                    FillLog(d, recs);
                    std::wstring dir = CaptureDir();
                    CreateDirectoryW(dir.c_str(), NULL);
                    std::wstring base = BaseName(m_exe);
                    size_t dot = base.find_last_of(L'.');
                    if (dot != std::wstring::npos) base = base.substr(0, dot);
                    if (base.empty()) base = L"target";
                    SYSTEMTIME st;
                    GetLocalTime(&st);
                    std::wstring path = dir + Fmt(L"mqm_%ls_%04u%02u%02u_%02u%02u%02u.mqmlog", base.c_str(),
                                                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
                    std::wstring err;
                    if (SaveLog(path, d, err)) {
                        AutoLock lk(m_lock);
                        m_captures.push_back(path);
                        m_capCount++;
                    }
                }
            }
        } else {
            m_capPending = false;
        }
    }
}

namespace {

// tid가 임계 영역을 기다리고 있으면 사슬 끝에 "임계 영역 → 그것을 쥔 스레드"를 붙인다.
bool AppendCsOwner(SymbolResolver& sym, DWORD pid, DWORD tid, const std::vector<uint64_t>& frames,
                   const std::vector<uint64_t>& words, std::vector<WaitNode>& chain)
{
    if (words.empty() || !IsLockWaitTop(sym, frames)) return false;
    uint64_t cs = 0;
    DWORD owner = 0;
    if (!FindContendedCriticalSection(sym.ProcessHandle(), pid, tid, words, cs, owner)) return false;
    if (chain.empty()) {
        WaitNode self;
        self.type = 8;    // WctThreadType
        self.status = 3;  // WctStatusBlocked
        self.pid = pid;
        self.tid = tid;
        chain.push_back(self);
    }
    WaitNode lock;
    lock.type = 1;    // WctCriticalSectionType
    lock.status = 6;  // WctStatusOwned
    chain.push_back(lock);
    WaitNode th;
    th.type = 8;
    th.pid = pid;
    th.tid = owner;
    chain.push_back(th);
    return true;
}

// UI 스레드가 아닌 스레드의 호출 스택을 채집한다. 핸들은 열어 둔 것을 다시 쓴다.
bool CaptureOther(SymbolResolver& sym, std::map<DWORD, HANDLE>& handles, DWORD tid, std::vector<uint64_t>& frames,
                  std::vector<uint64_t>& words)
{
    frames.clear();
    words.clear();
    HANDLE& h = handles[tid];
    if (!h) h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!h) return false;
    uint64_t at = 0;
    uint32_t stopUs = 0;
    return sym.CaptureStack(h, frames, at, stopUs, MQM_SAMPLE_MAX_FRAMES, &words);
}

}  // namespace

DWORD WINAPI Monitor::SampleEntry(LPVOID p)
{
    ((Monitor*)p)->SampleLoop();
    return 0;
}

namespace {

// 훅이 잠금 없이 쓰는 64비트 값을 읽는다. 두 번 읽어 같으면 온전한 값이다.
uint64_t ReadStable(volatile LONG64* p)
{
    for (int i = 0; i < 4; i++) {
        LONG64 a = ReadI64(p), b = ReadI64(p);
        if (a == b) return (uint64_t)a;
    }
    return 0;
}

const int      kSampleFastCount = 8;     // 한 번의 긴 처리에서 처음 몇 번은 촘촘히
const uint32_t kSampleFastMs = 50;
const uint32_t kSampleSlowMs = 250;      // 그 뒤로는 드문드문
const int      kSampleMaxPerPeriod = 40;

}  // namespace

// 대상 스레드가 한 가지 일에 오래 붙잡혀 있으면 그 순간의 호출 스택을 밖에서 채집한다.
// 대상 안에서는 아무 일도 하지 않으므로 평소 부담은 없고, 채집할 때만 스레드를 아주 잠깐 멈춘다.
void Monitor::SampleLoop()
{
    const uint64_t freq = (uint64_t)QpcFreq();
    uint64_t periodStart = 0;  // 지금 채집 중인 "긴 처리"의 시작 시각
    int      periodCount = 0;
    uint64_t nextAt = 0;
    int64_t  lastDq = -1;      // 꺼낸 메시지 수가 마지막으로 바뀐 때
    uint64_t lastDqQpc = 0;
    uint64_t quietSince = 0;   // 추적되는 일이 없는 상태가 이어진 시작 시각 (0 = 지금 무언가 하는 중)
    std::set<uint64_t> seen;   // 이미 변환해 둔 주소

    // UI 스레드가 쓴 CPU 시간을 10ms마다 읽어 둔다 (조회만 하므로 대상에는 부담이 없다).
    struct CpuPoint {
        uint64_t qpc;
        CpuStamp st;
    };
    CpuClock cpu;
    std::deque<CpuPoint> cpuRing;  // 최근 8초
    CpuPoint prevCpu;              // 이번 "긴 처리"에서 바로 앞 표본을 채집한 때
    prevCpu.qpc = 0;
    // 기다리는 대상을 따라가는 세션. 이 Windows에서 쓸 수 없으면 건너뛴다.
    WaitChain wct;
    const bool wctOk = wct.Open();
    std::map<DWORD, HANDLE> owners;  // 막고 있던 스레드의 핸들 (스택 채집용)

    for (;;) {
        if (WaitForSingleObject(m_hStop, 10) != WAIT_TIMEOUT) break;
        MqmHeader* h = m_sess.Header();
        bool on;
        double thrMs;
        {
            AutoLock lk(m_lock);
            on = m_cfg.sampleStacks;
            thrMs = m_cfg.thrDurMs;
        }
        if (!h || m_paused || m_targetExited || h->state != MQM_STATE_ATTACHED) {
            cpuRing.clear();
            continue;
        }
        if (thrMs < 20.0) thrMs = 20.0;  // 너무 짧은 처리까지 멈춰 가며 볼 필요는 없다
        const uint64_t thr = (uint64_t)(thrMs * (double)freq / 1000.0);
        uint64_t now = QpcNow();

        {
            CpuPoint p;
            p.qpc = now;
            if (cpu.Read(m_hTargetThread, p.st)) {
                uint32_t us = 0;
                if (!cpuRing.empty() && now - cpuRing.back().qpc < freq / 2 && cpu.DeltaUs(cpuRing.back().st, p.st, us))
                    m_an.AddCpu(cpuRing.back().qpc, now, us);
                cpuRing.push_back(p);
                while (cpuRing.size() > 1 && now - cpuRing.front().qpc > 8 * freq) cpuRing.pop_front();
            }
        }
        if (!on) continue;

        int64_t dq = ReadI64(&h->dequeueCount);
        if (dq != lastDq) {
            lastDq = dq;
            lastDqQpc = now;
        }

        // 오래 걸리고 있는 일을 찾는다. 여러 개가 겹쳐 있으면 가장 나중에 시작한 것을 기준으로 삼는다.
        uint64_t cand[4];
        cand[0] = h->curActive ? ReadStable(&h->curStartQpc) : 0;  // 메시지 처리
        cand[1] = ReadStable(&h->sentStartQpc);                    // 다른 스레드가 보낸 메시지 처리
        cand[2] = ReadStable(&h->gapStartQpc);                     // 펌프 밖
        cand[3] = 0;
        if (!cand[0] && !cand[1] && !cand[2]) {
            // 추적되는 일은 없는데(펌프 호출 안에 있음) 프로브가 큐에서 나오지 못하고 있고 꺼낸 메시지도 없다:
            // 펌프 호출 안에서 무언가(다른 스레드가 보낸 메시지 처리 등)에 붙잡혀 있다.
            if (!quietSince) quietSince = now;
            AutoLock lk(m_lock);
            if (!m_probes.empty()) {
                uint64_t p = m_probes.front().postQpc;
                if (p < lastDqQpc) p = lastDqQpc;
                if (p < quietSince) p = quietSince;
                cand[3] = p;
            }
        } else {
            quietSince = 0;
        }
        uint64_t start = 0;
        for (int i = 0; i < 4; i++)
            if (cand[i] && cand[i] < now && now - cand[i] >= thr && cand[i] > start) start = cand[i];
        if (!start) continue;

        if (start != periodStart) {
            periodStart = start;
            periodCount = 0;
            nextAt = now;
            prevCpu.qpc = 0;
        }
        if (now < nextAt || periodCount >= kSampleMaxPerPeriod) continue;

        std::vector<uint64_t> frames, words;
        uint64_t at = 0;
        uint32_t stopUs = 0;
        bool ok = m_sym.CaptureStack(m_hTargetThread, frames, at, stopUs, MQM_SAMPLE_MAX_FRAMES, &words);
        periodCount++;
        nextAt = QpcNow() + (uint64_t)(periodCount < kSampleFastCount ? kSampleFastMs : kSampleSlowMs) * freq / 1000;
        if (stopUs) {
            InterlockedExchangeAdd64(&m_sampleSumStopUs, (LONG64)stopUs);
            if ((LONG)stopUs > m_sampleMaxStopUs) InterlockedExchange(&m_sampleMaxStopUs, (LONG)stopUs);
        }
        if (!ok) continue;
        // 멈추기 직전에 그 일이 끝났을 수 있다. 끝났으면 엉뚱한 곳의 스택이므로 버린다.
        bool same = false;
        if (start == cand[0]) same = h->curActive && ReadStable(&h->curStartQpc) == start;
        else if (start == cand[1]) same = ReadStable(&h->sentStartQpc) == start;
        else if (start == cand[2]) same = ReadStable(&h->gapStartQpc) == start;
        else same = ReadI64(&h->dequeueCount) == dq;
        if (!same) continue;

        StackSample s;
        s.qpc = at;
        s.startQpc = start;
        s.frames = frames;

        // 멈춘 방식 1: 앞 표본(처음이면 그 일의 시작)부터 지금까지 CPU를 얼마나 썼나
        {
            CpuPoint p;
            p.qpc = QpcNow();
            if (cpu.Read(m_hTargetThread, p.st)) {
                CpuPoint from = prevCpu;
                if (!from.qpc) {
                    // 그 일이 시작하기 직전에 읽어 둔 값
                    for (size_t i = cpuRing.size(); i-- > 0;) {
                        if (cpuRing[i].qpc > start && i > 0) continue;
                        from = cpuRing[i];
                        break;
                    }
                }
                uint32_t us = 0;
                if (from.qpc && p.qpc > from.qpc && cpu.DeltaUs(from.st, p.st, us)) {
                    uint64_t span = (p.qpc - from.qpc) * 1000000ull / freq;
                    s.spanUs = span > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)span;
                    s.cpuUs = us > s.spanUs ? s.spanUs : us;
                }
                prevCpu = p;
            }
        }
        // 멈춘 방식 2: 기다리고 있다면 무엇을, 그것을 누가 쥐고 있나
        {
            bool cycle = false;
            if (wctOk && wct.Get(m_tid, m_pid, s.chain, cycle) && cycle) s.flags |= MQM_SI_DEADLOCK;
            if (s.chain.size() <= 1) {
                // 기다리는 대상을 Windows가 알려 주지 않는다 (또는 기다리지 않는다). 임계 영역이면 직접 찾는다.
                s.chain.clear();
                AppendCsOwner(m_sym, m_pid, m_tid, frames, words, s.chain);
            }
            // 사슬에서 처음 나오는 "우리 프로세스의 다른 스레드"가 UI 스레드를 직접 막고 있는 스레드다. 그 스택도 채집한다.
            std::vector<uint64_t> curFrames, curWords;
            for (size_t i = 1; i < s.chain.size(); i++) {
                const WaitNode& n = s.chain[i];
                if (n.type != 8 /* WctThreadType */ || n.pid != m_pid || n.tid == m_tid || n.tid == 0) continue;
                if (CaptureOther(m_sym, owners, n.tid, curFrames, curWords)) {
                    s.ownerFrames = curFrames;
                    s.ownerTid = n.tid;
                }
                break;
            }
            // 사슬이 그 스레드에서 끝났으면 한 걸음씩 더 따라간다: 그 스레드는 또 무엇을 기다리나.
            // (임계 영역은 Windows가 이어 주지 않으므로, 임계 영역이 낀 교착은 이렇게 해야 드러난다.)
            for (int hop = 0; hop < 3 && !(s.flags & MQM_SI_DEADLOCK) && s.chain.size() >= 3; hop++) {
                const WaitNode last = s.chain.back();
                if (last.type != 8 || last.pid != m_pid || last.tid == 0 || last.tid == m_tid) break;
                if (hop > 0 || last.tid != s.ownerTid) {
                    if (!CaptureOther(m_sym, owners, last.tid, curFrames, curWords)) break;
                }
                const size_t before = s.chain.size();
                std::vector<WaitNode> sub;
                bool subCycle = false;
                if (wctOk && wct.Get(last.tid, m_pid, sub, subCycle) && !sub.empty()) {
                    s.chain.back().status = sub[0].status;  // 실행 중인지 기다리는 중인지
                    for (size_t i = 1; i < sub.size(); i++) s.chain.push_back(sub[i]);
                    if (subCycle) s.flags |= MQM_SI_DEADLOCK;
                }
                if (s.chain.size() == before) AppendCsOwner(m_sym, m_pid, last.tid, curFrames, curWords, s.chain);
                if (s.chain.size() == before) break;
                // 이미 나온 스레드로 돌아왔으면 한 바퀴 돈 것이다.
                for (size_t i = before; i < s.chain.size(); i++) {
                    const WaitNode& n = s.chain[i];
                    if (n.type != 8 || n.tid == 0) continue;
                    for (size_t k = 0; k < before; k++)
                        if (s.chain[k].type == 8 && s.chain[k].tid == n.tid && s.chain[k].pid == n.pid) s.flags |= MQM_SI_DEADLOCK;
                }
            }
        }
        m_an.AddSample(s);
        InterlockedIncrement64(&m_sampleCount);
        // 대상이 끝난 뒤에는 주소를 변환할 수 없고, 화면에서 처음 변환하면 심볼을 읽느라 멈칫하므로 여기서 해 둔다.
        for (size_t i = 0; i < frames.size(); i++)
            if (seen.insert(frames[i]).second) m_sym.Resolve(frames[i]);
        for (size_t i = 0; i < s.ownerFrames.size(); i++)
            if (seen.insert(s.ownerFrames[i]).second) m_sym.Resolve(s.ownerFrames[i]);
    }
    for (std::map<DWORD, HANDLE>::iterator it = owners.begin(); it != owners.end(); ++it)
        if (it->second) CloseHandle(it->second);
}

void Monitor::FillLog(LogData& d, std::vector<MqmRecord>& recs)
{
    d.qpcFreq = m_an.Freq();
    d.baseQpc = m_an.BaseQpc();
    d.baseWall = m_an.BaseWall();
    d.pid = m_pid;
    d.tid = m_tid;
    d.bits = (uint32_t)m_bits;
    m_an.GetThresholds(d.thrWaitMs, d.thrDurMs);
    d.exe = m_exe;
    d.recs.swap(recs);
    if (!d.recs.empty()) {
        // 이 구간에 채집한 스택 표본을 덧붙인다 (마지막 레코드가 끝난 뒤 조금까지).
        uint64_t from = d.recs.front().qpc, to = d.recs.back().qpc;
        for (size_t i = 0; i < d.recs.size(); i++) {
            const MqmRecord& r = d.recs[i];
            if (r.qpc < from) from = r.qpc;
            uint64_t end = r.qpc + ((r.type == MQM_REC_MSG || r.type == MQM_REC_SENT || r.type == MQM_REC_GAP) ? r.dur : 0);
            if (end > to) to = end;
        }
        uint64_t lastQpc = d.recs.back().qpc;
        m_an.GetSampleRecords(from, to, d.recs);
        m_an.GetCpuRecords(from, to, d.recs);
        m_an.GetPostCountRecords(from, to, d.recs);
        // 호출 스택의 뒷부분은 처음 한 번만 오므로 저장 구간 밖에 있을 수 있다. 알고 있는 것을 끝에 덧붙인다.
        m_an.GetStackRecords(lastQpc, d.recs);
    }
    m_sym.GetModules(d.modules);

    std::set<uint64_t> addrs;
    std::set<uint32_t> ids;
    for (size_t i = 0; i < d.recs.size(); i++) {
        const MqmRecord& r = d.recs[i];
        if (r.type == MQM_REC_POST) {
            if (r.dur) addrs.insert(r.dur);
            if (r.c1) addrs.insert(r.c1);
            if (r.c2) addrs.insert(r.c2);
        } else if (r.type == MQM_REC_STACK || r.type == MQM_REC_SAMPLE || r.type == MQM_REC_OWNERSTACK) {
            uint64_t f[MQM_STACK_PER_REC];
            MqmStackGet(&r, f);
            for (int k = 0; k < MQM_STACK_PER_REC; k++)
                if (f[k]) addrs.insert(f[k]);
            continue;
        } else if (r.type == MQM_REC_SAMPLEINFO || r.type == MQM_REC_WAITNODE || r.type == MQM_REC_CPU ||
                   r.type == MQM_REC_POSTCNT) {
            continue;
        }
        if (r.type != MQM_REC_PROBE && r.type != MQM_REC_GAP && r.message >= 0x0400 && r.message != MQM_POSTCNT_OTHER)
            ids.insert(r.message);
    }
    for (std::set<uint64_t>::iterator it = addrs.begin(); it != addrs.end(); ++it)
        d.symbols.push_back(std::make_pair(*it, m_sym.Resolve(*it)));
    // 소스 위치는 위에서 변환하면서 채워졌다. 이 기록에 나오는 주소 것만 담는다.
    SourceList all;
    m_sym.GetSources(all);
    for (size_t i = 0; i < all.size(); i++)
        if (addrs.count(all[i].first)) d.sources.push_back(all[i]);
    for (std::set<uint32_t>::iterator it = ids.begin(); it != ids.end(); ++it)
        d.names.push_back(std::make_pair(*it, MsgName(*it)));
}

bool Monitor::SaveAll(const std::wstring& path, std::wstring& err)
{
    std::vector<MqmRecord> recs;
    m_an.CopyAll(recs);
    if (recs.empty()) {
        err = L"저장할 기록이 없습니다.";
        return false;
    }
    // 관찰하는 도중에 저장한다면 지금 멈춰 있는 처리도 파일에 담는다 (화면의 집계는 건드리지 않는다).
    if (m_running && !m_offline && !m_paused && !m_targetExited && !m_unfinishedDone) {
        MqmRecord r;
        if (UnfinishedRecord(QpcNow(), r)) recs.push_back(r);
    }
    LogData d;
    FillLog(d, recs);
    return SaveLog(path, d, err);
}

bool Monitor::LoadFile(const std::wstring& path, std::wstring& err)
{
    LogData d;
    if (!LoadLog(path, d, err)) return false;
    Stop();

    m_offline = true;
    m_paused = false;
    m_targetExited = false;
    m_pid = d.pid;
    m_tid = d.tid;
    m_bits = (int)d.bits;
    m_exe = d.exe;
    if (d.thrWaitMs || d.thrDurMs > 0) {
        AutoLock lk(m_lock);
        m_cfg.thrWaitMs = d.thrWaitMs;
        m_cfg.thrDurMs = d.thrDurMs;
        m_an.SetThresholds(d.thrWaitMs, d.thrDurMs);
    }
    for (size_t i = 0; i < d.names.size(); i++) AddMsgName(d.names[i].first, d.names[i].second);
    m_sym.SetOffline(d.modules, d.symbols, d.sources);

    // 시계열이 파일 전체를 담도록 기준 시각을 첫 레코드에 맞춘다.
    uint64_t base = d.baseQpc;
    uint64_t wall = d.baseWall;
    if (!d.recs.empty()) {
        uint64_t first = d.recs[0].qpc;
        for (size_t i = 1; i < d.recs.size(); i++)
            if (d.recs[i].qpc < first) first = d.recs[i].qpc;
        if (first > base) {
            wall += (uint64_t)((double)(first - base) * 10000000.0 / (double)d.qpcFreq);
            base = first;
        }
    }
    m_an.Reset(d.qpcFreq, base, wall, d.recs.size() + 1000);
    if (!d.recs.empty()) m_an.Add(d.recs.data(), d.recs.size(), 0);
    uint64_t dummy;
    m_an.TakeTrigger(dummy);
    return true;
}

void Monitor::TakeCaptures(std::vector<std::wstring>& out)
{
    AutoLock lk(m_lock);
    out.swap(m_captures);
    m_captures.clear();
}

LiveStatus Monitor::GetStatus()
{
    LiveStatus s;
    memset(&s, 0, sizeof(s));
    s.running = m_running;
    s.targetExited = m_targetExited;
    s.paused = m_paused;
    s.offline = m_offline;
    s.captureCount = m_capCount;
    s.capturePending = m_capPending;
    MqmHeader* h = m_running ? m_sess.Header() : NULL;
    if (h) {
        uint64_t now = QpcNow();
        s.hookMask = h->hookMask;
        s.dequeueCount = (uint64_t)ReadI64(&h->dequeueCount);
        s.postCount = (uint64_t)ReadI64(&h->postCount);
        s.postFail = (uint64_t)ReadI64(&h->postFailCount);
        if (!m_targetExited && h->curActive) {
            s.curActive = true;
            s.curMessage = h->curMessage;
            s.curHwnd = h->curHwnd;
            uint64_t start = (uint64_t)ReadI64(&h->curStartQpc);
            s.curElapsedMs = now > start ? m_an.TicksToMs(now - start) : 0.0;
        }
        s.queueFull = m_queueFull;
        s.getMsgHook = m_sess.GetMsgHookOn();
        s.sampleCount = (uint64_t)ReadI64(&m_sampleCount);
        s.sampleSumStopUs = (uint64_t)ReadI64(&m_sampleSumStopUs);
        s.sampleMaxStopUs = (uint32_t)m_sampleMaxStopUs;
        AutoLock lk(m_lock);
        if (!m_probes.empty() && !m_targetExited) {
            const ProbeOut& po = m_probes.front();
            s.probePending = true;
            s.probePendingMs = now > po.postQpc ? m_an.TicksToMs(now - po.postQpc) : 0.0;
            s.probePendingDequeued = (int64_t)s.dequeueCount - po.postCount;
        }
    }
    return s;
}

}  // namespace mqm
