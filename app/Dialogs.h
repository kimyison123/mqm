// Dialogs.h - 대상 선택, 설정 대화 상자
#pragma once

#include "resource.h"
#include "../core/monitor.h"
#include "../core/targets.h"

class CTargetDlg : public CDialog
{
public:
    explicit CTargetDlg(CWnd* parent);

    mqm::TargetWindow m_selected;  // 확인을 누르면 채워진다

protected:
    virtual BOOL OnInitDialog();
    virtual void OnOK();
    afx_msg void OnRefresh();
    afx_msg void OnDblClkList(NMHDR* pNMHDR, LRESULT* pResult);
    DECLARE_MESSAGE_MAP()

private:
    void Fill();

    CListCtrl m_list;
    std::vector<mqm::TargetWindow> m_targets;
};

class COptionsDlg : public CDialog
{
public:
    COptionsDlg(CWnd* parent, const mqm::MonitorConfig& cfg);

    mqm::MonitorConfig m_cfg;  // 확인을 누르면 바뀐 값이 들어 있다

protected:
    virtual void DoDataExchange(CDataExchange* pDX);

private:
    UINT    m_thrWait;
    double  m_thrDur;
    CString m_mark;  // 구간 표시 메시지 (WM_APP+30, 0x801E 같은 글자)
};

// 메시지 ID를 설정 창에 적는 글자로 바꾼다 (0이면 빈 글자).
CString MarkMsgText(UINT id);
