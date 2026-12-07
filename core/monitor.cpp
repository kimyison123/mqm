#include "monitor.h"
#include "msgnames.h"
#include "targets.h"
#include <string.h>

#ifndef ERROR_NOT_ENOUGH_QUOTA
#define ERROR_NOT_ENOUGH_QUOTA 1816L
#endif

namespace mqm {

Monitor::Monitor()
    : m_hThread(NULL), m_hStop(NULL), m_running(false), m_offline(false), m_paused(false), m_targetExited(false),
      m_pid(0), m_tid(0), m_bits(0), m_queueFull(false), m_cntOtherPrev(0), m_cntPollQpc(0), m_cntBegun(false)
{
    memset(m_cntPrev, 0, sizeof(m_cntPrev));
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
    }
    if (!m_sess.Attach(pid, tid, cfg.opt, err)) return false;

    m_offline = false;
    m_paused = false;
    m_targetExited = false;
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
    m_an.SetMarkMsg(cfg.opt.markMsg);
    m_an.SetQueueLimit(MqmPostMessageLimit());  // 대상과 같은 PC이므로 이 값이 대상에 적용되는 한도다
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
    m_seenAddrs.clear();

    m_hStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    m_hThread = CreateThread(NULL, 0, ThreadEntry, this, 0, NULL);
    if (!m_hStop || !m_hThread) {
        err = L"읽기 스레드를 만들 수 없습니다.";
        if (m_hStop) { CloseHandle(m_hStop); m_hStop = NULL; }
        m_sess.Detach();
        m_sym.Detach();
        return false;
    }
    m_running = true;
    return true;
}

void Monitor::Stop()
{
    if (m_hStop) SetEvent(m_hStop);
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
    m_an.SetMarkMsg(cfg.opt.markMsg);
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
    DWORD lastProbeTick = 0;
    bool exitSeen = false;

    for (;;) {
        DWORD w = WaitForSingleObject(m_hStop, 15);
        if (w != WAIT_TIMEOUT) break;

        int probeMs;
        {
            AutoLock lk(m_lock);
            probeMs = m_cfg.probeIntervalMs;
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
                // 큐 한도보다 훨씬 많이 꺼냈는데도 안 왔으면 잃은 것으로 본다.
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
                    m_an.NoteDepth(po.postQpc, (int32_t)m_an.QueueLimit());
                }
            }
        }

    }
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
    d.queueLimit = m_an.QueueLimit();
    d.exe = m_exe;
    d.recs.swap(recs);
    if (!d.recs.empty()) {
        // 이 구간에 센 post 수를 덧붙인다.
        uint64_t from = d.recs.front().qpc, to = d.recs.back().qpc;
        for (size_t i = 0; i < d.recs.size(); i++) {
            const MqmRecord& r = d.recs[i];
            if (r.qpc < from) from = r.qpc;
            uint64_t end = r.qpc + ((r.type == MQM_REC_MSG || r.type == MQM_REC_SENT || r.type == MQM_REC_GAP) ? r.dur : 0);
            if (end > to) to = end;
        }
        uint64_t lastQpc = d.recs.back().qpc;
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
        } else if (r.type == MQM_REC_STACK) {
            uint64_t f[MQM_STACK_PER_REC];
            MqmStackGet(&r, f);
            for (int k = 0; k < MQM_STACK_PER_REC; k++)
                if (f[k]) addrs.insert(f[k]);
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
    m_an.SetQueueLimit(d.queueLimit);  // 기록한 PC의 한도. 예전 파일에는 없으므로 그때는 기본값(10,000)
    if (!d.recs.empty()) m_an.Add(d.recs.data(), d.recs.size(), 0);
    // 구간 표시: 기록에 보낸 순간(MARK)이 들어 있으면 그 메시지로, 없으면 지금 설정한 메시지로 구간을 다시 나눈다.
    uint32_t mark = m_an.MarkMsg();
    if (!mark) {
        AutoLock lk(m_lock);
        mark = m_cfg.opt.markMsg;
    }
    m_an.SetMarkMsg(mark, true);
    return true;
}

LiveStatus Monitor::GetStatus()
{
    LiveStatus s;
    memset(&s, 0, sizeof(s));
    s.running = m_running;
    s.targetExited = m_targetExited;
    s.paused = m_paused;
    s.offline = m_offline;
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
