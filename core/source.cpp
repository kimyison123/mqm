#include "source.h"
#include <wctype.h>

namespace mqm {

namespace {

const uint64_t kMaxSourceBytes = 64u << 20;
const int kTabWidth = 4;

bool FileExists(const std::wstring& path)
{
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool IsSep(wchar_t c)
{
    return c == L'\\' || c == L'/';
}

bool SameChar(wchar_t a, wchar_t b)
{
    if (IsSep(a) && IsSep(b)) return true;
    return towlower(a) == towlower(b);
}

bool Decode(UINT codePage, DWORD flags, const char* p, size_t n, std::wstring& out)
{
    out.clear();
    if (n == 0) return true;
    int len = MultiByteToWideChar(codePage, flags, p, (int)n, NULL, 0);
    if (len <= 0) return false;
    out.resize((size_t)len);
    return MultiByteToWideChar(codePage, flags, p, (int)n, &out[0], len) == len;
}

}  // namespace

bool LoadSourceLines(const std::wstring& path, std::vector<std::wstring>& lines, std::wstring& err)
{
    lines.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"파일을 열 수 없습니다: " + path + L"\n" + ErrText(GetLastError());
        return false;
    }
    LARGE_INTEGER size;
    size.QuadPart = 0;
    GetFileSizeEx(h, &size);
    if ((uint64_t)size.QuadPart > kMaxSourceBytes) {
        CloseHandle(h);
        err = L"파일이 너무 큽니다: " + path;
        return false;
    }
    std::vector<char> buf((size_t)size.QuadPart);
    size_t got = 0;
    while (got < buf.size()) {
        DWORD done = 0;
        if (!ReadFile(h, buf.data() + got, (DWORD)(buf.size() - got), &done, NULL) || done == 0) break;
        got += done;
    }
    CloseHandle(h);
    buf.resize(got);

    std::wstring text;
    const unsigned char* b = (const unsigned char*)buf.data();
    size_t n = buf.size();
    if (n >= 2 && b[0] == 0xFF && b[1] == 0xFE) {
        text.assign((const wchar_t*)(buf.data() + 2), (n - 2) / sizeof(wchar_t));
    } else if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) {
        Decode(CP_UTF8, 0, buf.data() + 3, n - 3, text);
    } else if (!Decode(CP_UTF8, MB_ERR_INVALID_CHARS, buf.data(), n, text)) {
        // UTF-8이 아니면 한국어(CP949)로 보고, 그것도 아니면 시스템 코드 페이지로 읽는다.
        if (!Decode(949, MB_ERR_INVALID_CHARS, buf.data(), n, text)) Decode(CP_ACP, 0, buf.data(), n, text);
    }

    std::wstring line;
    for (size_t i = 0; i <= text.size(); i++) {
        wchar_t c = i < text.size() ? text[i] : L'\n';
        if (c == L'\n') {
            if (i == text.size() && line.empty() && !lines.empty()) break;  // 파일 끝의 빈 줄은 만들지 않는다
            lines.push_back(line);
            line.clear();
        } else if (c == L'\t') {
            line.append((size_t)(kTabWidth - (int)(line.size() % kTabWidth)), L' ');
        } else if (c != L'\r' && c != 0) {
            line.push_back(c);
        }
    }
    return true;
}

std::wstring SourceLocator::Find(const std::wstring& original) const
{
    if (FileExists(original)) return original;
    for (size_t i = m_map.size(); i-- > 0;) {
        const std::wstring& from = m_map[i].first;
        if (original.size() < from.size()) continue;
        bool match = true;
        for (size_t k = 0; k < from.size() && match; k++) match = SameChar(original[k], from[k]);
        if (!match) continue;
        std::wstring candidate = m_map[i].second + original.substr(from.size());
        if (FileExists(candidate)) return candidate;
    }
    return std::wstring();
}

void SourceLocator::Learn(const std::wstring& original, const std::wstring& chosen)
{
    // 뒤에서부터 같은 부분을 찾고, 폴더 경계에 맞춘다. 적어도 파일 이름은 같아야 한다.
    size_t a = original.size(), b = chosen.size();
    while (a > 0 && b > 0 && SameChar(original[a - 1], chosen[b - 1])) {
        a--;
        b--;
    }
    while (a < original.size() && !IsSep(original[a])) {
        a++;
        b++;
    }
    if (a >= original.size()) {
        // 이름까지 다르다. 이 파일 하나만 바꿔 준다.
        m_map.push_back(std::make_pair(original, chosen));
        return;
    }
    m_map.push_back(std::make_pair(original.substr(0, a), chosen.substr(0, b)));
}

}  // namespace mqm
