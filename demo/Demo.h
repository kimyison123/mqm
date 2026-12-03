// Demo.h - 데모 응용 프로그램과 시나리오 상태
//
// 시나리오는 UI 스레드의 메시지 큐에 일부러 문제를 만든다. UI 스레드가 밀려 있을 때는 버튼 입력도
// 처리되지 않으므로, 시작/정지 상태는 전역 변수에 두고 작업 스레드가 자동 정지와 ESC를 맡는다.
#pragma once

#include "resource.h"

#define WM_DEMO_FLOOD (WM_APP + 1)  // 폭주, 한꺼번에 보내기. lParam = 보낸 시각 (GetTickCount)
#define WM_DEMO_SLOW  (WM_APP + 2)  // 느린 핸들러. lParam = 보낸 시각
#define WM_DEMO_SENT  (WM_APP + 3)  // 다른 스레드가 SendMessage로 보냄

#define DEMO_QUEUE_LIMIT 10000      // 스레드당 posted 메시지 한도 (Windows 기본값)

enum Scenario { SC_FLOOD = 0, SC_SLOW, SC_SENT, SC_IDLE, SC_COUNT };
enum StopReason { STOP_USER = 0, STOP_AUTO, STOP_ESC };

struct DemoState {
    HWND hwnd;
    volatile LONG quit;
    volatile LONG on[SC_COUNT];
    volatile LONG stopAt[SC_COUNT];      // GetTickCount 기준, 0 = 자동 정지 없음
    volatile LONG stopReason[SC_COUNT];
    volatile LONG drain;                 // 큐에 남은 메시지를 처리 시간 없이 비우는 중

    volatile LONG floodRate;             // 건/초
    volatile LONG floodCostUs;           // 건당 처리 시간 (마이크로초)
    volatile LONG slowMs, slowPeriodMs;
    volatile LONG sentMs, sentPeriodMs;
    volatile LONG idleMs;

    volatile LONG64 posted;              // PostMessage 성공 (WM_DEMO_FLOOD)
    volatile LONG64 postFail;            // PostMessage 실패
    volatile LONG64 processed;           // 처리한 WM_DEMO_FLOOD
    volatile LONG64 slowDone, sentDone, idleDone;
    volatile LONG   lastError;           // 마지막 실패의 GetLastError()
};

extern DemoState g_demo;

LONG64 DemoRead(volatile LONG64* v);
bool   DemoPostFlood();                       // 어느 스레드에서나 호출 가능
void   DemoStart(Scenario sc, int durationSec);
void   DemoStop(Scenario sc, StopReason why);
void   DemoStopAll(StopReason why);           // 남은 메시지는 바로 비운다
void   DemoResetCounters();
const wchar_t* DemoScenarioName(Scenario sc);

class CDemoApp : public CWinApp
{
public:
    CDemoApp();
    virtual BOOL InitInstance();
    virtual int  ExitInstance();
    virtual BOOL OnIdle(LONG lCount);

private:
    HANDLE m_threads[2];
};

extern CDemoApp theApp;
