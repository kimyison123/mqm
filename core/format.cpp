#include "format.h"

namespace mqm {

std::wstring GapName(uint32_t message)
{
    if (message == MQM_GAP_INPUMP) return L"(펌프 호출 안에서 지연: 다른 스레드가 보낸 메시지 처리 등)";
    return L"(메시지와 무관한 작업)";
}

std::wstring TypeName(uint16_t type, uint32_t message)
{
    switch (type) {
    case MQM_REC_MSG:   return L"Posted";
    case MQM_REC_SENT:  return L"Sent";
    case MQM_REC_POST:  return L"Post 호출";
    case MQM_REC_PROBE: return L"프로브";
    case MQM_REC_GAP:   return message == MQM_GAP_INPUMP ? L"펌프 안" : L"펌프 밖";
    }
    return L"?";
}

std::wstring FmtMs(double ms)
{
    if (ms < 0) ms = 0;
    if (ms < 10.0) return Fmt(L"%.3f", ms);
    if (ms < 100.0) return Fmt(L"%.2f", ms);
    return Fmt(L"%.1f", ms);
}

std::wstring RecNote(const MqmRecord& r)
{
    std::wstring s;
    if (r.type == MQM_REC_PROBE) return Fmt(L"큐 깊이 %llu", (unsigned long long)r.wParam);
    if (r.flags & MQM_F_QUOTA) s += L"큐 한도 초과로 실패 ";
    else if (r.flags & MQM_F_POSTFAILED) s += L"post 실패 ";
    if (r.flags & MQM_F_THREADPOST) s += L"PostThreadMessage ";
    else if (r.flags & MQM_F_THREADMSG) s += L"스레드 메시지 ";
    if (r.flags & MQM_F_UNFINISHED) s += L"끝나지 않음 (관찰을 마칠 때까지 돌아오지 않음) ";
    if (r.flags & MQM_F_INHANDLER) s += L"다른 메시지 처리 중 끼어듦 ";
    if (r.flags & MQM_F_NOPUMPMARK) s += L"처리 시간에 유휴 포함 가능 ";
    if (r.depth > 0 && r.type != MQM_REC_POST) s += Fmt(L"중첩 %u ", (unsigned)r.depth);
    if (!s.empty()) s.erase(s.size() - 1);
    return s;
}

std::wstring HwndText(uint32_t hwnd)
{
    if (hwnd == 0) return L"-";
    return Fmt(L"%08X", hwnd);
}

std::wstring FmtCount(uint64_t n)
{
    wchar_t raw[32];
    wsprintfW(raw, L"%I64u", n);
    std::wstring in = raw, out;
    int len = (int)in.size();
    for (int i = 0; i < len; i++) {
        out += in[i];
        int left = len - 1 - i;
        if (left > 0 && left % 3 == 0) out += L',';
    }
    return out;
}

}  // namespace mqm
