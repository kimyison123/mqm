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
    UINT    m_probeMs;
    BOOL    m_autoCapture;
    UINT    m_preSec, m_postSec;
    BOOL    m_sent, m_post;
    CString m_captureDir;
};
