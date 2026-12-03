// targets.h - 연결할 수 있는 창(UI 스레드) 목록
#pragma once

#include "util.h"

namespace mqm {

struct TargetWindow {
    HWND  hwnd;
    DWORD pid, tid;
    std::wstring title;
    std::wstring cls;
    std::wstring exe;   // 파일 이름만
    bool  is64;
    bool  bitsKnown;    // 프로세스를 열지 못하면 false
    int   windowCount;  // 같은 스레드의 최상위 창 수
};

// 보이는 최상위 창을 스레드별로 하나씩 모은다 (제목이 있는 창 우선).
void EnumTargets(std::vector<TargetWindow>& out);

// 프로세스 실행 파일 경로
std::wstring ProcessPath(DWORD pid);
std::wstring BaseName(const std::wstring& path);

}  // namespace mqm
