// source.h - 소스 파일 읽기 (송신 위치를 소스 코드로 보여 주는 용도)
#pragma once

#include "util.h"

namespace mqm {

// 소스 파일을 줄 단위로 읽는다. UTF-8, UTF-16(BOM), 시스템 코드 페이지(CP949 등)를 구분하고
// 탭은 공백으로 바꾼다.
bool LoadSourceLines(const std::wstring& path, std::vector<std::wstring>& lines, std::wstring& err);

// .pdb에 적힌 경로는 빌드한 PC 기준이라 이 PC에는 없을 수 있다. 사용자가 한 번 위치를 알려 주면
// 폴더 구조가 같은 다른 파일도 찾을 수 있게 바뀐 앞부분을 기억한다.
class SourceLocator {
public:
    // 읽을 수 있는 경로를 돌려준다. 못 찾으면 빈 문자열.
    std::wstring Find(const std::wstring& original) const;
    // original 대신 chosen을 쓰라고 사용자가 알려 주었다.
    void Learn(const std::wstring& original, const std::wstring& chosen);

private:
    std::vector<std::pair<std::wstring, std::wstring> > m_map;  // 원래 앞부분 -> 바꿀 앞부분 (최근 것이 뒤)
};

}  // namespace mqm
