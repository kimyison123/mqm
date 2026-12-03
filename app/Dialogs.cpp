#include "pch.h"
#include "Dialogs.h"
#include "../core/session.h"

using namespace mqm;

// ---------------------------------------------------------------------------------------------
// 대상 선택
// ---------------------------------------------------------------------------------------------
BEGIN_MESSAGE_MAP(CTargetDlg, CDialog)
    ON_BN_CLICKED(IDC_REFRESH, &CTargetDlg::OnRefresh)
    ON_NOTIFY(NM_DBLCLK, IDC_TARGET_LIST, &CTargetDlg::OnDblClkList)
END_MESSAGE_MAP()

CTargetDlg::CTargetDlg(CWnd* parent) : CDialog(IDD_TARGET, parent)
{
    m_selected.hwnd = NULL;
    m_selected.pid = 0;
    m_selected.tid = 0;
    m_selected.is64 = false;
    m_selected.bitsKnown = false;
    m_selected.windowCount = 0;
}

BOOL CTargetDlg::OnInitDialog()
{
    CDialog::OnInitDialog();
    m_list.SubclassDlgItem(IDC_TARGET_LIST, this);
    m_list.SetExtendedStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);

    CRect rc;
    m_list.GetClientRect(&rc);
    int w = rc.Width() - ::GetSystemMetrics(SM_CXVSCROLL);
    m_list.InsertColumn(0, L"실행 파일", LVCFMT_LEFT, w * 24 / 100);
    m_list.InsertColumn(1, L"PID", LVCFMT_RIGHT, w * 9 / 100);
    m_list.InsertColumn(2, L"스레드", LVCFMT_RIGHT, w * 9 / 100);
    m_list.InsertColumn(3, L"비트", LVCFMT_CENTER, w * 7 / 100);
    m_list.InsertColumn(4, L"창 수", LVCFMT_RIGHT, w * 7 / 100);
    m_list.InsertColumn(5, L"창 제목", LVCFMT_LEFT, w * 44 / 100);
    Fill();
    return TRUE;
}

void CTargetDlg::Fill()
{
    EnumTargets(m_targets);
    m_list.SetRedraw(FALSE);
    m_list.DeleteAllItems();
    for (size_t i = 0; i < m_targets.size(); i++) {
        const TargetWindow& t = m_targets[i];
        CString s;
        int row = m_list.InsertItem((int)i, t.exe.empty() ? L"(알 수 없음)" : t.exe.c_str());
        s.Format(L"%u", t.pid);
        m_list.SetItemText(row, 1, s);
        s.Format(L"%u", t.tid);
        m_list.SetItemText(row, 2, s);
        m_list.SetItemText(row, 3, t.bitsKnown ? (t.is64 ? L"64" : L"32") : L"?");
        s.Format(L"%d", t.windowCount);
        m_list.SetItemText(row, 4, s);
        m_list.SetItemText(row, 5, t.title.c_str());
        m_list.SetItemData(row, (DWORD_PTR)i);
    }
    m_list.SetRedraw(TRUE);
    m_list.Invalidate();
}

void CTargetDlg::OnRefresh()
{
    Fill();
}

void CTargetDlg::OnDblClkList(NMHDR*, LRESULT* pResult)
{
    *pResult = 0;
    OnOK();
}

void CTargetDlg::OnOK()
{
    int sel = m_list.GetNextItem(-1, LVNI_SELECTED);
    if (sel < 0) {
        AfxMessageBox(L"목록에서 대상을 선택하세요.", MB_ICONINFORMATION);
        return;
    }
    size_t idx = (size_t)m_list.GetItemData(sel);
    if (idx >= m_targets.size()) return;
    m_selected = m_targets[idx];
    CDialog::OnOK();
}

// ---------------------------------------------------------------------------------------------
// 설정
// ---------------------------------------------------------------------------------------------
COptionsDlg::COptionsDlg(CWnd* parent, const MonitorConfig& cfg)
    : CDialog(IDD_OPTIONS, parent), m_cfg(cfg)
{
    m_thrWait = cfg.thrWaitMs;
    m_thrDur = cfg.thrDurMs;
    m_probeMs = (UINT)(cfg.probeIntervalMs < 0 ? 0 : cfg.probeIntervalMs);
    m_autoCapture = cfg.autoCapture ? TRUE : FALSE;
    m_preSec = (UINT)cfg.preSec;
    m_postSec = (UINT)cfg.postSec;
    m_sent = cfg.opt.sent ? TRUE : FALSE;
    m_post = cfg.opt.postTrace ? TRUE : FALSE;
    m_captureDir = cfg.captureDir.c_str();
}

void COptionsDlg::DoDataExchange(CDataExchange* pDX)
{
    CDialog::DoDataExchange(pDX);
    DDX_Text(pDX, IDC_THR_WAIT, m_thrWait);
    DDV_MinMaxUInt(pDX, m_thrWait, 1, 600000);
    DDX_Text(pDX, IDC_THR_DUR, m_thrDur);
    DDV_MinMaxDouble(pDX, m_thrDur, 0.1, 600000.0);
    DDX_Text(pDX, IDC_PROBE_MS, m_probeMs);
    DDV_MinMaxUInt(pDX, m_probeMs, 0, 60000);
    DDX_Check(pDX, IDC_AUTOCAPTURE, m_autoCapture);
    DDX_Text(pDX, IDC_PRE_SEC, m_preSec);
    DDV_MinMaxUInt(pDX, m_preSec, 0, 600);
    DDX_Text(pDX, IDC_POST_SEC, m_postSec);
    DDV_MinMaxUInt(pDX, m_postSec, 0, 600);
    DDX_Check(pDX, IDC_OPT_SENT, m_sent);
    DDX_Check(pDX, IDC_OPT_POST, m_post);
    DDX_Text(pDX, IDC_CAPTURE_DIR, m_captureDir);

    if (pDX->m_bSaveAndValidate) {
        // 프로브는 너무 잦으면 대상에 부담이 된다.
        if (m_probeMs != 0 && m_probeMs < 20) m_probeMs = 20;
        m_cfg.thrWaitMs = m_thrWait;
        m_cfg.thrDurMs = m_thrDur;
        m_cfg.probeIntervalMs = (int)m_probeMs;
        m_cfg.autoCapture = m_autoCapture != FALSE;
        m_cfg.preSec = (int)m_preSec;
        m_cfg.postSec = (int)m_postSec;
        m_cfg.opt.sent = m_sent != FALSE;
        m_cfg.opt.postTrace = m_post != FALSE;
        m_cfg.captureDir = (LPCWSTR)m_captureDir;
    }
}
