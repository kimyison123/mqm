#include "targets.h"
#include "session.h"
#include <map>

namespace mqm {

std::wstring BaseName(const std::wstring& path)
{
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring ProcessPath(DWORD pid)
{
    std::wstring s;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return s;
    wchar_t buf[MAX_PATH * 2];
    DWORD n = MAX_PATH * 2;
    if (QueryFullProcessImageNameW(h, 0, buf, &n)) s.assign(buf, n);
    CloseHandle(h);
    return s;
}

namespace {

struct EnumCtx {
    std::map<DWORD, TargetWindow> byThread;
    DWORD selfPid;
};

BOOL CALLBACK EnumProc(HWND hwnd, LPARAM lp)
{
    EnumCtx* ctx = (EnumCtx*)lp;
    if (!IsWindowVisible(hwnd)) return TRUE;
    DWORD pid = 0;
    DWORD tid = GetWindowThreadProcessId(hwnd, &pid);
    if (!tid || pid == ctx->selfPid) return TRUE;

    wchar_t title[256];
    wchar_t cls[128];
    title[0] = 0;
    cls[0] = 0;
    // 응답 없는 창에서 멈추지 않도록 InternalGetWindowText를 쓴다 (메시지를 보내지 않는다).
    InternalGetWindowText(hwnd, title, 256);
    GetClassNameW(hwnd, cls, 128);

    std::map<DWORD, TargetWindow>::iterator it = ctx->byThread.find(tid);
    if (it == ctx->byThread.end()) {
        TargetWindow t;
        t.hwnd = hwnd;
        t.pid = pid;
        t.tid = tid;
        t.title = title;
        t.cls = cls;
        t.is64 = false;
        t.bitsKnown = false;
        t.windowCount = 1;
        ctx->byThread[tid] = t;
    } else {
        it->second.windowCount++;
        if (it->second.title.empty() && title[0]) {  // 제목이 있는 창을 대표로 쓴다
            it->second.hwnd = hwnd;
            it->second.title = title;
            it->second.cls = cls;
        }
    }
    return TRUE;
}

}  // namespace

void EnumTargets(std::vector<TargetWindow>& out)
{
    out.clear();
    EnumCtx ctx;
    ctx.selfPid = GetCurrentProcessId();
    EnumWindows(EnumProc, (LPARAM)&ctx);

    std::map<DWORD, std::pair<std::wstring, int> > procInfo;  // pid -> (exe, bits: 0 모름 / 32 / 64)
    for (std::map<DWORD, TargetWindow>::iterator it = ctx.byThread.begin(); it != ctx.byThread.end(); ++it) {
        TargetWindow t = it->second;
        std::map<DWORD, std::pair<std::wstring, int> >::iterator p = procInfo.find(t.pid);
        if (p == procInfo.end()) {
            std::pair<std::wstring, int> info;
            info.second = 0;
            HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, t.pid);
            if (h) {
                wchar_t buf[MAX_PATH * 2];
                DWORD n = MAX_PATH * 2;
                if (QueryFullProcessImageNameW(h, 0, buf, &n)) info.first = BaseName(std::wstring(buf, n));
                info.second = IsProcess64(h) ? 64 : 32;
                CloseHandle(h);
            }
            p = procInfo.insert(std::make_pair(t.pid, info)).first;
        }
        t.exe = p->second.first;
        t.bitsKnown = p->second.second != 0;
        t.is64 = p->second.second == 64;
        out.push_back(t);
    }
}

}  // namespace mqm
