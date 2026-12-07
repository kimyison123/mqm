// DemoDlg.h - 조작판: 시나리오 시작/정지와 현황 표시.
// 대상 창과 다른 스레드에서 돌기 때문에 대상 창의 큐가 밀려도 계속 반응한다.
#pragma once

#include "Demo.h"
#include "DashWnd.h"

class CDemoDlg : public CDialog
{
public:
    CDemoDlg();

    void OnTargetReady();            // 대상 창이 만들어진 뒤 한 번 부른다
    void RunScenario(LPCWSTR name, int delaySec = 0);  // flood, burst, slow, sent, idle, self, mix

protected:
    virtual BOOL OnInitDialog();
    virtual void OnOK() {}       // Enter로 닫히지 않게 한다
    virtual void OnCancel();     // ESC = 모두 정지
    virtual void PostNcDestroy();

    afx_msg void OnClose();
    afx_msg void OnDestroy();
    afx_msg void OnTimer(UINT_PTR nIDEvent);
    afx_msg void OnFloodRun();
    afx_msg void OnBurstSend();
    afx_msg void OnSlowRun();
    afx_msg void OnSentRun();
    afx_msg void OnIdleRun();
    afx_msg void OnSelfRun();
    afx_msg void OnStopAll();
    afx_msg void OnReset();
    DECLARE_MESSAGE_MAP()

private:
    void Toggle(Scenario sc);
    void ReadParams();
    int  ReadInt(UINT id, int lo, int hi);
    void RefreshUi();
    void Log(const CString& text, bool continued = false);

    CDashWnd m_dash;
    CListBox m_events;
    int   m_duration;
    CString m_pending;  // 조금 뒤에 시작할 시나리오 (명령줄)
    int   m_selfCount;
    DWORD m_lastRefresh;
    DWORD m_latShown;

    // 초당 건수
    DWORD  m_rateTick;
    LONG64 m_ratePosted, m_rateProcessed;
    double m_postRate, m_procRate;

    // 상태 변화 감지
    bool   m_prevOn[SC_COUNT];
    LONG64 m_prevFail;
    bool   m_failEpisode;
    LONG64 m_failEpisodeStart;
    DWORD  m_lastFailTick;
    bool   m_drainLogged;
};
