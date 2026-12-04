// mqmcli - 콘솔용 모니터. GUI 없이 연결해서 초 단위 요약과 최종 집계를 출력한다.
//
//   mqmcli list
//   mqmcli attach <pid> [tid] [--sec N] [--post] [--sent] [--sysloops] [--nosample] [--noprobe] [--queue]
//                              [--thr-wait ms] [--thr-dur ms] [--save 파일] [--nocapture] [--graph 접두어]
//   mqmcli load <파일> [--graph 접두어]
//
// --graph: 끝날 때 그래프를 보기 방식마다 그림 파일(접두어-N-이름.bmp)로 저장한다. 앱과 같은 코드로 그린다.
#include <windows.h>
#include <stdio.h>
#include <shellapi.h>
#include <algorithm>
#include "../../core/monitor.h"
#include "../../core/targets.h"
#include "../../core/msgnames.h"
#include "../../core/format.h"
#include "../../core/hotspots.h"
#include "../../core/diagnose.h"
#include "../../core/waitinfo.h"
#include "../../core/graphview.h"

using namespace mqm;

static void Out(const std::wstring& s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), NULL, 0, NULL, NULL);
    std::string u(n, 0);
    if (n) WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &u[0], n, NULL, NULL);
    fwrite(u.data(), 1, u.size(), stdout);
    fflush(stdout);
}

