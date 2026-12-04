// MainFrm.h - 메인 창: 상태 표시줄 + 그래프 + 탭(문제 구간 / 집계 / 큐 내용 / 로그 / 송신자 / 지연 지점)
#pragma once

#include "GraphWnd.h"
#include "SourceWnd.h"
#include "../core/monitor.h"
#include "../core/targets.h"
#include "../core/hotspots.h"
#include "../core/diagnose.h"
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
    afx_msg void OnContextMenu(CWnd* pWnd, CPoint point);
    afx_msg LRESULT OnGraphClick(WPARAM wParam, LPARAM lParam);

    afx_msg void OnFileAttach();
    afx_msg void OnFileDetach();
    afx_msg void OnFileOpenLog();
    afx_msg void OnFileSaveLog();
    afx_msg void OnFileOpenCapDir();
    afx_msg void OnFileQuit();
    afx_msg void OnViewPause();
    afx_msg void OnViewClear();
    afx_msg void OnViewFollow();
    afx_msg void OnViewRange(UINT id);
    afx_msg void OnViewGraph(UINT id);
    afx_msg void OnViewRow(UINT id);
    afx_msg void OnLogOnlyOver();
    afx_msg void OnLogShowPost();
    afx_msg void OnLogShowProbe();
    afx_msg void OnLogFilterMsg();
    afx_msg void OnLogFilterClear();
    afx_msg void OnOptSent();
    afx_msg void OnOptPostTrace();
    afx_msg void OnOptAutoCapture();
    afx_msg void OnOptSysLoops();
    afx_msg void OnOptSample();
    afx_msg void OnOptSettings();

    afx_msg void OnUpdateDetach(CCmdUI* pCmdUI);
    afx_msg void OnUpdateSaveLog(CCmdUI* pCmdUI);
    afx_msg void OnUpdatePause(CCmdUI* pCmdUI);
    afx_msg void OnUpdateFollow(CCmdUI* pCmdUI);
    afx_msg void OnUpdateRange(CCmdUI* pCmdUI);
    afx_msg void OnUpdateViewGraph(CCmdUI* pCmdUI);
    afx_msg void OnUpdateViewRow(CCmdUI* pCmdUI);
    afx_msg void OnUpdateOnlyOver(CCmdUI* pCmdUI);
    afx_msg void OnUpdateShowPost(CCmdUI* pCmdUI);
    afx_msg void OnUpdateShowProbe(CCmdUI* pCmdUI);
    afx_msg void OnUpdateFilterMsg(CCmdUI* pCmdUI);
    afx_msg void OnUpdateFilterClear(CCmdUI* pCmdUI);
    afx_msg void OnUpdateOptSent(CCmdUI* pCmdUI);
    afx_msg void OnUpdateOptPostTrace(CCmdUI* pCmdUI);
    afx_msg void OnUpdateOptAutoCapture(CCmdUI* pCmdUI);
    afx_msg void OnUpdateOptSysLoops(CCmdUI* pCmdUI);
    afx_msg void OnUpdateOptSample(CCmdUI* pCmdUI);

    afx_msg void OnTabChange(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnGetDispInfoStats(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnGetDispInfoLog(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnGetDispInfoPost(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnGetDispInfoQueue(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnDblClkQueue(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnColumnClickStats(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnColumnClickPost(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnDblClkStats(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnDblClkPost(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnGetDispInfoHot(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnDblClkHot(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnDblClkLog(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnClickLog(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnCustomDrawLog(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnCustomDrawStats(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnGetDispInfoInc(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnDblClkInc(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnCustomDrawInc(NMHDR* pNMHDR, LRESULT* pResult);
    DECLARE_MESSAGE_MAP()

private:
    struct StatRow {
        mqm::MsgStat st;
        double rate;  // 초당 건수
    };
    struct RateState {
        uint64_t prevCount;
        double   rate;
    };
    struct IncRow {
        mqm::Incident in;
        std::wstring  text;       // 내용 (어떤 메시지가 얼마나)
        std::wstring  where;      // 그동안 채집한 호출 스택이 가장 많이 가리킨 곳
        std::wstring  how;        // 멈춘 방식: CPU를 썼나 기다렸나, 기다렸다면 무엇을
        bool          whereDone;
    };

    void BuildMenu();
    void FillGraphMenu(CMenu& m);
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
    void RefreshLog(bool force, bool full);
    void RefreshPosts(bool force);
    void RefreshQueue(bool force);
    void RefreshHot(bool force);
    void RefreshIncidents(bool force);
    void OpenIncident(const IncRow& row);
    void JumpToLog(uint64_t qpc);
    void SelectTab(int tab);
    void ShowSamples(const std::vector<mqm::StackSample>& samples, const std::wstring& title,
                     const std::wstring& pickFile, uint32_t pickLine);
    void RefreshCurrentTab(bool force);
    void RefreshAll(bool force);
    void ShowTab(int tab);
    void SetMessageFilter(uint32_t message);
    void RelaunchFor(const mqm::TargetWindow& t);
    std::wstring StatText(const StatRow& row, int col);
    std::wstring LogText(const MqmRecord& r, int col);
    std::wstring PostText(const mqm::PostStat& p, int col);
    std::wstring QueueText(size_t row, int col);
    std::wstring HotText(const mqm::HotSpot& h, int col);
    std::wstring IncText(size_t row, int col);
    void SortStats();
    void SortPosts();

    mqm::Monitor       m_mon;
    mqm::MonitorConfig m_cfg;

    CFont     m_font;
    int       m_dpi;
    CStatic   m_info;
    CGraphWnd m_graph;
    CTabCtrl  m_tab;
    CListCtrl m_listInc, m_listStats, m_listLog, m_listPost, m_listQueue, m_listHot;
    CSourceWnd m_sourceWnd;       // 호출 스택 창 (처음 쓸 때 만든다)
    int       m_curTab;
    UINT      m_tick;
    CString   m_infoText;
    std::wstring m_logPath;       // 불러온 기록 파일
    std::wstring m_lastCapture;
    bool      m_exitHandled;

    // 문제 구간 탭: 큐가 밀린 구간과 자동으로 판정한 원인 (최근 것부터)
    std::vector<IncRow> m_incs;
    bool      m_incDirty;

    // 집계 탭
    std::vector<StatRow> m_stats;
    std::map<uint64_t, RateState> m_rates;
    DWORD     m_rateTick;
    int       m_statSortCol;
    bool      m_statSortDesc;
    double    m_statSpanMs;
    bool      m_statsDirty;

    // 로그 탭
    std::vector<MqmRecord> m_log;
    mqm::LogFilter m_filter;
    bool      m_showPost, m_showProbe;
    bool      m_followLog;  // 실시간 갱신 (끄면 현재 내용에 고정)
    bool      m_logDirty;

    // 큐 내용 탭 (0번 행은 합계)
    mqm::QueueSnapshot m_queue;
    uint64_t  m_queueAtQpc;  // 0 = 알 수 있는 가장 최근 시각을 따라감
    bool      m_queueDirty;

    // 송신자 탭
    std::vector<mqm::PostStat> m_posts;
    int       m_postSortCol;
    bool      m_postSortDesc;
    bool      m_postsDirty;

    // 지연 지점 탭: 오래 걸린 처리 도중에 채집한 호출 스택을 줄 단위로 모은 것
    mqm::HotSpotTable m_hot;
    std::vector<mqm::HotSpot> m_hotRows;  // 표본이 많은 순
    bool      m_hotDirty;
};
