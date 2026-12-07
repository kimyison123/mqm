#include "pch.h"
#include "MainFrm.h"
#include "Dialogs.h"
#include "resource.h"
#include "../core/msgnames.h"
#include "../core/format.h"
#include <algorithm>

using namespace mqm;

namespace {

const UINT_PTR kTimerId = 1;
const UINT kTimerMs = 250;

enum { TAB_MSG = 0, TAB_POST = 1 };

const COLORREF kOverBack = RGB(255, 226, 222);
const COLORREF kSentText = RGB(32, 84, 170);
const COLORREF kGapText = RGB(150, 100, 20);

int RangeSecOf(UINT id)
{
    switch (id) {
    case ID_VIEW_RANGE_30:  return 30;
    case ID_VIEW_RANGE_60:  return 60;
    case ID_VIEW_RANGE_300: return 300;
    case ID_VIEW_RANGE_600: return 600;
    }
    return 0;
}

uint64_t StatKey(const MsgStat& s)
{
    return ((uint64_t)s.type << 32) | s.message;
}

std::wstring ShortTime(const std::wstring& wall)  // HH:MM:SS.mmm -> HH:MM:SS.m
{
    return (wall.size() == 12 && wall[2] == L':') ? wall.substr(0, 10) : wall;
}

}  // namespace

BEGIN_MESSAGE_MAP(CMainFrame, CFrameWnd)
    ON_WM_CREATE()
    ON_WM_SIZE()
    ON_WM_TIMER()
    ON_WM_CLOSE()
    ON_WM_DESTROY()
    ON_WM_GETMINMAXINFO()
    ON_MESSAGE(WM_MQM_GRAPHCLICK, &CMainFrame::OnGraphClick)

    ON_COMMAND(ID_FILE_ATTACH, &CMainFrame::OnFileAttach)
    ON_COMMAND(ID_FILE_DETACH, &CMainFrame::OnFileDetach)
    ON_COMMAND(ID_FILE_OPENLOG, &CMainFrame::OnFileOpenLog)
    ON_COMMAND(ID_FILE_SAVELOG, &CMainFrame::OnFileSaveLog)
    ON_COMMAND(ID_FILE_QUIT, &CMainFrame::OnFileQuit)
    ON_COMMAND(ID_VIEW_PAUSE, &CMainFrame::OnViewPause)
    ON_COMMAND(ID_VIEW_CLEAR, &CMainFrame::OnViewClear)
    ON_COMMAND(ID_VIEW_ALLSECTIONS, &CMainFrame::OnViewAllSections)
    ON_COMMAND_RANGE(ID_VIEW_RANGE_30, ID_VIEW_RANGE_ALL, &CMainFrame::OnViewRange)
    ON_COMMAND(ID_OPT_POSTTRACE, &CMainFrame::OnOptPostTrace)
    ON_COMMAND(ID_OPT_SETTINGS, &CMainFrame::OnOptSettings)

    ON_UPDATE_COMMAND_UI(ID_FILE_DETACH, &CMainFrame::OnUpdateDetach)
    ON_UPDATE_COMMAND_UI(ID_FILE_SAVELOG, &CMainFrame::OnUpdateSaveLog)
    ON_UPDATE_COMMAND_UI(ID_VIEW_PAUSE, &CMainFrame::OnUpdatePause)
    ON_UPDATE_COMMAND_UI(ID_VIEW_ALLSECTIONS, &CMainFrame::OnUpdateAllSections)
    ON_UPDATE_COMMAND_UI_RANGE(ID_VIEW_RANGE_30, ID_VIEW_RANGE_ALL, &CMainFrame::OnUpdateRange)
    ON_UPDATE_COMMAND_UI(ID_OPT_POSTTRACE, &CMainFrame::OnUpdateOptPostTrace)

    ON_NOTIFY(TCN_SELCHANGE, IDC_TAB, &CMainFrame::OnTabChange)
    ON_NOTIFY(LVN_GETDISPINFO, IDC_LIST_STATS, &CMainFrame::OnGetDispInfoStats)
    ON_NOTIFY(LVN_GETDISPINFO, IDC_LIST_POST, &CMainFrame::OnGetDispInfoPost)
    ON_NOTIFY(LVN_COLUMNCLICK, IDC_LIST_STATS, &CMainFrame::OnColumnClickStats)
    ON_NOTIFY(LVN_COLUMNCLICK, IDC_LIST_POST, &CMainFrame::OnColumnClickPost)
    ON_NOTIFY(NM_DBLCLK, IDC_LIST_STATS, &CMainFrame::OnDblClkStats)
    ON_NOTIFY(NM_DBLCLK, IDC_LIST_POST, &CMainFrame::OnDblClkPost)
    ON_NOTIFY(NM_CUSTOMDRAW, IDC_LIST_STATS, &CMainFrame::OnCustomDrawStats)
END_MESSAGE_MAP()

CMainFrame::CMainFrame()
    : m_dpi(96), m_curTab(TAB_MSG), m_tick(0), m_exitHandled(false), m_selOn(false), m_selFrom(0),
      m_pendingSection(-1), m_rateTick(0), m_statSortCol(3), m_statSortDesc(true), m_statsDirty(true),
      m_postSortCol(2), m_postSortDesc(true), m_postsDirty(true)
{
    ZeroMemory(&m_sel, sizeof(m_sel));
}

CMainFrame::~CMainFrame()
{
}

BOOL CMainFrame::CreateFrame()
{
    LoadConfig();
    LPCTSTR cls = AfxRegisterWndClass(0, ::LoadCursor(NULL, IDC_ARROW), (HBRUSH)(COLOR_BTNFACE + 1),
                                      AfxGetApp()->LoadIcon(IDR_MAINFRAME));
    return Create(cls, L"mqm", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CRect(60, 60, 1260, 860));
}

