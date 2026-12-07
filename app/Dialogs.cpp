#include "pch.h"
#include "Dialogs.h"
#include "../core/session.h"
#include "../core/msgnames.h"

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
CString MarkMsgText(UINT id)
{
    CString s;
    if (id == 0) return s;
    if (id >= 0x8000 && id < 0xC000) s.Format(L"WM_APP+%u", id - 0x8000);
    else if (id >= 0x0400 && id < 0x8000) s.Format(L"WM_USER+%u", id - 0x0400);
    else s.Format(L"0x%04X", id);
    return s;
}

COptionsDlg::COptionsDlg(CWnd* parent, const MonitorConfig& cfg)
    : CDialog(IDD_OPTIONS, parent), m_cfg(cfg)
{
    m_thrWait = cfg.thrWaitMs;
    m_thrDur = cfg.thrDurMs;
    m_mark = MarkMsgText(cfg.opt.markMsg);
}

void COptionsDlg::DoDataExchange(CDataExchange* pDX)
{
    CDialog::DoDataExchange(pDX);
    DDX_Text(pDX, IDC_THR_WAIT, m_thrWait);
    DDV_MinMaxUInt(pDX, m_thrWait, 1, 600000);
    DDX_Text(pDX, IDC_THR_DUR, m_thrDur);
    DDV_MinMaxDouble(pDX, m_thrDur, 0.1, 600000.0);
    DDX_Text(pDX, IDC_MARK_MSG, m_mark);

    if (pDX->m_bSaveAndValidate) {
        uint32_t mark = 0;
        CString text = m_mark;
        text.Trim();
        if (!text.IsEmpty() && (!ParseMsgId((LPCWSTR)text, mark) || mark == 0 || mark > 0xFFFF)) {
            AfxMessageBox(L"구간 표시 메시지를 알 수 없습니다.\n\nWM_APP+30, WM_USER+5, 0x801E, 32798 같은 꼴로 적으세요. "
                          L"쓰지 않으려면 비워 두세요.",
                          MB_ICONWARNING);
            pDX->PrepareEditCtrl(IDC_MARK_MSG);
            pDX->Fail();
        }
        m_cfg.thrWaitMs = m_thrWait;
        m_cfg.thrDurMs = m_thrDur;
        m_cfg.opt.markMsg = mark;
    }
}
