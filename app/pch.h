// pch.h - MFC 앱의 모든 소스가 가장 먼저 포함하는 헤더 (프로젝트 설정에서 강제 포함)
// core/*.cpp도 이 프로젝트 안에서는 MFC 헤더를 먼저 포함해야 CRT와 MFC의 new/delete가 충돌하지 않는다.
#pragma once

#ifndef VC_EXTRALEAN
#define VC_EXTRALEAN
#endif

#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#define _ATL_CSTRING_EXPLICIT_CONSTRUCTORS

#include <afxwin.h>
#include <afxext.h>
#include <afxcmn.h>
#include <afxdlgs.h>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#include <shellapi.h>
#include <stdlib.h>
