#include "logfile.h"
#include <string.h>

namespace mqm {

namespace {

#pragma pack(push, 8)
struct FileHdr {
    char     magic[8];  // "MQMLOG\0\0"
    uint32_t version;
    uint32_t recordBytes;
    int64_t  qpcFreq;
    uint64_t baseQpc;
    uint64_t baseWall;
    uint32_t pid, tid, bits, thrWaitMs;
    double   thrDurMs;
    uint64_t recordCount;
    uint32_t moduleCount, symbolCount, nameCount;
    uint32_t sourceCount;  // 예전 파일은 0 (그때는 예약 칸이었다)
    wchar_t  exe[260];
};
#pragma pack(pop)

const char kMagic[8] = {'M', 'Q', 'M', 'L', 'O', 'G', 0, 0};
const uint32_t kVersion = 1;
const char kLimitTag[4] = {'Q', 'L', 'I', 'M'};  // 부가 표 뒤에 붙는 큐 한도 (예전 파일에는 없다)
const uint32_t kSourceV2 = 0x80000000u;  // sourceCount의 최상위 비트: 항목에 인라인 여부와 표시 글이 있다

void Put(std::vector<char>& b, const void* p, size_t n)
{
    const char* c = (const char*)p;
    b.insert(b.end(), c, c + n);
}
void PutStr(std::vector<char>& b, const std::wstring& s)
{
    uint32_t len = (uint32_t)s.size();
    Put(b, &len, 4);
    if (len) Put(b, s.data(), len * sizeof(wchar_t));
}

bool WriteAll(HANDLE h, const void* p, size_t n)
{
    const char* c = (const char*)p;
    while (n > 0) {
        DWORD chunk = n > (64u << 20) ? (64u << 20) : (DWORD)n;
        DWORD done = 0;
        if (!WriteFile(h, c, chunk, &done, NULL) || done == 0) return false;
        c += done;
        n -= done;
    }
    return true;
}

bool ReadAll(HANDLE h, void* p, size_t n)
{
    char* c = (char*)p;
    while (n > 0) {
        DWORD chunk = n > (64u << 20) ? (64u << 20) : (DWORD)n;
        DWORD done = 0;
        if (!ReadFile(h, c, chunk, &done, NULL) || done == 0) return false;
        c += done;
        n -= done;
    }
    return true;
}

// 메모리 버퍼에서 읽는 도우미
struct Reader {
    const char* p;
    const char* end;
    bool ok;
    bool Get(void* out, size_t n)
    {
        if (!ok || (size_t)(end - p) < n) { ok = false; return false; }
        memcpy(out, p, n);
        p += n;
        return true;
    }
    bool GetStr(std::wstring& s)
    {
        uint32_t len = 0;
        if (!Get(&len, 4)) return false;
        if (len > 4096 || (size_t)(end - p) < (size_t)len * sizeof(wchar_t)) { ok = false; return false; }
        s.resize(len);
        if (len) Get(&s[0], len * sizeof(wchar_t));
        return ok;
    }
};

}  // namespace

bool SaveLog(const std::wstring& path, const LogData& d, std::wstring& err)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"파일을 만들 수 없습니다: " + path + L"\n" + ErrText(GetLastError());
        return false;
    }
    FileHdr fh;
    memset(&fh, 0, sizeof(fh));
    memcpy(fh.magic, kMagic, 8);
    fh.version = kVersion;
    fh.recordBytes = (uint32_t)sizeof(MqmRecord);
    fh.qpcFreq = d.qpcFreq;
    fh.baseQpc = d.baseQpc;
    fh.baseWall = d.baseWall;
    fh.pid = d.pid;
    fh.tid = d.tid;
    fh.bits = d.bits;
    fh.thrWaitMs = d.thrWaitMs;
    fh.thrDurMs = d.thrDurMs;
    fh.recordCount = d.recs.size();
    fh.moduleCount = (uint32_t)d.modules.size();
    fh.symbolCount = (uint32_t)d.symbols.size();
    fh.nameCount = (uint32_t)d.names.size();
    fh.sourceCount = (uint32_t)d.sources.size() | kSourceV2;
    lstrcpynW(fh.exe, d.exe.c_str(), 260);

    std::vector<char> tail;
    for (size_t i = 0; i < d.modules.size(); i++) {
        Put(tail, &d.modules[i].base, 8);
        Put(tail, &d.modules[i].size, 4);
        PutStr(tail, d.modules[i].name);
    }
    for (size_t i = 0; i < d.symbols.size(); i++) {
        Put(tail, &d.symbols[i].first, 8);
        PutStr(tail, d.symbols[i].second);
    }
    for (size_t i = 0; i < d.names.size(); i++) {
        Put(tail, &d.names[i].first, 4);
        PutStr(tail, d.names[i].second);
    }
    for (size_t i = 0; i < d.sources.size(); i++) {
        const SourceLoc& s = d.sources[i].second;
        Put(tail, &d.sources[i].first, 8);
        Put(tail, &s.line, 4);
        Put(tail, &s.funcFirst, 4);
        Put(tail, &s.funcLast, 4);
        PutStr(tail, s.file);
        uint32_t inl = s.inlined ? 1u : 0u;
        Put(tail, &inl, 4);
        PutStr(tail, s.text);
    }
    if (d.queueLimit) {
        Put(tail, kLimitTag, 4);
        Put(tail, &d.queueLimit, 4);
    }

    bool ok = WriteAll(h, &fh, sizeof(fh));
    if (ok && !d.recs.empty()) ok = WriteAll(h, d.recs.data(), d.recs.size() * sizeof(MqmRecord));
    if (ok && !tail.empty()) ok = WriteAll(h, tail.data(), tail.size());
    DWORD e = GetLastError();
    CloseHandle(h);
    if (!ok) {
        err = L"파일에 쓸 수 없습니다: " + path + L"\n" + ErrText(e);
        DeleteFileW(path.c_str());
        return false;
    }
    return true;
}

