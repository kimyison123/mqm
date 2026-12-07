// mqm_limit.h - 스레드당 posted 메시지 한도
#pragma once

#include <windows.h>

#define MQM_POST_LIMIT_DEFAULT 10000u  // 레지스트리에 값이 없을 때 Windows가 쓰는 값
#define MQM_POST_LIMIT_MIN     4000u   // Windows 문서(PostMessage)가 밝힌 최소값

// Windows가 큐 한도로 쓰는 레지스트리 값을 읽는다.
//   HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows : USERPostMessageLimit (REG_DWORD)
// 값이 없으면 10,000이다. 32비트 프로세스에서도 64비트 쪽 키를 읽는다 (한도를 적용하는 것은 커널이다).
inline unsigned MqmPostMessageLimit()
{
    unsigned limit = MQM_POST_LIMIT_DEFAULT;
    HKEY key = NULL;
    if (::RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Windows", 0,
                        KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS) {
        DWORD value = 0, bytes = sizeof(value), type = 0;
        if (::RegQueryValueExW(key, L"USERPostMessageLimit", NULL, &type, (LPBYTE)&value, &bytes) == ERROR_SUCCESS &&
            type == REG_DWORD && bytes == sizeof(value))
            limit = value;
        ::RegCloseKey(key);
    }
    if (limit < MQM_POST_LIMIT_MIN) limit = MQM_POST_LIMIT_MIN;
    return limit;
}
