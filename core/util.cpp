#include "util.h"
#include <stdarg.h>
#include <strsafe.h>

namespace mqm {

std::wstring Fmt(const wchar_t* fmt, ...)
{
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    StringCchVPrintfW(buf, 1024, fmt, ap);
    va_end(ap);
    return std::wstring(buf);
}

std::wstring ExeDir()
{
    wchar_t path[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH * 2);
    std::wstring s(path, n);
    size_t pos = s.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L".\\";
    return s.substr(0, pos + 1);
}

std::wstring ErrText(DWORD err)
{
    wchar_t* msg = NULL;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                             FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, err, 0, (LPWSTR)&msg, 0, NULL);
    std::wstring s;
    if (n && msg) {
        s.assign(msg, n);
        while (!s.empty() && (s[s.size() - 1] == L'\r' || s[s.size() - 1] == L'\n' || s[s.size() - 1] == L' '))
            s.erase(s.size() - 1);
    }
    if (msg) LocalFree(msg);
    return Fmt(L"%ls (오류 %u)", s.c_str(), (unsigned)err);
}

}  // namespace mqm