bool LoadLog(const std::wstring& path, LogData& d, std::wstring& err)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"파일을 열 수 없습니다: " + path + L"\n" + ErrText(GetLastError());
        return false;
    }
    LARGE_INTEGER size;
    size.QuadPart = 0;
    GetFileSizeEx(h, &size);
    FileHdr fh;
    bool ok = (uint64_t)size.QuadPart >= sizeof(fh) && ReadAll(h, &fh, sizeof(fh));
    if (!ok || memcmp(fh.magic, kMagic, 8) != 0 || fh.version != kVersion ||
        fh.recordBytes != sizeof(MqmRecord)) {
        CloseHandle(h);
        err = L"mqm 기록 파일이 아니거나 버전이 다릅니다: " + path;
        return false;
    }
    uint64_t recBytes = fh.recordCount * (uint64_t)sizeof(MqmRecord);
    uint64_t remain = (uint64_t)size.QuadPart - sizeof(fh);
    if (recBytes > remain || fh.recordCount > 50000000ull) {
        CloseHandle(h);
        err = L"기록 파일이 손상되었습니다: " + path;
        return false;
    }
    d = LogData();
    d.qpcFreq = fh.qpcFreq > 0 ? fh.qpcFreq : 1;
    d.baseQpc = fh.baseQpc;
    d.baseWall = fh.baseWall;
    d.pid = fh.pid;
    d.tid = fh.tid;
    d.bits = fh.bits;
    d.thrWaitMs = fh.thrWaitMs;
    d.thrDurMs = fh.thrDurMs;
    fh.exe[259] = 0;
    d.exe = fh.exe;
    d.recs.resize((size_t)fh.recordCount);
    if (fh.recordCount) ok = ReadAll(h, d.recs.data(), (size_t)recBytes);

    std::vector<char> tail;
    uint64_t tailBytes = remain - recBytes;
    if (ok && tailBytes > 0 && tailBytes < (256u << 20)) {
        tail.resize((size_t)tailBytes);
        ok = ReadAll(h, tail.data(), tail.size());
    }
    CloseHandle(h);
    if (!ok) {
        err = L"기록 파일을 읽는 중 오류가 났습니다: " + path;
        return false;
    }

    Reader r;
    r.p = tail.data();
    r.end = tail.data() + tail.size();
    r.ok = true;
    for (uint32_t i = 0; i < fh.moduleCount && r.ok; i++) {
        ModuleInfo m;
        r.Get(&m.base, 8);
        r.Get(&m.size, 4);
        r.GetStr(m.name);
        if (r.ok) d.modules.push_back(m);
    }
    for (uint32_t i = 0; i < fh.symbolCount && r.ok; i++) {
        uint64_t addr = 0;
        std::wstring s;
        r.Get(&addr, 8);
        r.GetStr(s);
        if (r.ok) d.symbols.push_back(std::make_pair(addr, s));
    }
    for (uint32_t i = 0; i < fh.nameCount && r.ok; i++) {
        uint32_t id = 0;
        std::wstring s;
        r.Get(&id, 4);
        r.GetStr(s);
        if (r.ok) d.names.push_back(std::make_pair(id, s));
    }
    bool sourceV2 = (fh.sourceCount & kSourceV2) != 0;
    uint32_t sourceCount = fh.sourceCount & ~kSourceV2;
    for (uint32_t i = 0; i < sourceCount && r.ok; i++) {
        uint64_t addr = 0;
        SourceLoc s;
        r.Get(&addr, 8);
        r.Get(&s.line, 4);
        r.Get(&s.funcFirst, 4);
        r.Get(&s.funcLast, 4);
        r.GetStr(s.file);
        if (sourceV2) {
            uint32_t inl = 0;
            r.Get(&inl, 4);
            s.inlined = inl != 0;
            r.GetStr(s.text);
        }
        if (r.ok) d.sources.push_back(std::make_pair(addr, s));
    }
    char tag[4];
    uint32_t limit = 0;
    if (r.Get(tag, 4) && r.Get(&limit, 4) && memcmp(tag, kLimitTag, 4) == 0) d.queueLimit = limit;
    // 부가 표가 깨졌어도 레코드는 쓸 수 있으므로 성공으로 본다.
    return true;
}

}  // namespace mqm
