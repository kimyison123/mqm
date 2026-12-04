// Demo.h - 데모 응용 프로그램과 시나리오 상태
//
// 창이 둘이고 UI 스레드도 둘이다.
//  - 대상 창 (CTargetThread): 시나리오가 메시지를 보내는 곳. mqm은 이 창의 스레드에 연결한다.
//  - 조작판 (메인 스레드): 버튼과 현황판. 대상 창의 큐가 아무리 밀려도 영향을 받지 않으므로
//    언제든 정지하거나 끝낼 수 있다.
// 두 스레드와 작업 스레드는 아래 전역 상태만 공유한다.
#pragma once

#include "resource.h"

// 시나리오가 쓰는 메시지. post하는 메시지의 lParam은 보낸 시각(GetTickCount)이다.
#define WM_DEMO_FLOOD (WM_APP + 1)  // 폭주: WM_APP+1 ~ +4 (종류 0~3). 종류 3은 PostThreadMessage로 보낸다
#define WM_DEMO_SLOW  (WM_APP + 5)  // 느린 핸들러
#define WM_DEMO_SENT  (WM_APP + 6)  // 다른 스레드가 SendMessage로 보냄
#define WM_DEMO_SELF  (WM_APP + 7)  // 대상 스레드가 처리 중에 자기 자신에게 다시 post
#define WM_DEMO_KICK  (WM_APP + 20) // 내부용: 조작판이 SendMessage로 보내 ⑥을 시작시킨다. wParam = 건수
#define WM_DEMO_PEER  (WM_APP + 21) // 내부용: 대상 스레드가 다른 스레드의 창으로 SendMessage한다. wParam = 처리 시간(ms)

#define DEMO_FLOOD_KINDS   4
#define DEMO_FLOOD_THREADS 8

#define DEMO_QUEUE_LIMIT 10000      // 스레드당 posted 메시지 한도 (Windows 기본값)
#define DEMO_TARGET_CLASS L"MqmDemoTarget"

enum Scenario { SC_FLOOD = 0, SC_SLOW, SC_SENT, SC_IDLE, SC_SELF, SC_COUNT };
enum StopReason { STOP_USER = 0, STOP_AUTO };
// ③ 느린 핸들러가 멈추는 방식. 메시지의 wParam으로 전한다.
//  - Sleep, CPU 계산: 대상 스레드 혼자 시간을 쓴다.
//  - 임계 영역, 뮤텍스: 다른 스레드가 쥐고 있어서 풀릴 때까지 기다린다.
//  - 이벤트: 다른 스레드가 신호를 줄 때까지 기다린다.
//  - SendMessage: 다른 스레드의 창이 처리를 끝낼 때까지 기다린다.
enum SlowHow { SLOW_SLEEP = 0, SLOW_CPU, SLOW_CS, SLOW_MUTEX, SLOW_EVENT, SLOW_SEND, SLOW_HOW_COUNT };

struct DemoState {
    HWND  hwndTarget;                    // 대상 창
    DWORD targetTid;                     // 대상 창의 UI 스레드
    RECT  targetRect;                    // 대상 창을 띄울 위치 (화면 좌표)
    HANDLE targetReady;                  // 대상 창이 만들어지면 신호

    volatile LONG quit;
    volatile LONG on[SC_COUNT];
    volatile LONG stopAt[SC_COUNT];      // GetTickCount 기준, 0 = 자동 정지 없음
    volatile LONG stopReason[SC_COUNT];
    volatile LONG drain;                 // 큐에 남은 메시지를 처리 시간 없이 비우는 중

    volatile LONG floodRate;             // 건/초 (모든 스레드 합계)
    volatile LONG floodThreads;          // 보내는 스레드 수 (1 ~ DEMO_FLOOD_THREADS)
    volatile LONG floodKinds;            // 메시지 종류 수 (1 ~ DEMO_FLOOD_KINDS)
    volatile LONG floodCostUs;           // 건당 처리 시간 (마이크로초)
    volatile LONG slowMs, slowPeriodMs;
    volatile LONG slowHow;               // SlowHow
    CRITICAL_SECTION slowCs;             // 아래 셋은 프로그램이 시작할 때 만든다
    HANDLE slowMutex, slowEvent;
    HWND   hwndPeer;                     // 다른 스레드의 창 (SLOW_SEND가 여기로 보낸다)
    volatile LONG sentMs, sentPeriodMs;
    volatile LONG idleMs;

    volatile LONG64 posted;              // post 성공 (폭주, 한꺼번에 보내기, 자기 자신에게 post)
    volatile LONG64 postFail;            // post 실패
    volatile LONG64 processed;           // 위 메시지 중 처리한 수
    volatile LONG64 slowDone, sentDone, idleDone;
    volatile LONG   lastError;           // 마지막 실패의 GetLastError()

    // 대상 스레드가 쓰고 조작판이 읽는다.
    volatile LONG latWindowMax;          // 조작판이 읽어 간 뒤로 처리한 메시지의 최대 대기 시간 (ms)
    volatile LONG latWindowAny;
    volatile LONG latMax;
    volatile LONG beat;                  // 대상 창이 WM_TIMER를 받을 때마다 1 증가
    volatile LONG lastBeatTick;
};

extern DemoState g_demo;

LONG64 DemoRead(volatile LONG64* v);
bool   DemoPostFlood(int kind);               // 어느 스레드에서나 호출 가능. kind = 0 ~ 3
bool   DemoPostSelf();                        // 대상 스레드가 자기 자신에게 post
double DemoFloodShare(int index, int threads); // 폭주 스레드 index가 맡는 비율 (합계 1)
void   DemoStart(Scenario sc, int durationSec);
void   DemoStop(Scenario sc, StopReason why);
void   DemoStopAll();                         // 남은 메시지는 바로 비운다
void   DemoResetCounters();
const wchar_t* DemoScenarioName(Scenario sc);
const wchar_t* DemoSlowHowName(int how);

class CDemoApp : public CWinApp
{
public:
    CDemoApp();
    virtual BOOL InitInstance();
    virtual int  ExitInstance();

private:
    CWinThread* m_target;
    HANDLE m_threads[4 + DEMO_FLOOD_THREADS];
};

extern CDemoApp theApp;