int CMainFrame::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
    if (CFrameWnd::OnCreate(lpCreateStruct) == -1) return -1;

    // 제목 표시줄과 작업 표시줄의 작은 아이콘은 큰 것을 줄이지 않고 그 크기로 그린 것을 쓴다.
    HICON iconSm = (HICON)::LoadImage(AfxGetInstanceHandle(), MAKEINTRESOURCE(IDR_MAINFRAME), IMAGE_ICON,
                                      ::GetSystemMetrics(SM_CXSMICON), ::GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    if (iconSm) SetIcon(iconSm, FALSE);

    {
        CClientDC dc(this);
        m_dpi = dc.GetDeviceCaps(LOGPIXELSY);
        if (m_dpi <= 0) m_dpi = 96;
    }
    NONCLIENTMETRICS ncm;
    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfo(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        m_font.CreateFontIndirect(&ncm.lfMessageFont);
    else
        m_font.CreateStockObject(DEFAULT_GUI_FONT);

    BuildMenu();

    CRect r(0, 0, 10, 10);
    if (!m_info.Create(L"", WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP | SS_NOPREFIX, r, this, IDC_INFO)) return -1;
    m_info.SetFont(&m_font);
    if (!m_graph.CreateGraph(this, IDC_GRAPH)) return -1;
    m_graph.SetMonitor(&m_mon);
    if (!m_tab.Create(WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TCS_TABS | TCS_FOCUSNEVER, r, this, IDC_TAB)) return -1;
    m_tab.SetFont(&m_font);
    m_tab.InsertItem(TAB_MSG, L"메시지 (무엇이 쌓이는가)");
    m_tab.InsertItem(TAB_POST, L"송신자 (어디서 보내는가)");
    CreateLists();

    SetWindowPos(NULL, 0, 0, Dpi(1200), Dpi(800), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowTab(TAB_MSG);
    Layout();
    UpdateTitle();
    UpdateInfo();
    LoadUserMsgNames(ExeDir() + L"mqm_messages.txt");
    SetTimer(kTimerId, kTimerMs, NULL);
    return 0;
}

void CMainFrame::BuildMenu()
{
    CMenu bar;
    bar.CreateMenu();

    CMenu file;
    file.CreatePopupMenu();
    file.AppendMenu(MF_STRING, ID_FILE_ATTACH, L"대상 선택 및 연결(&A)...");
    file.AppendMenu(MF_STRING, ID_FILE_DETACH, L"연결 해제(&D)");
    file.AppendMenu(MF_SEPARATOR);
    file.AppendMenu(MF_STRING, ID_FILE_OPENLOG, L"기록 파일 열기(&O)...");
    file.AppendMenu(MF_STRING, ID_FILE_SAVELOG, L"현재 기록 저장(&S)...");
    file.AppendMenu(MF_SEPARATOR);
    file.AppendMenu(MF_STRING, ID_FILE_QUIT, L"끝내기(&X)");
    bar.AppendMenu(MF_POPUP, (UINT_PTR)file.Detach(), L"파일(&F)");

    CMenu view;
    view.CreatePopupMenu();
    view.AppendMenu(MF_STRING, ID_VIEW_PAUSE, L"수집 일시정지(&P)");
    view.AppendMenu(MF_STRING, ID_VIEW_CLEAR, L"집계 초기화(&C)");
    view.AppendMenu(MF_STRING, ID_VIEW_ALLSECTIONS, L"구간 선택 해제 - 전체 보기(&A)");
    view.AppendMenu(MF_SEPARATOR);
    view.AppendMenu(MF_STRING, ID_VIEW_RANGE_30, L"그래프 범위: 30초");
    view.AppendMenu(MF_STRING, ID_VIEW_RANGE_60, L"그래프 범위: 1분");
    view.AppendMenu(MF_STRING, ID_VIEW_RANGE_300, L"그래프 범위: 5분");
    view.AppendMenu(MF_STRING, ID_VIEW_RANGE_600, L"그래프 범위: 10분");
    view.AppendMenu(MF_STRING, ID_VIEW_RANGE_ALL, L"그래프 범위: 전체 (최대 1시간)");
    bar.AppendMenu(MF_POPUP, (UINT_PTR)view.Detach(), L"보기(&V)");

    CMenu opt;
    opt.CreatePopupMenu();
    opt.AppendMenu(MF_STRING, ID_OPT_POSTTRACE, L"PostMessage 송신자 추적(&P)");
    opt.AppendMenu(MF_SEPARATOR);
    opt.AppendMenu(MF_STRING, ID_OPT_SETTINGS, L"설정 (임계값, 구간 표시 메시지)(&E)...");
    bar.AppendMenu(MF_POPUP, (UINT_PTR)opt.Detach(), L"옵션(&O)");

    SetMenu(&bar);
    m_hMenuDefault = bar.Detach();  // 프레임이 메뉴를 다시 설정할 때 쓰는 기본 메뉴
}

void CMainFrame::CreateLists()
{
    const DWORD style = WS_CHILD | WS_BORDER | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_SINGLESEL;
    const DWORD ex = LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP;
    CRect r(0, 0, 10, 10);

    m_listStats.Create(style, r, this, IDC_LIST_STATS);
    m_listStats.SetExtendedStyle(ex);
    m_listStats.SetFont(&m_font);
    m_listStats.InsertColumn(0, L"메시지", LVCFMT_LEFT, Dpi(240));
    m_listStats.InsertColumn(1, L"처리한 건수", LVCFMT_RIGHT, Dpi(100));
    m_listStats.InsertColumn(2, L"초당", LVCFMT_RIGHT, Dpi(80));
    m_listStats.InsertColumn(3, L"큐에 쌓인 수", LVCFMT_RIGHT, Dpi(110));
    m_listStats.InsertColumn(4, L"평균 처리(ms)", LVCFMT_RIGHT, Dpi(105));
    m_listStats.InsertColumn(5, L"최대 처리(ms)", LVCFMT_RIGHT, Dpi(105));
    m_listStats.InsertColumn(6, L"최대 대기(ms)", LVCFMT_RIGHT, Dpi(105));

    m_listPost.Create(style, r, this, IDC_LIST_POST);
    m_listPost.SetExtendedStyle(ex);
    m_listPost.SetFont(&m_font);
    m_listPost.InsertColumn(0, L"메시지", LVCFMT_LEFT, Dpi(220));
    m_listPost.InsertColumn(1, L"호출 스레드", LVCFMT_RIGHT, Dpi(90));
    m_listPost.InsertColumn(2, L"건수", LVCFMT_RIGHT, Dpi(90));
    m_listPost.InsertColumn(3, L"실패", LVCFMT_RIGHT, Dpi(70));
    m_listPost.InsertColumn(4, L"한도 초과", LVCFMT_RIGHT, Dpi(80));
    m_listPost.InsertColumn(5, L"호출 위치 (두 번 누르면 호출 스택과 소스)", LVCFMT_LEFT, Dpi(330));
    m_listPost.InsertColumn(6, L"상위 호출 1", LVCFMT_LEFT, Dpi(300));
    m_listPost.InsertColumn(7, L"상위 호출 2", LVCFMT_LEFT, Dpi(300));
}

void CMainFrame::Layout()
{
    if (!m_info.GetSafeHwnd() || !m_tab.GetSafeHwnd()) return;
    CRect rc;
    GetClientRect(&rc);
    if (rc.Width() <= 0 || rc.Height() <= 0) return;

    LOGFONT lf;
    ZeroMemory(&lf, sizeof(lf));
    m_font.GetLogFont(&lf);
    int fontH = lf.lfHeight < 0 ? -lf.lfHeight : lf.lfHeight;
    if (fontH < 10) fontH = 12;
    const int pad = Dpi(6);
    const int infoH = (fontH + Dpi(5)) * 2;
    int graphH = rc.Height() * 42 / 100;
    if (graphH < Dpi(200)) graphH = Dpi(200);
    if (graphH > Dpi(520)) graphH = Dpi(520);
    const int tabH = fontH + Dpi(14);

    int y = pad;
    m_info.MoveWindow(pad, y, rc.Width() - pad * 2, infoH);
    y += infoH + pad / 2;
    m_graph.MoveWindow(0, y, rc.Width(), graphH);
    y += graphH + pad / 2;
    m_tab.MoveWindow(0, y, rc.Width(), tabH);
    y += tabH;
    int listH = rc.Height() - y;
    if (listH < 0) listH = 0;
    m_listStats.MoveWindow(0, y, rc.Width(), listH);
    m_listPost.MoveWindow(0, y, rc.Width(), listH);
}

void CMainFrame::OnSize(UINT nType, int cx, int cy)
{
    CFrameWnd::OnSize(nType, cx, cy);
    if (nType != SIZE_MINIMIZED) Layout();
}

void CMainFrame::OnGetMinMaxInfo(MINMAXINFO* lpMMI)
{
    CFrameWnd::OnGetMinMaxInfo(lpMMI);
    lpMMI->ptMinTrackSize.x = Dpi(640);
    lpMMI->ptMinTrackSize.y = Dpi(480);
}

void CMainFrame::OnClose()
{
    KillTimer(kTimerId);
    {
        CWaitCursor wait;
        m_mon.Stop();
    }
    SaveConfig();
    CFrameWnd::OnClose();
}

void CMainFrame::OnDestroy()
{
    KillTimer(kTimerId);
    if (m_sourceWnd.GetSafeHwnd()) m_sourceWnd.DestroyWindow();
    m_mon.Stop();
    CFrameWnd::OnDestroy();
}

// ---------------------------------------------------------------------------------------------
// 설정 저장
// ---------------------------------------------------------------------------------------------
void CMainFrame::LoadConfig()
{
    CWinApp* app = AfxGetApp();
    const wchar_t* sec = L"Settings";
    m_cfg.thrWaitMs = (uint32_t)app->GetProfileInt(sec, L"ThrWaitMs", 200);
    m_cfg.thrDurMs = (double)app->GetProfileInt(sec, L"ThrDurUs", 50000) / 1000.0;
    // 송신자 추적은 기본으로 켠다. 예전 버전은 기본이 끔이었고 그 값을 "PostTrace"에 적어 두었으므로 이름을 바꿨다.
    m_cfg.opt.postTrace = app->GetProfileInt(sec, L"SenderTrace", 1) != 0;
    m_cfg.opt.markMsg = (uint32_t)app->GetProfileInt(sec, L"MarkMsg", 0);
    if (m_cfg.thrWaitMs == 0) m_cfg.thrWaitMs = 200;
    if (m_cfg.thrDurMs <= 0) m_cfg.thrDurMs = 50.0;
    if (m_cfg.opt.markMsg > 0xFFFF) m_cfg.opt.markMsg = 0;
}

void CMainFrame::SaveConfig()
{
    CWinApp* app = AfxGetApp();
    const wchar_t* sec = L"Settings";
    app->WriteProfileInt(sec, L"ThrWaitMs", (int)m_cfg.thrWaitMs);
    app->WriteProfileInt(sec, L"ThrDurUs", (int)(m_cfg.thrDurMs * 1000.0));
    app->WriteProfileInt(sec, L"SenderTrace", m_cfg.opt.postTrace ? 1 : 0);
    app->WriteProfileInt(sec, L"MarkMsg", (int)m_cfg.opt.markMsg);
}

void CMainFrame::ApplyConfig()
{
    m_mon.ApplyConfig(m_cfg);
    SaveConfig();
    RefreshAll(true);  // 구간 표시 메시지가 바뀌면 구간도 다시 나뉜다
}

// ---------------------------------------------------------------------------------------------
// 연결 / 파일
// ---------------------------------------------------------------------------------------------
void CMainFrame::HandleCommandLine()
{
    if (__argc >= 4 && _wcsicmp(__wargv[1], L"/attach") == 0) {
        AttachTo((DWORD)_wtoi(__wargv[2]), (DWORD)_wtoi(__wargv[3]));
    } else if (__argc >= 2 && __wargv[1][0] != L'/') {
        OpenLog(__wargv[1]);
    }
    // "/tab N": 처음에 보여 줄 탭 (0 메시지, 1 송신자).  "/section N": 번호가 N인 구간이 끝나면 그 구간을 고른다.
    for (int i = 1; i + 1 < __argc; i++) {
        if (_wcsicmp(__wargv[i], L"/tab") == 0) {
            int n = _wtoi(__wargv[i + 1]);
            if (n >= 0 && n < m_tab.GetItemCount()) SelectTab(n);
        } else if (_wcsicmp(__wargv[i], L"/section") == 0) {
            m_pendingSection = _wtoi(__wargv[i + 1]);
        }
    }
}

void CMainFrame::RelaunchFor(const TargetWindow& t)
{
    std::wstring exe = ExeDir() + (t.is64 ? L"mqm64.exe" : L"mqm32.exe");
    if (::GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        CString msg;
        msg.Format(L"대상은 %d비트 프로세스입니다.\n같은 폴더에 %s가 있어야 연결할 수 있습니다.", t.is64 ? 64 : 32,
                   t.is64 ? L"mqm64.exe" : L"mqm32.exe");
        AfxMessageBox(msg, MB_ICONWARNING);
        return;
    }
    CString args;
    args.Format(L"/attach %u %u", t.pid, t.tid);
    HINSTANCE h = ::ShellExecuteW(NULL, L"open", exe.c_str(), args, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)h <= 32) {
        AfxMessageBox(L"다른 비트수의 mqm을 실행하지 못했습니다.", MB_ICONERROR);
        return;
    }
    PostMessage(WM_CLOSE);
}

void CMainFrame::OnFileAttach()
{
    CTargetDlg dlg(this);
    if (dlg.DoModal() != IDOK) return;
    const TargetWindow& t = dlg.m_selected;
    if (t.bitsKnown && t.is64 != IsSelf64()) {
        RelaunchFor(t);
        return;
    }
    AttachTo(t.pid, t.tid);
}

void CMainFrame::AttachTo(DWORD pid, DWORD tid)
{
    std::wstring err;
    bool ok;
    {
        CWaitCursor wait;
        ok = m_mon.Start(pid, tid, m_cfg, err);
    }
    m_logPath.clear();
    m_exitHandled = false;
    m_rates.clear();
    m_rateTick = 0;
    ClearSelection();
    if (m_sourceWnd.GetSafeHwnd()) m_sourceWnd.ShowWindow(SW_HIDE);  // 이전 대상의 주소를 보고 있다
    m_graph.ResetView();
    if (m_graph.RangeSec() == 0) m_graph.SetRangeSec(60);
    UpdateTitle();
    RefreshAll(true);
    if (!ok) {
        AfxMessageBox(err.c_str(), MB_ICONERROR);
        return;
    }
    std::wstring warn = m_mon.Warning();
    if (!warn.empty()) AfxMessageBox(warn.c_str(), MB_ICONWARNING);
}

void CMainFrame::OnFileDetach()
{
    {
        CWaitCursor wait;
        m_mon.Stop();
    }
    UpdateTitle();
    RefreshAll(true);
}

void CMainFrame::OpenLog(const std::wstring& path)
{
    std::wstring err;
    bool ok;
    {
        CWaitCursor wait;
        m_mon.ApplyConfig(m_cfg);  // 기록에 구간 표시가 없으면 지금 설정한 메시지로 구간을 나눈다
        ok = m_mon.LoadFile(path, err);
    }
    if (!ok) {
        AfxMessageBox(err.c_str(), MB_ICONERROR);
        return;
    }
    // 기록할 때 쓰던 값을 따른다.
    m_cfg.thrWaitMs = m_mon.Config().thrWaitMs;
    m_cfg.thrDurMs = m_mon.Config().thrDurMs;
    if (m_mon.Data().MarkMsg() != 0) m_cfg.opt.markMsg = m_mon.Data().MarkMsg();
    m_logPath = path;
    m_rates.clear();
    ClearSelection();
    if (m_sourceWnd.GetSafeHwnd()) m_sourceWnd.ShowWindow(SW_HIDE);
    m_graph.ResetView();
    m_graph.SetRangeSec(0);
    UpdateTitle();
    RefreshAll(true);
}

void CMainFrame::OnFileOpenLog()
{
    CFileDialog dlg(TRUE, L"mqmlog", NULL, OFN_HIDEREADONLY | OFN_FILEMUSTEXIST,
                    L"mqm 기록 (*.mqmlog)|*.mqmlog|모든 파일 (*.*)|*.*||", this);
    if (dlg.DoModal() != IDOK) return;
    OpenLog((LPCWSTR)dlg.GetPathName());
}

void CMainFrame::OnFileSaveLog()
{
    CFileDialog dlg(FALSE, L"mqmlog", L"mqm_record.mqmlog", OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT,
                    L"mqm 기록 (*.mqmlog)|*.mqmlog||", this);
    if (dlg.DoModal() != IDOK) return;
    std::wstring err;
    bool ok;
    {
        CWaitCursor wait;
        ok = m_mon.SaveAll((LPCWSTR)dlg.GetPathName(), err);
    }
    if (!ok) AfxMessageBox(err.c_str(), MB_ICONERROR);
}

void CMainFrame::OnFileQuit()
{
    PostMessage(WM_CLOSE);
}

// ---------------------------------------------------------------------------------------------
// 보기 / 옵션 명령
// ---------------------------------------------------------------------------------------------
bool CMainFrame::IsLive()
{
    LiveStatus s = m_mon.GetStatus();
    return s.running && !s.paused && !s.targetExited;
}

void CMainFrame::OnViewPause()
{
    if (!m_mon.IsRunning()) return;
    bool paused = m_mon.GetStatus().paused;
    m_mon.SetPaused(!paused);
    RefreshAll(true);
}

void CMainFrame::OnViewClear()
{
    m_mon.Data().ClearStats();
    m_rates.clear();
    m_rateTick = 0;
    RefreshAll(true);
}

void CMainFrame::OnViewAllSections()
{
    ClearSelection();
    RefreshAll(true);
}

void CMainFrame::OnViewRange(UINT id)
{
    m_graph.SetRangeSec(RangeSecOf(id));
}

void CMainFrame::SelectTab(int tab)
{
    m_tab.SetCurSel(tab);
    ShowTab(tab);
    RefreshCurrentTab(true);
}

void CMainFrame::OnOptPostTrace()
{
    m_cfg.opt.postTrace = !m_cfg.opt.postTrace;
    ApplyConfig();
}

void CMainFrame::OnOptSettings()
{
    COptionsDlg dlg(this, m_cfg);
    if (dlg.DoModal() != IDOK) return;
    m_cfg = dlg.m_cfg;
    ApplyConfig();
}

void CMainFrame::OnUpdateDetach(CCmdUI* pCmdUI) { pCmdUI->Enable(m_mon.IsRunning()); }
void CMainFrame::OnUpdateSaveLog(CCmdUI* pCmdUI) { pCmdUI->Enable(m_mon.Data().GetTotals().records > 0); }
void CMainFrame::OnUpdatePause(CCmdUI* pCmdUI)
{
    pCmdUI->Enable(m_mon.IsRunning());
    pCmdUI->SetCheck(m_mon.IsRunning() && m_mon.GetStatus().paused);
}
void CMainFrame::OnUpdateAllSections(CCmdUI* pCmdUI) { pCmdUI->Enable(m_selOn); }
void CMainFrame::OnUpdateRange(CCmdUI* pCmdUI)
{
    pCmdUI->SetRadio(RangeSecOf(pCmdUI->m_nID) == m_graph.RangeSec());
}
void CMainFrame::OnUpdateOptPostTrace(CCmdUI* pCmdUI) { pCmdUI->SetCheck(m_cfg.opt.postTrace); }

// ---------------------------------------------------------------------------------------------
// 구간 선택
// ---------------------------------------------------------------------------------------------
void CMainFrame::ClearSelection()
{
    m_selOn = false;
    m_selFrom = 0;
    m_graph.SetSelection(false, 0);
    m_statsDirty = true;
    m_postsDirty = true;
}

bool CMainFrame::ResolveSelection()
{
    if (!m_selOn) return false;
    std::vector<Section> secs;
    m_mon.Data().GetSections(secs);
    for (size_t i = 0; i < secs.size(); i++) {
        if (secs[i].from == m_selFrom) {
            m_sel = secs[i];
            return true;
        }
    }
    ClearSelection();  // 구간 표시 메시지를 바꿨거나 새로 연결해서 그 구간이 없어졌다
    return false;
}

// 그래프를 눌렀다: 그 시각이 들어 있는 구간만 집계한다. 고른 구간을 다시 누르면 전체로 돌아간다.
LRESULT CMainFrame::OnGraphClick(WPARAM, LPARAM)
{
    const uint64_t qpc = m_graph.LastHitQpc();
    if (qpc == 0) return 0;
    std::vector<Section> secs;
    m_mon.Data().GetSections(secs);
    for (size_t i = 0; i < secs.size(); i++) {
        if (qpc < secs[i].from || qpc >= secs[i].to) continue;
        if (m_selOn && m_selFrom == secs[i].from) {
            ClearSelection();
        } else {
            m_selOn = true;
            m_selFrom = secs[i].from;
            m_graph.SetSelection(true, m_selFrom);
        }
        m_pendingSection = -1;
        RefreshAll(true);
        break;
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------
// 상태 표시
// ---------------------------------------------------------------------------------------------
void CMainFrame::UpdateTitle()
{
    CString title;
    const wchar_t* bits = IsSelf64() ? L"64비트" : L"32비트";
    if (m_mon.IsRunning()) {
        title.Format(L"mqm (%s) - %s [PID %u, 스레드 %u]", bits, BaseName(m_mon.TargetExe()).c_str(), m_mon.Pid(),
                     m_mon.Tid());
    } else if (m_mon.IsOffline()) {
        title.Format(L"mqm (%s) - 기록 파일: %s", bits, BaseName(m_logPath).c_str());
    } else {
        title.Format(L"mqm (%s) - 메시지 큐 모니터", bits);
    }
    SetWindowText(title);
}

void CMainFrame::UpdateInfo()
{
    LiveStatus st = m_mon.GetStatus();
    Analyzer& an = m_mon.Data();
    Totals t = an.GetTotals();

    std::wstring state;
    if (st.running) {
        if (st.targetExited) state = L"대상 종료됨";
        else if (st.paused) state = L"수집 일시정지";
        else state = L"수집 중";
    } else if (st.offline) {
        state = L"기록 파일: " + BaseName(m_mon.TargetExe()) + Fmt(L" (PID %u, %d비트)", m_mon.Pid(), m_mon.Bits());
    } else {
        state = t.records ? L"연결 해제됨" : L"연결 안 됨 (파일 > 대상 선택 및 연결)";
    }
    std::wstring line1 = Fmt(L"%ls   |   꺼낸 메시지 %ls   최대 대기 %u ms   최대 처리 %ls ms   임계 초과 %ls건",
                             state.c_str(), FmtCount(t.msgCount).c_str(), t.maxWaitMs,
                             FmtMs(an.TicksToMs(t.maxDur)).c_str(), FmtCount(t.overCount).c_str());
    if (t.lost) line1 += Fmt(L"   유실 %ls건", FmtCount(t.lost).c_str());
    if (t.postFail)
        line1 += Fmt(L"   post 실패 %ls건 (한도 초과 %ls건)", FmtCount(t.postFail).c_str(), FmtCount(t.postQuota).c_str());

    std::wstring line2;
    if (st.running && !st.targetExited) {
        if (st.queueFull) {
            line2 = Fmt(L"큐가 가득 참 (한도 %ls건) - 지금 보내는 PostMessage는 실패합니다",
                        FmtCount((uint64_t)an.QueueLimit()).c_str());
        } else {
            // 지금 값: 대상 안에서 성공한 post 수로 추정한다 (다른 프로세스가 보낸 것은 못 센다).
            int64_t liveTotal = 0;
            bool liveExact = false;
            if (an.GetLiveQueue(liveTotal, liveExact))
                line2 = Fmt(L"지금 큐에 %ls건%ls (추정)", FmtCount((uint64_t)liveTotal).c_str(), liveExact ? L"" : L" 이상");
            if (t.maxDepth > 0) {
                if (!line2.empty()) line2 += L", ";
                line2 += Fmt(L"최대 %ls건", FmtCount((uint64_t)t.maxDepth).c_str());
            }
            if (st.probePending && st.probePendingMs > 500.0)
                line2 += Fmt(L"   |   큐 지연 %.1f초 이상", st.probePendingMs / 1000.0);
        }
        if (st.curActive && st.curElapsedMs >= 100.0)
            line2 += Fmt(L"   |   처리 중: %ls %.0f ms째", MsgName(st.curMessage).c_str(), st.curElapsedMs);
        if (!m_cfg.opt.postTrace) line2 += L"   |   송신자 추적 꺼짐 (옵션에서 켜면 송신자 탭이 채워짐)";
    } else if (t.maxDepth >= 0) {
        line2 = Fmt(L"최대 큐 깊이 %ls건", FmtCount((uint64_t)t.maxDepth).c_str());
    }
    // 구간
    if (ResolveSelection()) {
        std::wstring range = m_sel.marked ? ShortTime(an.WallTime(m_sel.from)) : std::wstring(L"처음");
        range += L" ~ ";
        range += m_sel.to == kOpenEnd ? std::wstring(L"지금") : ShortTime(an.WallTime(m_sel.to));
        if (!line2.empty()) line2 += L"   |   ";
        line2 += Fmt(L"[%ls만 집계 중: %ls] 그래프에서 다시 누르면 전체", SectionName(m_sel).c_str(), range.c_str());
    } else if (m_cfg.opt.markMsg != 0 && (st.running || st.offline)) {
        std::vector<Section> secs;
        an.GetSections(secs);
        if (!line2.empty()) line2 += L"   |   ";
        if (secs.empty())
            line2 += Fmt(L"구간 표시 %ls: 아직 없음", MsgName(m_cfg.opt.markMsg).c_str());
        else
            line2 += Fmt(L"구간 표시 %u개 - 그래프에서 구간을 누르면 그 구간만 집계", (unsigned)secs.size() - 1);
    }

    CString text((line1 + L"\n" + line2).c_str());
    if (text != m_infoText) {
        m_infoText = text;
        m_info.SetWindowText(text);
    }
}

// ---------------------------------------------------------------------------------------------
// 목록 갱신
// ---------------------------------------------------------------------------------------------
void CMainFrame::SortStats()
{
    const int col = m_statSortCol;
    const bool desc = m_statSortDesc;
    std::sort(m_stats.begin(), m_stats.end(), [col, desc](const StatRow& a, const StatRow& b) {
        double ka = 0, kb = 0;
        switch (col) {
        case 0: ka = a.st.message; kb = b.st.message; break;
        case 1: ka = (double)a.st.count; kb = (double)b.st.count; break;
        case 2: ka = a.rate; kb = b.rate; break;
        case 3: ka = (double)a.queued; kb = (double)b.queued; break;
        case 4:
            ka = a.st.count ? (double)a.st.sumDur / (double)a.st.count : 0.0;
            kb = b.st.count ? (double)b.st.sumDur / (double)b.st.count : 0.0;
            break;
        case 5: ka = (double)a.st.maxDur; kb = (double)b.st.maxDur; break;
        case 6: ka = a.st.maxWait; kb = b.st.maxWait; break;
        }
        if (ka != kb) return desc ? ka > kb : ka < kb;
        if (a.st.count != b.st.count) return a.st.count > b.st.count;
        if (a.st.message != b.st.message) return a.st.message < b.st.message;
        return a.st.type < b.st.type;
    });
}

// 메시지 탭: 메시지마다 처리한 집계와 큐에 쌓여 있는 수를 한 줄에 보여 준다.
// 구간을 골랐으면 그 구간에 처리한 것과 구간이 끝날 때 큐에 있던 수로 바꾼다.
void CMainFrame::RefreshStats(bool force)
{
    if (!m_listStats.GetSafeHwnd()) return;
    const bool live = IsLive();
    if (!force && !live && !m_statsDirty) return;
    Analyzer& an = m_mon.Data();
    const bool sel = ResolveSelection();
    const bool closed = sel && m_sel.to != kOpenEnd;
    // 끝난 구간의 값은 거의 바뀌지 않는다. 기록 전체를 훑어 세므로 가끔만 다시 센다.
    if (closed && !force && !m_statsDirty && m_tick % 8 != 0) return;
    m_statsDirty = false;

    // 선택한 행을 기억해 두었다가 정렬 뒤에 다시 선택한다.
    uint64_t selKey = 0;
    bool hadSel = false;
    int selRow = m_listStats.GetNextItem(-1, LVNI_SELECTED);
    if (selRow >= 0 && (size_t)selRow < m_stats.size()) {
        selKey = StatKey(m_stats[selRow].st);
        hadSel = true;
    }

    std::vector<MsgStat> v;
    QueueSnapshot q;
    Totals t = an.GetTotals();
    double spanMs;
    if (sel) {
        an.GetStatsIn(m_sel.from, m_sel.to, v);
        an.GetQueueSnapshot(closed ? m_sel.to : 0, q);
        uint64_t from = m_sel.from > t.firstQpc ? m_sel.from : t.firstQpc;
        uint64_t to = closed ? m_sel.to : (live ? QpcNow() : t.lastQpc);
        spanMs = to > from ? an.TicksToMs(to - from) : 0.0;
    } else {
        an.GetStats(v);
        an.GetQueueSnapshot(0, q);
        spanMs = t.lastQpc > t.firstQpc ? an.TicksToMs(t.lastQpc - t.firstQpc) : 0.0;
    }
    // 큐에 쌓인 수: 지금(또는 기록의 끝)은 대상이 센 post 수로 추정한 값, 지나간 시각은 꺼낸 기록으로 되짚은 값.
    const bool useLive = !closed && q.liveKnown;
    const bool queueKnown = useLive || q.atQpc != 0;

    std::map<uint64_t, StatRow> rows;
    for (size_t i = 0; i < v.size(); i++) {
        StatRow& r = rows[StatKey(v[i])];
        r.st = v[i];
        r.rate = 0;
        r.queued = 0;
        r.queuedKnown = v[i].type == MQM_REC_MSG && queueKnown;
    }
    for (size_t i = 0; i < q.items.size(); i++) {
        const QueueItem& it = q.items[i];
        int64_t n = useLive ? it.liveCount : (int64_t)it.count;
        if (n <= 0) continue;
        MsgStat key;
        ZeroMemory(&key, sizeof(key));
        key.type = MQM_REC_MSG;
        key.message = it.message;
        std::map<uint64_t, StatRow>::iterator f = rows.find(StatKey(key));
        if (f == rows.end()) {
            // 큐에 쌓여 있지만 아직 하나도 꺼내지 않은 메시지
            StatRow r;
            r.st = key;
            r.rate = 0;
            f = rows.insert(std::make_pair(StatKey(key), r)).first;
        }
        f->second.queued = n;
        f->second.queuedKnown = true;
    }

    DWORD now = GetTickCount();
    double dt = m_rateTick ? (double)(now - m_rateTick) / 1000.0 : 0.0;
    const bool recent = live && !sel;  // 전체를 실시간으로 볼 때는 최근 1초의 속도를 보여 준다
    bool updateRate = recent && (m_rateTick == 0 || dt >= 0.9);
    m_stats.clear();
    m_stats.reserve(rows.size());
    for (std::map<uint64_t, StatRow>::iterator it = rows.begin(); it != rows.end(); ++it) {
        StatRow& r = it->second;
        if (recent) {
            RateState& rs = m_rates[it->first];
            if (updateRate) {
                rs.rate = (dt > 0 && r.st.count >= rs.prevCount) ? (double)(r.st.count - rs.prevCount) / dt : 0.0;
                rs.prevCount = r.st.count;
            }
            r.rate = rs.rate;
        } else {
            r.rate = spanMs > 0 ? (double)r.st.count * 1000.0 / spanMs : 0.0;
        }
        m_stats.push_back(r);
    }
    if (updateRate) m_rateTick = now ? now : 1;
    SortStats();

    // 열 제목: 끝난 구간을 골랐으면 "구간이 끝날 때"의 큐다.
    {
        static int shown = -1;
        int want = closed ? 1 : 0;
        if (shown != want) {
            shown = want;
            LVCOLUMN col;
            ZeroMemory(&col, sizeof(col));
            col.mask = LVCF_TEXT;
            col.pszText = const_cast<LPWSTR>(closed ? L"구간 끝의 큐" : L"큐에 쌓인 수");
            m_listStats.SetColumn(3, &col);
        }
    }

    m_listStats.SetItemCountEx((int)m_stats.size(), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    if (hadSel) {
        for (size_t i = 0; i < m_stats.size(); i++) {
            if (StatKey(m_stats[i].st) == selKey) {
                if ((int)i != selRow) {
                    m_listStats.SetItemState(selRow, 0, LVIS_SELECTED | LVIS_FOCUSED);
                    m_listStats.SetItemState((int)i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                }
                break;
            }
        }
    }
    m_listStats.Invalidate(FALSE);
}

void CMainFrame::SortPosts()
{
    const int col = m_postSortCol;
    const bool desc = m_postSortDesc;
    std::sort(m_posts.begin(), m_posts.end(), [col, desc](const PostStat& a, const PostStat& b) {
        double ka = 0, kb = 0;
        switch (col) {
        case 0: ka = a.message; kb = b.message; break;
        case 1: ka = a.tid; kb = b.tid; break;
        case 3: ka = (double)a.fail; kb = (double)b.fail; break;
        case 4: ka = (double)a.quota; kb = (double)b.quota; break;
        case 5: ka = (double)a.c0; kb = (double)b.c0; break;
        default: ka = (double)a.count; kb = (double)b.count; break;
        }
        if (ka != kb) return desc ? ka > kb : ka < kb;
        if (a.message != b.message) return a.message < b.message;
        if (a.tid != b.tid) return a.tid < b.tid;
        return a.c0 < b.c0;
    });
}

// 송신자 탭: 어디서 얼마나 보내는가. 구간을 골랐으면 그 구간에 보낸 것만 센다.
void CMainFrame::RefreshPosts(bool force)
{
    if (!m_listPost.GetSafeHwnd()) return;
    const bool live = IsLive();
    if (!force && !live && !m_postsDirty) return;
    const bool sel = ResolveSelection();
    if (sel && m_sel.to != kOpenEnd && !force && !m_postsDirty && m_tick % 8 != 0) return;
    m_postsDirty = false;
    if (sel) m_mon.Data().GetPostStatsIn(m_sel.from, m_sel.to, m_posts);
    else m_mon.Data().GetPostStats(m_posts);
    SortPosts();
    m_listPost.SetItemCountEx((int)m_posts.size(), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    m_listPost.Invalidate(FALSE);
}

void CMainFrame::RefreshAll(bool force)
{
    if (force) {
        m_statsDirty = true;
        m_postsDirty = true;
    }
    UpdateInfo();
    m_graph.Refresh();
    RefreshStats(force);
    RefreshPosts(force);
}

void CMainFrame::ShowTab(int tab)
{
    m_curTab = tab;
    if (!m_listStats.GetSafeHwnd()) return;
    m_listStats.ShowWindow(tab == TAB_MSG ? SW_SHOW : SW_HIDE);
    m_listPost.ShowWindow(tab == TAB_POST ? SW_SHOW : SW_HIDE);
}

void CMainFrame::OnTabChange(NMHDR*, LRESULT* pResult)
{
    *pResult = 0;
    ShowTab(m_tab.GetCurSel());
    RefreshCurrentTab(true);
}

void CMainFrame::RefreshCurrentTab(bool force)
{
    if (m_curTab == TAB_MSG) RefreshStats(force);
    else RefreshPosts(force);
}

void CMainFrame::OnTimer(UINT_PTR nIDEvent)
{
    if (nIDEvent != kTimerId) {
        CFrameWnd::OnTimer(nIDEvent);
        return;
    }
    m_tick++;
    LiveStatus st = m_mon.GetStatus();

    if (st.running && st.targetExited && !m_exitHandled) {
        // 대상이 끝났다. 마지막 내용을 한 번 더 그린다.
        m_exitHandled = true;
        RefreshAll(true);
        return;
    }

    // 명령줄로 받은 구간: 그 번호의 구간이 끝나면 고른다.
    if (m_pendingSection >= 0 && m_tick % 2 == 0) {
        std::vector<Section> secs;
        m_mon.Data().GetSections(secs);
        for (size_t i = secs.size(); i-- > 0;) {
            const Section& s = secs[i];
            if (!s.marked || (int)s.number != m_pendingSection || (s.to == kOpenEnd && !st.offline)) continue;
            m_pendingSection = -1;
            m_selOn = true;
            m_selFrom = s.from;
            m_graph.SetSelection(true, m_selFrom);
            RefreshAll(true);
            return;
        }
    }

    UpdateInfo();
    bool live = st.running && !st.paused && !st.targetExited;
    if (live) m_graph.Refresh();
    if (m_tick % 2 == 0) RefreshCurrentTab(false);
}

// ---------------------------------------------------------------------------------------------
// 목록 내용
// ---------------------------------------------------------------------------------------------
std::wstring CMainFrame::StatText(const StatRow& row, int col)
{
    const MsgStat& s = row.st;
    Analyzer& an = m_mon.Data();
    switch (col) {
    case 0:
        if (s.type == MQM_REC_GAP) return GapName(s.message);
        if (s.type == MQM_REC_SENT) return MsgName(s.message) + L" (Sent)";
        if (s.message == MQM_POSTCNT_OTHER) return L"(그 밖의 메시지)";
        return MsgName(s.message);
    case 1: return FmtCount(s.count);
    case 2: return s.count ? Fmt(L"%.1f", row.rate) : std::wstring();
    case 3: return row.queuedKnown ? FmtCount((uint64_t)(row.queued > 0 ? row.queued : 0)) : std::wstring();
    case 4: return s.count ? FmtMs(an.TicksToMs(s.sumDur) / (double)s.count) : std::wstring();
    case 5: return s.count ? FmtMs(an.TicksToMs(s.maxDur)) : std::wstring();
    case 6: return (s.type == MQM_REC_MSG && s.count) ? Fmt(L"%u", s.maxWait) : std::wstring();
    }
    return std::wstring();
}

std::wstring CMainFrame::PostText(const PostStat& p, int col)
{
    switch (col) {
    case 0: return MsgName(p.message);
    case 1: return Fmt(L"%u", p.tid);
    case 2: return FmtCount(p.count);
    case 3: return p.fail ? FmtCount(p.fail) : std::wstring();
    case 4: return p.quota ? FmtCount(p.quota) : std::wstring();
    case 5: return m_mon.Symbols().Resolve(p.c0);
    case 6: return m_mon.Symbols().Resolve(p.c1);
    case 7: return m_mon.Symbols().Resolve(p.c2);
    }
    return std::wstring();
}

void CMainFrame::OnGetDispInfoStats(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVDISPINFO* di = reinterpret_cast<NMLVDISPINFO*>(pNMHDR);
    *pResult = 0;
    if (!(di->item.mask & LVIF_TEXT) || di->item.cchTextMax <= 0) return;
    std::wstring s;
    size_t row = (size_t)di->item.iItem;
    if (row < m_stats.size()) s = StatText(m_stats[row], di->item.iSubItem);
    lstrcpynW(di->item.pszText, s.c_str(), di->item.cchTextMax);
}

void CMainFrame::OnGetDispInfoPost(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVDISPINFO* di = reinterpret_cast<NMLVDISPINFO*>(pNMHDR);
    *pResult = 0;
    if (!(di->item.mask & LVIF_TEXT) || di->item.cchTextMax <= 0) return;
    std::wstring s;
    size_t row = (size_t)di->item.iItem;
    if (row < m_posts.size()) s = PostText(m_posts[row], di->item.iSubItem);
    lstrcpynW(di->item.pszText, s.c_str(), di->item.cchTextMax);
}

void CMainFrame::OnColumnClickStats(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLISTVIEW* lv = reinterpret_cast<NMLISTVIEW*>(pNMHDR);
    *pResult = 0;
    if (lv->iSubItem == m_statSortCol) {
        m_statSortDesc = !m_statSortDesc;
    } else {
        m_statSortCol = lv->iSubItem;
        m_statSortDesc = lv->iSubItem >= 1;  // 숫자 열은 큰 값부터
    }
    RefreshStats(true);
}

void CMainFrame::OnColumnClickPost(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLISTVIEW* lv = reinterpret_cast<NMLISTVIEW*>(pNMHDR);
    *pResult = 0;
    if (lv->iSubItem > 5) return;
    if (lv->iSubItem == m_postSortCol) {
        m_postSortDesc = !m_postSortDesc;
    } else {
        m_postSortCol = lv->iSubItem;
        m_postSortDesc = lv->iSubItem >= 2 && lv->iSubItem <= 4;
    }
    RefreshPosts(true);
}

// 메시지를 두 번 누르면 송신자 탭에서 그 메시지를 가장 많이 보내는 곳으로 간다.
void CMainFrame::OnDblClkStats(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMITEMACTIVATE* ia = reinterpret_cast<NMITEMACTIVATE*>(pNMHDR);
    *pResult = 0;
    if (ia->iItem < 0 || (size_t)ia->iItem >= m_stats.size()) return;
    const MsgStat st = m_stats[ia->iItem].st;
    if (st.type != MQM_REC_MSG || st.message == MQM_POSTCNT_OTHER) return;
    if (!m_cfg.opt.postTrace && !m_mon.IsOffline()) {
        AfxMessageBox(L"송신자 추적이 꺼져 있습니다.\n\n옵션 > PostMessage 송신자 추적을 켜면 이 메시지를 어디서 보내는지 볼 수 있습니다.",
                      MB_ICONINFORMATION);
        return;
    }
    SelectTab(TAB_POST);
    int best = -1;
    for (size_t i = 0; i < m_posts.size(); i++) {
        if (m_posts[i].message != st.message) continue;
        if (best < 0 || m_posts[i].count > m_posts[best].count) best = (int)i;
    }
    if (best < 0) {
        AfxMessageBox(L"이 메시지를 보낸 기록이 없습니다.\n\n대상 프로세스 안에서 PostMessage로 보낸 것만 추적합니다. "
                      L"다른 프로세스가 보낸 것, 입력·타이머·그리기처럼 시스템이 만드는 메시지는 나오지 않습니다.",
                      MB_ICONINFORMATION);
        return;
    }
    int old = m_listPost.GetNextItem(-1, LVNI_SELECTED);
    if (old >= 0) m_listPost.SetItemState(old, 0, LVIS_SELECTED | LVIS_FOCUSED);
    m_listPost.SetItemState(best, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    m_listPost.EnsureVisible(best, FALSE);
    m_listPost.SetFocus();
}

void CMainFrame::OnDblClkPost(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMITEMACTIVATE* ia = reinterpret_cast<NMITEMACTIVATE*>(pNMHDR);
    *pResult = 0;
    if (ia->iItem < 0 || (size_t)ia->iItem >= m_posts.size()) return;
    // 호출 위치의 소스를 새 창에 보여 준다.
    const PostStat& p = m_posts[ia->iItem];
    CWaitCursor wait;  // 처음 보는 모듈은 심볼을 읽느라 잠깐 걸릴 수 있다
    std::vector<uint64_t> stack;
    m_mon.Data().GetStack(p.c0, p.c1, p.c2, stack);
    std::wstring title = L"송신 위치 - " + MsgName(p.message) +
                         Fmt(L"  (스레드 %u, %ls건)", p.tid, FmtCount(p.count).c_str());
    m_sourceWnd.ShowCall(&m_mon.Symbols(), stack, title);
}

void CMainFrame::OnCustomDrawStats(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVCUSTOMDRAW* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(pNMHDR);
    *pResult = CDRF_DODEFAULT;
    if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
        *pResult = CDRF_NOTIFYITEMDRAW;
    } else if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
        size_t row = (size_t)cd->nmcd.dwItemSpec;
        if (row < m_stats.size()) {
            const MsgStat& s = m_stats[row].st;
            if (s.type == MQM_REC_SENT) cd->clrText = kSentText;
            else if (s.type == MQM_REC_GAP) cd->clrText = kGapText;
            if (s.over > 0) cd->clrTextBk = kOverBack;
        }
        *pResult = CDRF_NEWFONT;
    }
}
