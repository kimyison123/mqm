// MainFrm.h - 메인 창: 상태 표시줄 + 그래프 + 탭 2개(메시지 / 송신자)
#pragma once

#include "GraphWnd.h"
#include "SourceWnd.h"
#include "../core/monitor.h"
#include "../core/targets.h"
#include <map>

class CMainFrame : public CFrameWnd
{
public:
    CMainFrame();
    virtual ~CMainFrame();

    BOOL CreateFrame();
    void HandleCommandLine();
    void AttachTo(DWORD pid, DWORD tid);
    void OpenLog(const std::wstring& path);

protected:
    afx_msg int OnCreate(LPCREATESTRUCT lpCreateStruct);
    afx_msg void OnSize(UINT nType, int cx, int cy);
    afx_msg void OnTimer(UINT_PTR nIDEvent);
    afx_msg void OnClose();
    afx_msg void OnDestroy();
    afx_msg void OnGetMinMaxInfo(MINMAXINFO* lpMMI);
    afx_msg LRESULT OnGraphClick(WPARAM wParam, LPARAM lParam);

    afx_msg void OnFileAttach();
    afx_msg void OnFileDetach();
    afx_msg void OnFileOpenLog();
    afx_msg void OnFileSaveLog();
    afx_msg void OnFileQuit();
    afx_msg void OnViewPause();
    afx_msg void OnViewClear();
    afx_msg void OnViewAllSections();
    afx_msg void OnViewRange(UINT id);
    afx_msg void OnOptPostTrace();
    afx_msg void OnOptSettings();

    afx_msg void OnUpdateDetach(CCmdUI* pCmdUI);
    afx_msg void OnUpdateSaveLog(CCmdUI* pCmdUI);
    afx_msg void OnUpdatePause(CCmdUI* pCmdUI);
    afx_msg void OnUpdateAllSections(CCmdUI* pCmdUI);
    afx_msg void OnUpdateRange(CCmdUI* pCmdUI);
    afx_msg void OnUpdateOptPostTrace(CCmdUI* pCmdUI);

    afx_msg void OnTabChange(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnGetDispInfoStats(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnGetDispInfoPost(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnColumnClickStats(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnColumnClickPost(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnDblClkStats(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnDblClkPost(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnCustomDrawStats(NMHDR* pNMHDR, LRESULT* pResult);
    DECLARE_MESSAGE_MAP()

private:
    // 메시지 탭의 한 줄: 처리한 집계 + 큐에 쌓여 있는 수
    struct StatRow {
        mqm::MsgStat st;
        double  rate;         // 초당 건수
        int64_t queued;       // 큐에 쌓인 수
        bool    queuedKnown;
    };
    struct RateState {
        uint64_t prevCount;
        double   rate;
    };

    void BuildMenu();
    void CreateLists();
    void Layout();
    int  Dpi(int px) const { return ::MulDiv(px, m_dpi, 96); }
    void LoadConfig();
    void SaveConfig();
    void ApplyConfig();
    void UpdateTitle();
    void UpdateInfo();
    bool IsLive();  // 연결되어 있고 수집 중
    void RefreshStats(bool force);
    void RefreshPosts(bool force);
    void RefreshCurrentTab(bool force);
    void RefreshAll(bool force);
    void ShowTab(int tab);
    void SelectTab(int tab);
    void ClearSelection();
    bool ResolveSelection();  // 고른 구간을 지금의 구간 목록에서 찾는다. 없어졌으면 고르지 않은 상태로 돌린다.
    void RelaunchFor(const mqm::TargetWindow& t);
    std::wstring StatText(const StatRow& row, int col);
    std::wstring PostText(const mqm::PostStat& p, int col);
    void SortStats();
    void SortPosts();

    mqm::Monitor       m_mon;
    mqm::MonitorConfig m_cfg;

    CFont     m_font;
    int       m_dpi;
    CStatic   m_info;
    CGraphWnd m_graph;
    CTabCtrl  m_tab;
    CListCtrl m_listStats, m_listPost;
    CSourceWnd m_sourceWnd;       // 호출 스택 창 (처음 쓸 때 만든다)
    int       m_curTab;
    UINT      m_tick;
    CString   m_infoText;
    std::wstring m_logPath;       // 불러온 기록 파일
    bool      m_exitHandled;

    // 고른 구간 (그래프에서 누른 것). 구간이 시작하는 시각으로 기억한다.
    bool      m_selOn;
    uint64_t  m_selFrom;
    mqm::Section m_sel;           // ResolveSelection이 채운다
    int       m_pendingSection;   // 명령줄 "/section N": 그 번호의 구간이 생기면 고른다 (-1 = 없음)

    // 메시지 탭
    std::vector<StatRow> m_stats;
    std::map<uint64_t, RateState> m_rates;
    DWORD     m_rateTick;
    int       m_statSortCol;
    bool      m_statSortDesc;
    bool      m_statsDirty;

    // 송신자 탭
    std::vector<mqm::PostStat> m_posts;
    int       m_postSortCol;
    bool      m_postSortDesc;
    bool      m_postsDirty;
};
