#include "monitor.h"
#include "msgnames.h"
#include "targets.h"
#include <string.h>

#ifndef ERROR_NOT_ENOUGH_QUOTA
#define ERROR_NOT_ENOUGH_QUOTA 1816L
#endif

namespace mqm {

Monitor::Monitor()
    : m_hThread(NULL), m_hStop(NULL), m_running(false), m_offline(false), m_paused(false),
      m_targetExited(false), m_pid(0), m_tid(0), m_bits(0), m_probePending(false), m_probeId(0),
      m_probePostQpc(0), m_probePostCount(0), m_queueFull(false), m_capPending(false), m_capQpc(0),
      m_capCooldownUntil(0), m_capCount(0)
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

    m_probePending = false;
    m_probeId = 0;
    m_queueFull = false;
    m_capPending = false;
    m_capCooldownUntil = 0;
    m_capCount = 0;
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
    if (m_hThread) {
        SetEvent(m_hStop);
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
            if (batch[i].type == MQM_REC_PROBE && m_probePending && (LONG)batch[i].lParam == m_probeId) {
                m_probePending = false;
                m_queueFull = false;
            }
        }
        if (!m_paused) {
            if (!batch.empty() || lost) m_an.Add(batch.empty() ? NULL : batch.data(), batch.size(), lost);
            m_an.Tick(now);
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
            m_probePending = false;
        }

        // 3) 프로브
        MqmHeader* h = m_sess.Header();
        if (!exitSeen && h) {
            if (m_probePending) {
                // 큐 한도(10,000)보다 훨씬 많이 꺼냈는데도 안 왔으면 잃은 것으로 본다.
                int64_t dq = ReadI64(&h->dequeueCount) - m_probePostCount;
                if (dq > 30000) m_probePending = false;
            }
            DWORD tick = GetTickCount();
            if (probeMs > 0 && !m_probePending && (lastProbeTick == 0 || tick - lastProbeTick >= (DWORD)probeMs)) {
                lastProbeTick = tick ? tick : 1;
                LONG id = 0;
                DWORD e = 0;
                int64_t countBefore = ReadI64(&h->dequeueCount);
                uint64_t qpcBefore = QpcNow();
                if (m_sess.SendProbe(id, e)) {
                    m_probePending = true;
                    m_probeId = id;
                    m_probePostQpc = qpcBefore;
                    m_probePostCount = countBefore;
                } else if (e == ERROR_NOT_ENOUGH_QUOTA) {
                    // 프로브조차 넣을 수 없다 = 지금 큐가 한도까지 차 있다.
                    m_queueFull = true;
                    m_an.NoteDepth(qpcBefore, kQueueLimit);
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
    // 호출 스택의 뒷부분은 처음 한 번만 오므로 저장 구간 밖에 있을 수 있다. 알고 있는 것을 끝에 덧붙인다.
    if (!d.recs.empty()) m_an.GetStackRecords(d.recs.back().qpc, d.recs);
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
        if (r.type != MQM_REC_PROBE && r.type != MQM_REC_GAP && r.message >= 0x0400) ids.insert(r.message);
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
        if (m_probePending && !m_targetExited) {
            s.probePending = true;
            s.probePendingMs = now > m_probePostQpc ? m_an.TicksToMs(now - m_probePostQpc) : 0.0;
            s.probePendingDequeued = (int64_t)s.dequeueCount - m_probePostCount;
        }
    }
    return s;
}

}  // namespace mqm
