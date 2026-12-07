// msgnames.h - 메시지 ID를 이름으로 바꾼다
#pragma once

#include "util.h"

namespace mqm {

// 사용자 매핑 파일을 읽는다. 한 줄에 "ID 이름" 형식이며 ID는 다음 중 하나다.
//   0x8001 / 32769 / WM_USER+10 / WM_APP+1
// '#' 또는 ';'로 시작하는 줄은 주석이다. 읽은 항목 수를 돌려준다.
int LoadUserMsgNames(const std::wstring& path);

// 표시용 이름. 우선순위: 사용자 매핑 > 표준 WM_* > 등록 메시지 이름 > WM_APP+n / WM_USER+n > 0xNNNN
std::wstring MsgName(uint32_t id);

// "0x8001", "32769", "WM_USER+10", "WM_APP+1" 형태의 글자를 메시지 ID로 바꾼다.
bool ParseMsgId(const std::wstring& text, uint32_t& id);

// 로그 파일에 이름을 함께 저장하고 다시 불러오기 위한 캐시 접근
void AddMsgName(uint32_t id, const std::wstring& name);

}  // namespace mqm
