// util.h - 코어 공통 도구
#pragma once

#include <windows.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace mqm {

class CsLock {
public:
    CsLock() { InitializeCriticalSection(&m_cs); }
    ~CsLock() { DeleteCriticalSection(&m_cs); }
    void Lock() { EnterCriticalSection(&m_cs); }
    void Unlock() { LeaveCriticalSection(&m_cs); }
private:
    CRITICAL_SECTION m_cs;
    CsLock(const CsLock&);
    CsLock& operator=(const CsLock&);
};

class AutoLock {
public:
    explicit AutoLock(CsLock& l) : m_l(l) { m_l.Lock(); }
    ~AutoLock() { m_l.Unlock(); }
private:
    CsLock& m_l;
    AutoLock(const AutoLock&);
    AutoLock& operator=(const AutoLock&);
};

inline uint64_t QpcNow()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (uint64_t)t.QuadPart;
}

inline int64_t QpcFreq()
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f.QuadPart;
}

// x86에서도 찢어지지 않게 64비트 값을 읽는다.
inline LONG64 ReadI64(volatile LONG64* p)
{
    return InterlockedCompareExchange64(p, 0, 0);
}

// printf 형식으로 std::wstring을 만든다. 넓은 문자열 인자는 %ls를 쓴다.
std::wstring Fmt(const wchar_t* fmt, ...);

// 실행 파일이 있는 폴더 (끝에 \ 포함)
std::wstring ExeDir();

// Win32 오류 코드를 설명 문자열로 바꾼다.
std::wstring ErrText(DWORD err);

}  // namespace mqm
