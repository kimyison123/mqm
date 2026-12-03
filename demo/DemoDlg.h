// DemoDlg.h - 데모 메인 창: 시나리오 조작, 메시지 처리기, 현황 갱신
#pragma once

#include "Demo.h"
#include "DashWnd.h"

class CDemoDlg : public CDialog
{
public:
    CDemoDlg();

    void RunScenario(LPCWSTR name);  // flood, burst, slow, sent, idle, mix

protected:
    virtual BOOL OnInitDialog();
    virtual void OnOK() {}       // Enter로 닫히지 않게 한다
    virtual void OnCancel() {}   // ESC는 작업 스레드가 "모두 정지"로 처리한다
    virtual void PostNcDestroy();

    afx_msg void OnClose();
    afx_msg void OnDestroy();
    afx_msg void OnTimer(UINT_PTR nIDEvent);
    afx_msg LRESULT OnFlood(WPARAM wParam, LPARAM lParam);
    afx_msg LRESULT OnSlow(WPARAM wParam, LPARAM lParam);
    afx_msg LRESULT OnSent(WPARAM wParam, LPARAM lParam);
    afx_msg void OnFloodRun();
    afx_msg void OnBurstSend();
    afx_msg void OnSlowRun();
    afx_msg void OnSentRun();
    afx_msg void OnIdleRun();
    afx_msg void OnStopAll();
    afx_msg void OnReset();
    DECLARE_MESSAGE_MAP()

private:
    void Toggle(Scenario sc);
    void ReadParams();
    int  ReadInt(UINT id, int lo, int hi);
    void NoteLatency(LPARAM postedTick);
    void MaybeRefresh();
    void RefreshUi();
    void Log(const CString& text);

    CDashWnd m_dash;
    CListBox m_events;
    int   m_duration;

    DWORD m_lastRefresh;
    DWORD m_lastBeat;
    LONG  m_beat;

    // 대기 시간 (UI 스레드에서만 다룬다)
    DWORD m_latWindowMax;
    bool  m_latWindowAny;
    DWORD m_latShown;
    DWORD m_latMax;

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