// 예기치 않게 죽으면 어디서 죽었는지 남긴다 (모듈 기준 주소라 맵/PDB로 찾을 수 있다).
static LONG WINAPI OnCrash(EXCEPTION_POINTERS* ep)
{
    void* at = ep->ExceptionRecord->ExceptionAddress;
    HMODULE mod = NULL;
    wchar_t name[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)at, &mod) && mod)
        GetModuleFileNameW(mod, name, MAX_PATH);
    const wchar_t* base = wcsrchr(name, L'\\');
    char line[512];
    int n = _snprintf(line, sizeof(line), "\nmqmcli crashed: code 0x%08lX at %ls+0x%IX (thread %lu)\n",
                      (unsigned long)ep->ExceptionRecord->ExceptionCode, base ? base + 1 : name,
                      (size_t)((char*)at - (char*)mod), (unsigned long)GetCurrentThreadId());
    if (n > 0) {
        fwrite(line, 1, (size_t)n, stdout);
        fflush(stdout);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

static bool ByTotalDur(const MsgStat& a, const MsgStat& b) { return a.sumDur > b.sumDur; }
static bool ByCount(const PostStat& a, const PostStat& b) { return a.count > b.count; }

static bool ByHotCount(const HotSpot& a, const HotSpot& b) { return a.count > b.count; }

static std::wstring BaseOf(const std::wstring& path)
{
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// 스택을 한 줄씩 출력한다 (인라인된 함수는 펼치고 mqm 자신의 훅 프레임은 뺀다).
static void PrintStack(SymbolResolver& sym, const std::vector<uint64_t>& stack, const wchar_t* indent)
{
    int shown = 0;
    for (size_t k = 0; k < stack.size(); k++) {
        if (stack[k] == 0 || sym.IsHookFrame(stack[k])) continue;
        SourceChain chain;
        if (sym.GetSource(stack[k], chain)) {
            for (size_t c = 0; c < chain.size(); c++)
                Out(Fmt(L"%ls#%-2d %ls\n", indent, shown++, chain[c].text.c_str()));
        } else {
            Out(Fmt(L"%ls#%-2d %ls\n", indent, shown++, sym.Resolve(stack[k]).c_str()));
        }
    }
}

// 오래 걸린 처리 도중에 채집한 스택을 "어느 줄에서 붙잡혀 있었나"로 모아 출력한다.
static void PrintHotSpots(Monitor& mon)
{
    Analyzer& an = mon.Data();
    HotSpotTable table;
    table.Update(an, mon.Symbols());
    if (table.Total() == 0) return;
    std::vector<HotSpot> hot = table.Items();
    std::sort(hot.begin(), hot.end(), ByHotCount);
    Out(Fmt(L"\n== 지연 지점 (오래 걸린 처리 도중에 채집한 호출 스택 %ls개) ==\n", FmtCount(table.Total()).c_str()));
    for (size_t i = 0; i < hot.size() && i < 10; i++) {
        const HotSpot& h = hot[i];
        std::wstring where = h.file.empty() ? std::wstring(L"(소스 정보 없음)")
                                            : Fmt(L"%ls:%u", BaseOf(h.file).c_str(), (unsigned)h.line);
        Out(Fmt(L"%6ls개 %5.1f%%  %ls  %ls\n", FmtCount(h.count).c_str(), h.count * 100.0 / (double)table.Total(),
                h.func.c_str(), where.c_str()));
        std::wstring stall = StallText(h.stall);
        if (!stall.empty()) Out(L"    멈춘 방식: " + stall + L"\n");
        if (i < 3 && !h.seqs.empty()) {
            StackSample s;
            if (an.GetSample(h.seqs.back(), s)) {
                Out(Fmt(L"    마지막 표본 (%ls, 시작한 지 %.0f ms째):\n", an.WallTime(s.qpc).c_str(),
                        s.qpc > s.startQpc ? an.TicksToMs(s.qpc - s.startQpc) : 0.0));
                PrintStack(mon.Symbols(), s.frames, L"      ");
            }
        }
        // UI 스레드가 기다리던 것을 다른 스레드가 쥐고 있었다면, 그 스레드가 같은 순간에 하고 있던 일
        for (size_t k = h.seqs.size(); k-- > 0 && k + 20 >= h.seqs.size();) {
            StackSample s;
            if (!an.GetSample(h.seqs[k], s) || s.ownerFrames.empty()) continue;
            Out(Fmt(L"    그때 UI 스레드를 막고 있던 스레드 %u (%ls):\n", s.ownerTid, an.WallTime(s.qpc).c_str()));
            PrintStack(mon.Symbols(), s.ownerFrames, L"      ");
            break;
        }
    }
}

// 큐가 밀린 구간과 자동으로 판정한 원인
static void PrintIncidents(Monitor& mon)
{
    Analyzer& an = mon.Data();
    std::vector<Bucket> series;
    uint64_t first = 0;
    an.GetSeries(36000, series, first);
    uint32_t thrWait = 200;
    double thrDur = 50.0;
    an.GetThresholds(thrWait, thrDur);
    std::vector<Incident> inc;
    FindIncidents(series, first, thrWait, thrDur, NULL, inc);
    Out(Fmt(L"\n== 밀린 구간 (대기 %u ms 이상, 원인 자동 판정) %u곳 ==\n", thrWait, (unsigned)inc.size()));
    for (size_t i = 0; i < inc.size(); i++) {
        const Incident& in = inc[i];
        Out(Fmt(L"[%ls] %ls부터 %.1f초, 최대 대기 %u ms: %ls\n", CauseName(in.cause), an.WallTime(an.BucketQpc(in.b0)).c_str(),
                (double)(in.b1 - in.b0) * kBucketMs / 1000.0, in.maxWaitMs, DescribeIncident(an, in).c_str()));
        Out(Fmt(L"    스레드 시간: 짧은 처리 %.0f%%, 느린 처리 %.0f%%, 펌프 안 %.0f%%, 펌프 밖 %.0f%%   호출 스택 표본 %u개\n",
                in.shortPct, in.slowPct, in.sentPct, in.gapPct,
                (unsigned)an.CountSamplesIn(an.BucketQpc(in.b0), an.BucketQpc(in.b1))));
        // 멈춘 방식: 구간 전체의 CPU 사용 비율과, 표본에서 본 기다리던 대상
        std::vector<StackSample> samples;
        an.GetSamplesIn(an.BucketQpc(in.b0), an.BucketQpc(in.b1), samples);
        StallSummary sum;
        SummarizeStall(mon.Symbols(), samples, sum);
        std::wstring how = StallText(in.cpuOfBusyPct, sum);
        if (!how.empty()) Out(L"    멈춘 방식: " + how + L"\n");
    }
}

// 그래프를 그림 파일로 저장한다 (보기 방식마다 하나, 마우스를 올린 모습도 하나씩).
static void SaveGraphs(Monitor& mon, const std::wstring& prefix, int w, int h)
{
    BITMAPINFO bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!dc || !bmp || !bits) {
        Out(L"그래프를 그릴 비트맵을 만들지 못했습니다.\n");
        return;
    }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    // 글꼴은 앱(시스템 메시지 글꼴)과 비슷하게. 한글 글꼴이 다른 환경에서는 MQM_GRAPH_FONT로 바꾼다.
    wchar_t face[LF_FACESIZE] = L"Malgun Gothic";
    GetEnvironmentVariableW(L"MQM_GRAPH_FONT", face, LF_FACESIZE);
    HFONT font = CreateFontW(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
    const wchar_t* names[GV_COUNT] = {L"cause", L"flow", L"timeline", L"bymsg"};
    RECT rc = {0, 0, w, h};
    for (int mode = 0; mode < GV_COUNT; mode++) {
        for (int tip = 0; tip < 2; tip++) {
            GraphView gv;
            gv.SetMode(mode);
            gv.SetRangeSec(0);
            gv.Update(mon.Data(), NULL);
            if (tip) {
                gv.Draw(dc, rc, font, 96);  // 배치가 정해져야 마우스 위치를 해석할 수 있다
                if (mode == GV_TIMELINE) {
                    // 전체 구간 띠의 가운데쯤을 눌러 그곳을 확대하고, 처음 만나는 블록에 마우스를 올린다.
                    gv.Click(w * 55 / 100, 30);
                    gv.Update(mon.Data(), NULL);
                    gv.Draw(dc, rc, font, 96);
                    bool found = false;
                    for (int y = h * 12 / 100; y < h * 75 / 100 && !found; y += 8) {
                        for (int x = 60; x < w - 20 && !found; x += 3) {
                            if (gv.Click(x, y).kind != GraphHit::SPAN) continue;
                            gv.SetHover(x, y);
                            found = true;
                        }
                    }
                } else {
                    gv.SetHover(w * 55 / 100, h * 60 / 100);
                }
            }
            gv.Draw(dc, rc, font, 96);
            GdiFlush();
            std::wstring path = Fmt(L"%ls-%d-%ls%ls.bmp", prefix.c_str(), mode + 1, names[mode], tip ? L"-tip" : L"");
            HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (f == INVALID_HANDLE_VALUE) {
                Out(L"그래프 저장 실패: " + path + L"\n");
                continue;
            }
            BITMAPFILEHEADER fh;
            ZeroMemory(&fh, sizeof(fh));
            fh.bfType = 0x4D42;
            fh.bfOffBits = sizeof(fh) + sizeof(bi.bmiHeader);
            fh.bfSize = fh.bfOffBits + (DWORD)w * (DWORD)h * 4;
            DWORD wr = 0;
            WriteFile(f, &fh, sizeof(fh), &wr, NULL);
            WriteFile(f, &bi.bmiHeader, sizeof(bi.bmiHeader), &wr, NULL);
            WriteFile(f, bits, (DWORD)w * (DWORD)h * 4, &wr, NULL);
            CloseHandle(f);
            Out(L"그래프 저장: " + path + L"\n");
        }
    }
    SelectObject(dc, oldBmp);
    DeleteObject(font);
    DeleteObject(bmp);
    DeleteDC(dc);
}

static void PrintSummary(Monitor& mon)
{
    Analyzer& an = mon.Data();
    Totals t = an.GetTotals();
    double span = t.lastQpc > t.firstQpc ? an.TicksToMs(t.lastQpc - t.firstQpc) : 0.0;
    Out(Fmt(L"\n== 요약 ==\n레코드 %ls건 (Posted %ls, Sent %ls, Post 호출 %ls, 펌프 밖 %ls, 프로브 %ls), 유실 %ls건\n",
            FmtCount(t.records).c_str(), FmtCount(t.msgCount).c_str(), FmtCount(t.sentCount).c_str(),
            FmtCount(t.postCount).c_str(), FmtCount(t.gapCount).c_str(), FmtCount(t.probeCount).c_str(),
            FmtCount(t.lost).c_str()));
    Out(Fmt(L"구간 %.1f초, 최대 대기 %u ms, 최대 처리 %ls ms, 최대 큐 깊이 %d, 임계 초과 %ls건, post 실패 %ls건 (한도 초과 %ls건)\n",
            span / 1000.0, t.maxWaitMs, FmtMs(an.TicksToMs(t.maxDur)).c_str(), t.maxDepth,
            FmtCount(t.overCount).c_str(), FmtCount(t.postFail).c_str(), FmtCount(t.postQuota).c_str()));

    std::vector<MsgStat> stats;
    an.GetStats(stats);
    std::sort(stats.begin(), stats.end(), ByTotalDur);
    Out(L"\n== 메시지별 집계 (누적 처리 시간순) ==\n");
    Out(L"종류     메시지                              건수   평균(ms)   최대(ms)   누적(ms)  점유%  평균대기  최대대기\n");
    for (size_t i = 0; i < stats.size() && i < 25; i++) {
        const MsgStat& s = stats[i];
        std::wstring name = s.type == MQM_REC_GAP ? L"(메시지 없음)" : MsgName(s.message);
        if (s.type == MQM_REC_GAP && s.message == MQM_GAP_INPUMP) name = L"(펌프 호출 안에서 지연)";
        double sum = an.TicksToMs(s.sumDur);
        Out(Fmt(L"%-8ls %-32ls %8ls %10ls %10ls %10.1f %5.1f %9.1f %9u\n", TypeName(s.type, s.message).c_str(), name.c_str(),
                FmtCount(s.count).c_str(), FmtMs(sum / (double)s.count).c_str(),
                FmtMs(an.TicksToMs(s.maxDur)).c_str(), sum, span > 0 ? sum * 100.0 / span : 0.0,
                s.type == MQM_REC_MSG ? (double)s.sumWait / (double)s.count : 0.0, s.maxWait));
    }

    std::vector<PostStat> posts;
    an.GetPostStats(posts);
    QueueSnapshot snap;
    an.GetQueueSnapshot(0, snap);
    if (snap.atQpc != 0 || snap.liveKnown) {
        // 마지막 시점: 대상이 센 post 수로 추정한 그때 큐의 모습. 과거 시점: 꺼낸 기록으로 되짚은 값 (큐 대기 시간만큼 과거).
        std::wstring head = L"\n== 큐 내용 (";
        if (snap.liveKnown)
            head += Fmt(L"마지막 시점 추정 %ls건%ls", FmtCount((uint64_t)snap.liveTotal).c_str(),
                        snap.liveExact ? L"" : L" 이상");
        if (snap.atQpc != 0)
            head += Fmt(L"%ls%ls 시점에는 %ls건", snap.liveKnown ? L" / " : L"", an.WallTime(snap.atQpc).c_str(),
                        FmtCount(snap.total).c_str());
        Out(head + L") ==\n");
        for (size_t i = 0; i < snap.items.size() && i < 10; i++) {
            const QueueItem& q = snap.items[i];
            double oldest = q.count ? an.TicksToMs(snap.atQpc - q.oldestPostQpc) : 0.0;
            std::wstring name = q.message == MQM_POSTCNT_OTHER ? std::wstring(L"(그 밖의 메시지)") : MsgName(q.message);
            Out(Fmt(L"%-28ls 마지막 시점 추정 %8ls건   과거 시점 %8ls건 (가장 오래 기다린 것 %6.0f ms)\n", name.c_str(),
                    snap.liveKnown ? FmtCount((uint64_t)q.liveCount).c_str() : L"-", FmtCount(q.count).c_str(), oldest));
        }
    }

    if (!posts.empty()) {
        std::sort(posts.begin(), posts.end(), ByCount);
        Out(L"\n== 송신자별 집계 (건수순) ==\n");
        for (size_t i = 0; i < posts.size() && i < 20; i++) {
            const PostStat& p = posts[i];
            Out(Fmt(L"%-28ls 스레드 %-6u %8ls건 실패 %ls\n", MsgName(p.message).c_str(), p.tid,
                    FmtCount(p.count).c_str(), FmtCount(p.fail).c_str()));
            // 호출 스택 (위가 PostMessage를 부른 곳). 인라인된 함수는 안쪽부터 한 줄씩 펼친다.
            std::vector<uint64_t> stack;
            mon.Data().GetStack(p.c0, p.c1, p.c2, stack);
            int no = 0;
            for (size_t k = 0; k < stack.size(); k++) {
                if (mon.Symbols().IsHookFrame(stack[k])) continue;  // mqm 자신의 훅 프레임
                SourceChain chain;
                if (mon.Symbols().GetSource(stack[k], chain)) {
                    for (size_t c = 0; c < chain.size(); c++)
                        Out(Fmt(L"    #%-2d %ls\n", no++, (chain[c].text.empty() ? mon.Symbols().Resolve(stack[k]) : chain[c].text).c_str()));
                } else {
                    Out(Fmt(L"    #%-2d %ls\n", no++, mon.Symbols().Resolve(stack[k]).c_str()));
                }
            }
        }
    }
    PrintIncidents(mon);
    PrintHotSpots(mon);
}

static int CmdList()
{
    std::vector<TargetWindow> list;
    EnumTargets(list);
    Out(L"   PID    TID 비트 실행 파일               창 제목\n");
    for (size_t i = 0; i < list.size(); i++) {
        const TargetWindow& t = list[i];
        Out(Fmt(L"%6u %6u %4ls %-22ls %ls\n", t.pid, t.tid, t.bitsKnown ? (t.is64 ? L"64" : L"32") : L"?",
                t.exe.c_str(), t.title.c_str()));
    }
    return 0;
}

static int CmdLoad(const std::wstring& path, const std::wstring& graph)
{
    Monitor mon;
    std::wstring err;
    if (!mon.LoadFile(path, err)) {
        Out(L"오류: " + err + L"\n");
        return 1;
    }
    Out(Fmt(L"파일: %ls\n대상: %ls (pid %u, tid %u, %d비트)\n", path.c_str(), mon.TargetExe().c_str(), mon.Pid(),
            mon.Tid(), mon.Bits()));
    PrintSummary(mon);
    if (!graph.empty()) SaveGraphs(mon, graph, 1200, 420);
    return 0;
}

static int CmdAttach(int argc, wchar_t** argv)
{
    DWORD pid = 0, tid = 0;
    int sec = 10;
    MonitorConfig cfg;
    std::wstring savePath, graph;
    bool showQueue = false;
    for (int i = 2; i < argc; i++) {
        std::wstring a = argv[i];
        if (a == L"--sec" && i + 1 < argc) sec = _wtoi(argv[++i]);
        else if (a == L"--queue") showQueue = true;
        else if (a == L"--post") cfg.opt.postTrace = true;
        else if (a == L"--sent") cfg.opt.sent = true;
        else if (a == L"--nosent") cfg.opt.sent = false;
        else if (a == L"--sysloops") cfg.opt.sysLoops = true;
        else if (a == L"--nosample") cfg.sampleStacks = false;
        else if (a == L"--noprobe") cfg.probeIntervalMs = 0;
        else if (a == L"--nocapture") cfg.autoCapture = false;
        else if (a == L"--thr-wait" && i + 1 < argc) cfg.thrWaitMs = (uint32_t)_wtoi(argv[++i]);
        else if (a == L"--thr-dur" && i + 1 < argc) cfg.thrDurMs = _wtof(argv[++i]);
        else if (a == L"--save" && i + 1 < argc) savePath = argv[++i];
        else if (a == L"--graph" && i + 1 < argc) graph = argv[++i];
        else if (a == L"--capdir" && i + 1 < argc) cfg.captureDir = argv[++i];
        else if (a == L"--pre" && i + 1 < argc) cfg.preSec = _wtoi(argv[++i]);
        else if (a == L"--post-sec" && i + 1 < argc) cfg.postSec = _wtoi(argv[++i]);
        else if (!pid) pid = (DWORD)_wtoi(argv[i]);
        else if (!tid) tid = (DWORD)_wtoi(argv[i]);
    }
    if (!pid) {
        Out(L"pid가 필요합니다.\n");
        return 2;
    }
    if (!tid) {
        std::vector<TargetWindow> list;
        EnumTargets(list);
        for (size_t i = 0; i < list.size(); i++)
            if (list[i].pid == pid) { tid = list[i].tid; break; }
        if (!tid) {
            Out(L"이 프로세스에서 보이는 창을 가진 스레드를 찾지 못했습니다. tid를 직접 지정하세요.\n");
            return 2;
        }
    }
    LoadUserMsgNames(ExeDir() + L"mqm_messages.txt");

    Monitor mon;
    std::wstring err;
    if (!mon.Start(pid, tid, cfg, err)) {
        Out(L"연결 실패: " + err + L"\n");
        return 1;
    }
    Out(Fmt(L"연결됨: %ls (pid %u, tid %u), 후킹 상태 0x%02X, WH_GETMESSAGE 훅 %ls, Sent 훅 %ls\n",
            mon.TargetExe().c_str(), pid, tid, mon.GetStatus().hookMask,
            mon.GetStatus().getMsgHook ? L"유지" : L"걷어 냄", cfg.opt.sent ? L"켬" : L"끔"));
    if (!mon.Warning().empty()) Out(L"경고: " + mon.Warning() + L"\n");
    Out(L" 초   꺼냄/s  post/s  최대대기(ms)  최대처리(ms)  점유%  Sent%  밖%  큐깊이  지금큐  처리 중\n");

    for (int s = 0; s < sec; s++) {
        Sleep(1000);
        LiveStatus st = mon.GetStatus();
        std::vector<Bucket> series;
        uint64_t first = 0;
        mon.Data().GetSeries(11, series, first);
        // 마지막 칸은 아직 채워지는 중이므로 그 앞의 10칸(1초)을 본다.
        uint32_t dq = 0, posted = 0, maxWait = 0, maxDur = 0;
        uint64_t busy = 0, sent = 0, gap = 0;
        int depth = -1;
        size_t n = series.size() > 1 ? series.size() - 1 : 0;
        for (size_t i = 0; i < n; i++) {
            const Bucket& b = series[i];
            dq += b.dequeued;
            posted += b.posted;
            if (b.maxWaitMs > maxWait) maxWait = b.maxWaitMs;
            if (b.maxDurUs > maxDur) maxDur = b.maxDurUs;
            busy += b.busyUs;
            sent += b.sentUs;
            gap += b.gapUs;
        }
        // 프로브 결과는 큐 지연만큼 늦게 도착하므로 가장 최근에 받은 값을 쓴다.
        depth = mon.Data().GetTotals().lastDepth;
        double window = n ? (double)n * kBucketMs * 1000.0 : 1.0;  // us
        std::wstring cur = st.curActive ? Fmt(L"%ls %.0fms", MsgName(st.curMessage).c_str(), st.curElapsedMs)
                                        : std::wstring(L"-");
        if (st.targetExited) cur = L"(대상 종료)";
        // 프로브가 오래 돌아오지 않으면 그동안 꺼낸 수가 큐 깊이의 하한이다.
        std::wstring depthText = Fmt(L"%d", depth);
        if (st.probePending && st.probePendingMs > 500.0) {
            long long lower = st.probePendingDequeued > depth ? (long long)st.probePendingDequeued : (long long)depth;
            depthText = Fmt(L">=%lld", lower);
        }
        // 지금 큐에 있는 수 (대상이 센 post 수로 추정). 연결 전에 쌓인 것이 남아 있으면 하한이라 +를 붙인다.
        std::wstring liveText = L"-";
        int64_t liveTotal = 0;
        bool liveExact = false;
        if (mon.Data().GetLiveQueue(liveTotal, liveExact)) liveText = Fmt(L"%lld%ls", (long long)liveTotal, liveExact ? L"" : L"+");
        Out(Fmt(L"%3d %8u %7u %13u %13ls %5.1f %6.1f %4.1f %7ls %7ls  %ls\n", s + 1, dq, posted, maxWait,
                FmtMs(maxDur / 1000.0).c_str(), busy * 100.0 / window, sent * 100.0 / window,
                gap * 100.0 / window, depthText.c_str(), liveText.c_str(), cur.c_str()));
        if (showQueue) {
            // 큐 내용 추정값을 실제 값과 견주어 볼 수 있게 초마다 찍는다.
            QueueSnapshot q;
            mon.Data().GetQueueSnapshot(0, q);
            SYSTEMTIME lt;
            GetLocalTime(&lt);
            std::wstring line = Fmt(L"    [큐] %02d:%02d:%02d.%03d  ", lt.wHour, lt.wMinute, lt.wSecond, lt.wMilliseconds);
            if (q.atQpc == 0) {
                line += L"아직 알 수 없음";
            } else {
                uint64_t nowQ = QpcNow();
                line += Fmt(L"기준 %.1f초 전 합계 %u", nowQ > q.atQpc ? mon.Data().TicksToMs(nowQ - q.atQpc) / 1000.0 : 0.0,
                            q.total);
                if (q.liveKnown) line += Fmt(L" / 지금 추정 %lld%ls", (long long)q.liveTotal, q.liveExact ? L"" : L" 이상");
                for (size_t i = 0; i < q.items.size() && i < 4; i++)
                    line += Fmt(L"  [%ls %u/%lld]", MsgName(q.items[i].message).c_str(), q.items[i].count,
                                (long long)q.items[i].liveCount);
            }
            Out(line + L"\n");
        }
        if (st.targetExited) break;
    }

    // 관찰을 마친다. 아직 끝나지 않은 처리(멈춰 있는 중)를 기록에 남기고 더 받지 않는다.
    mon.MarkUnfinished();
    mon.SetPaused(true);
    std::vector<std::wstring> caps;
    mon.TakeCaptures(caps);
    if (!savePath.empty()) {
        if (mon.SaveAll(savePath, err)) Out(L"저장: " + savePath + L"\n");
        else Out(L"저장 실패: " + err + L"\n");
    }
    {
        LiveStatus st = mon.GetStatus();
        if (st.sampleCount || st.sampleSumStopUs)
            Out(Fmt(L"스택 채집: 표본 %ls개, 대상 스레드를 멈춘 시간 합계 %.2f ms (한 번에 최대 %u µs)\n",
                    FmtCount(st.sampleCount).c_str(), st.sampleSumStopUs / 1000.0, st.sampleMaxStopUs));
    }
    PrintSummary(mon);  // 심볼 변환이 필요하므로 연결을 끊기 전에 출력한다
    if (!graph.empty()) SaveGraphs(mon, graph, 1200, 420);
    mon.Stop();
    std::vector<std::wstring> more;
    mon.TakeCaptures(more);
    caps.insert(caps.end(), more.begin(), more.end());
    for (size_t i = 0; i < caps.size(); i++) Out(L"자동 기록: " + caps[i] + L"\n");
    return 0;
}

int main()
{
    SetUnhandledExceptionFilter(OnCrash);
    SetConsoleOutputCP(CP_UTF8);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 2) {
        Out(L"사용법:\n  mqmcli list\n  mqmcli attach <pid> [tid] [--sec N] [--post] [--sent] [--sysloops] [--nosample] [--noprobe] [--queue]\n"
            L"                [--thr-wait ms] [--thr-dur ms] [--save 파일] [--nocapture] [--graph 접두어]\n"
            L"  mqmcli load <파일> [--graph 접두어]\n");
        return 2;
    }
    std::wstring cmd = argv[1];
    if (cmd == L"list") return CmdList();
    if (cmd == L"load" && argc >= 3)
        return CmdLoad(argv[2], (argc >= 5 && std::wstring(argv[3]) == L"--graph") ? argv[4] : L"");
    if (cmd == L"attach") return CmdAttach(argc, argv);
    Out(L"알 수 없는 명령입니다.\n");
    return 2;
}
