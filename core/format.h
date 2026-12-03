// format.h - 표시용 문자열
#pragma once

#include "util.h"
#include "../shared/mqm_shared.h"

namespace mqm {

std::wstring TypeName(uint16_t type, uint32_t message = 0);  // 레코드 종류 (GAP은 message로 두 가지를 나눈다)
std::wstring GapName(uint32_t message);      // GAP 레코드의 "메시지" 칸에 보여 줄 설명
std::wstring FmtMs(double ms);               // 크기에 따라 소수 자릿수를 조절한다
std::wstring RecNote(const MqmRecord& r);    // 플래그 설명
std::wstring HwndText(uint32_t hwnd);
std::wstring FmtCount(uint64_t n);           // 천 단위 구분

}  // namespace mqm
