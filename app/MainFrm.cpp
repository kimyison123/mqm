#include "pch.h"
#include "MainFrm.h"
#include "Dialogs.h"
#include "resource.h"
#include "../core/msgnames.h"
#include "../core/format.h"
#include "../core/diagnose.h"
#include <algorithm>

using namespace mqm;

namespace {

const UINT_PTR kTimerId = 1;
const UINT kTimerMs = 250;
const size_t kLiveLogRows = 50000;    // 실시간으로 따라갈 때 보여 주는 최근 행 수
const size_t kFullLogRows = 1000000;  // 고정했을 때 보여 주는 최대 행 수

enum { TAB_INC = 0, TAB_STATS = 1, TAB_QUEUE = 2, TAB_LOG = 3, TAB_POST = 4, TAB_HOT = 5 };
const size_t kSeriesAll = 36000;      // 시계열 전체 (100 ms 칸으로 1시간)
const size_t kIncSamples = 200;       // 문제 구간 하나에서 보여 주는 호출 스택 수 (최근 것부터)

const COLORREF kOverBack = RGB(255, 226, 222);
const COLORREF kSentText = RGB(32, 84, 170);
const COLORREF kGapText = RGB(150, 100, 20);
const COLORREF kPostText = RGB(110, 110, 110);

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

}  // namespace

BEGIN_MESSAGE_MAP(CMainFrame, CFrameWnd)
    ON_WM_CREATE()
    ON_WM_SIZE()
    ON_WM_TIMER()
    ON_WM_CLOSE()
    ON_WM_DESTROY()
    ON_WM_GETMINMAXINFO()
    ON_WM_CONTEXTMENU()
    ON_MESSAGE(WM_MQM_GRAPHCLICK, &CMainFrame::OnGraphClick)

    ON_COMMAND(ID_FILE_ATTACH, &CMainFrame::OnFileAttach)
    ON_COMMAND(ID_FILE_DETACH, &CMainFrame::OnFileDetach)
    ON_COMMAND(ID_FILE_OPENLOG, &CMainFrame::OnFileOpenLog)
    ON_COMMAND(ID_FILE_SAVELOG, &CMainFrame::OnFileSaveLog)
    ON_COMMAND(ID_FILE_OPENCAPDIR, &CMainFrame::OnFileOpenCapDir)
    ON_COMMAND(ID_FILE_QUIT, &CMainFrame::OnFileQuit)
    ON_COMMAND(ID_VIEW_PAUSE, &CMainFrame::OnViewPause)
    ON_COMMAND(ID_VIEW_CLEAR, &CMainFrame::OnViewClear)
    ON_COMMAND(ID_VIEW_AUTOSCROLL, &CMainFrame::OnViewFollow)
    ON_COMMAND_RANGE(ID_VIEW_RANGE_30, ID_VIEW_RANGE_ALL, &CMainFrame::OnViewRange)
    ON_COMMAND_RANGE(ID_VIEW_GRAPH_CAUSE, ID_VIEW_GRAPH_BYMSG, &CMainFrame::OnViewGraph)
    ON_COMMAND_RANGE(ID_VIEW_ROW_QUEUE, ID_VIEW_ROW_OCC, &CMainFrame::OnViewRow)
    ON_COMMAND(ID_LOG_ONLYOVER, &CMainFrame::OnLogOnlyOver)
    ON_COMMAND(ID_LOG_SHOWPOST, &CMainFrame::OnLogShowPost)
    ON_COMMAND(ID_LOG_SHOWPROBE, &CMainFrame::OnLogShowProbe)
    ON_COMMAND(ID_LOG_FILTERMSG, &CMainFrame::OnLogFilterMsg)
    ON_COMMAND(ID_LOG_FILTERCLEAR, &CMainFrame::OnLogFilterClear)
    ON_COMMAND(ID_OPT_SENT, &CMainFrame::OnOptSent)
    ON_COMMAND(ID_OPT_POSTTRACE, &CMainFrame::OnOptPostTrace)
    ON_COMMAND(ID_OPT_AUTOCAPTURE, &CMainFrame::OnOptAutoCapture)
    ON_COMMAND(ID_OPT_SETTINGS, &CMainFrame::OnOptSettings)
    ON_COMMAND(ID_OPT_SYSLOOPS, &CMainFrame::OnOptSysLoops)
    ON_COMMAND(ID_OPT_SAMPLE, &CMainFrame::OnOptSample)

    ON_UPDATE_COMMAND_UI(ID_FILE_DETACH, &CMainFrame::OnUpdateDetach)
    ON_UPDATE_COMMAND_UI(ID_FILE_SAVELOG, &CMainFrame::OnUpdateSaveLog)
    ON_UPDATE_COMMAND_UI(ID_VIEW_PAUSE, &CMainFrame::OnUpdatePause)
    ON_UPDATE_COMMAND_UI(ID_VIEW_AUTOSCROLL, &CMainFrame::OnUpdateFollow)
    ON_UPDATE_COMMAND_UI_RANGE(ID_VIEW_RANGE_30, ID_VIEW_RANGE_ALL, &CMainFrame::OnUpdateRange)
    ON_UPDATE_COMMAND_UI_RANGE(ID_VIEW_GRAPH_CAUSE, ID_VIEW_GRAPH_BYMSG, &CMainFrame::OnUpdateViewGraph)
    ON_UPDATE_COMMAND_UI_RANGE(ID_VIEW_ROW_QUEUE, ID_VIEW_ROW_OCC, &CMainFrame::OnUpdateViewRow)
    ON_UPDATE_COMMAND_UI(ID_LOG_ONLYOVER, &CMainFrame::OnUpdateOnlyOver)
    ON_UPDATE_COMMAND_UI(ID_LOG_SHOWPOST, &CMainFrame::OnUpdateShowPost)
    ON_UPDATE_COMMAND_UI(ID_LOG_SHOWPROBE, &CMainFrame::OnUpdateShowProbe)
    ON_UPDATE_COMMAND_UI(ID_LOG_FILTERMSG, &CMainFrame::OnUpdateFilterMsg)
    ON_UPDATE_COMMAND_UI(ID_LOG_FILTERCLEAR, &CMainFrame::OnUpdateFilterClear)
    ON_UPDATE_COMMAND_UI(ID_OPT_SENT, &CMainFrame::OnUpdateOptSent)
    ON_UPDATE_COMMAND_UI(ID_OPT_POSTTRACE, &CMainFrame::OnUpdateOptPostTrace)
    ON_UPDATE_COMMAND_UI(ID_OPT_AUTOCAPTURE, &CMainFrame::OnUpdateOptAutoCapture)
    ON_UPDATE_COMMAND_UI(ID_OPT_SYSLOOPS, &CMainFrame::OnUpdateOptSysLoops)
    ON_UPDATE_COMMAND_UI(ID_OPT_SAMPLE, &CMainFrame::OnUpdateOptSample)

    ON_NOTIFY(TCN_SELCHANGE, IDC_TAB, &CMainFrame::OnTabChange)
    ON_NOTIFY(LVN_GETDISPINFO, IDC_LIST_STATS, &CMainFrame::OnGetDispInfoStats)
    ON_NOTIFY(LVN_GETDISPINFO, IDC_LIST_LOG, &CMainFrame::OnGetDispInfoLog)
    ON_NOTIFY(LVN_GETDISPINFO, IDC_LIST_POST, &CMainFrame::OnGetDispInfoPost)
    ON_NOTIFY(LVN_GETDISPINFO, IDC_LIST_QUEUE, &CMainFrame::OnGetDispInfoQueue)
    ON_NOTIFY(NM_DBLCLK, IDC_LIST_QUEUE, &CMainFrame::OnDblClkQueue)
    ON_NOTIFY(LVN_COLUMNCLICK, IDC_LIST_STATS, &CMainFrame::OnColumnClickStats)
    ON_NOTIFY(LVN_COLUMNCLICK, IDC_LIST_POST, &CMainFrame::OnColumnClickPost)
    ON_NOTIFY(NM_DBLCLK, IDC_LIST_STATS, &CMainFrame::OnDblClkStats)
    ON_NOTIFY(NM_DBLCLK, IDC_LIST_POST, &CMainFrame::OnDblClkPost)
    ON_NOTIFY(LVN_GETDISPINFO, IDC_LIST_HOT, &CMainFrame::OnGetDispInfoHot)
    ON_NOTIFY(NM_DBLCLK, IDC_LIST_HOT, &CMainFrame::OnDblClkHot)
    ON_NOTIFY(NM_DBLCLK, IDC_LIST_LOG, &CMainFrame::OnDblClkLog)
    ON_NOTIFY(NM_CLICK, IDC_LIST_LOG, &CMainFrame::OnClickLog)
    ON_NOTIFY(NM_CUSTOMDRAW, IDC_LIST_LOG, &CMainFrame::OnCustomDrawLog)
    ON_NOTIFY(NM_CUSTOMDRAW, IDC_LIST_STATS, &CMainFrame::OnCustomDrawStats)
    ON_NOTIFY(LVN_GETDISPINFO, IDC_LIST_INC, &CMainFrame::OnGetDispInfoInc)
    ON_NOTIFY(NM_DBLCLK, IDC_LIST_INC, &CMainFrame::OnDblClkInc)
    ON_NOTIFY(NM_CUSTOMDRAW, IDC_LIST_INC, &CMainFrame::OnCustomDrawInc)
END_MESSAGE_MAP()

CMainFrame::CMainFrame()
    : m_dpi(96), m_curTab(TAB_INC), m_tick(0), m_exitHandled(false), m_incDirty(true), m_rateTick(0), m_statSortCol(6),
      m_statSortDesc(true), m_statSpanMs(0), m_statsDirty(true), m_showPost(false), m_showProbe(false),
      m_followLog(true), m_logDirty(true), m_queueAtQpc(0), m_queueDirty(true), m_postSortCol(2), m_postSortDesc(true), m_postsDirty(true),
      m_hotDirty(true)
{
}

CMainFrame::~CMainFrame()
{
}

BOOL CMainFrame::CreateFrame()
{
    LoadConfig();
    LPCTSTR cls = AfxRegisterWndClass(0, ::LoadCursor(NULL, IDC_ARROW), (HBRUSH)(COLOR_BTNFACE + 1),
                                      ::LoadIcon(NULL, IDI_APPLICATION));
    return Create(cls, L"mqm", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CRect(60, 60, 1260, 860));
}

int CMainFrame::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
    if (CFrameWnd::OnCreate(lpCreateStruct) == -1) return -1;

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
    m_tab.InsertItem(TAB_INC, L"문제 구간");
    m_tab.InsertItem(TAB_STATS, L"메시지별 집계");
    m_tab.InsertItem(TAB_QUEUE, L"큐 내용");
    m_tab.InsertItem(TAB_LOG, L"메시지 로그");
    m_tab.InsertItem(TAB_POST, L"송신자");
    m_tab.InsertItem(TAB_HOT, L"지연 지점");
    CreateLists();

    SetWindowPos(NULL, 0, 0, Dpi(1200), Dpi(800), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowTab(TAB_INC);
    Layout();
    UpdateTitle();
    UpdateInfo();
    LoadUserMsgNames(ExeDir() + L"mqm_messages.txt");
    SetTimer(kTimerId, kTimerMs, NULL);
    return 0;
}

// 그래프 메뉴: 보기 메뉴의 하위 메뉴와 그래프를 오른쪽 클릭했을 때의 메뉴가 같이 쓴다.
void CMainFrame::FillGraphMenu(CMenu& m)
{
    m.AppendMenu(MF_STRING, ID_VIEW_GRAPH_CAUSE, L"원인 띠 - 밀린 구간과 그 원인(&1)");
    m.AppendMenu(MF_STRING, ID_VIEW_GRAPH_FLOW, L"큐 흐름 - 쌓인 수, 들어온 수와 꺼낸 수, 대기, 점유(&2)");
    m.AppendMenu(MF_STRING, ID_VIEW_GRAPH_TIMELINE, L"스레드 시간표 - UI 스레드가 한 일을 시간순으로(&3)");
    m.AppendMenu(MF_STRING, ID_VIEW_GRAPH_BYMSG, L"메시지별 - 어떤 메시지가 쌓이고 시간을 쓰는지(&4)");
    m.AppendMenu(MF_SEPARATOR);
    // 원인 띠와 큐 흐름에서 그릴 줄. 보기 방식마다 따로 기억한다.
    m.AppendMenu(MF_STRING, ID_VIEW_ROW_QUEUE, L"줄 표시: 큐에 쌓인 수(&Q)");
    m.AppendMenu(MF_STRING, ID_VIEW_ROW_RATE, L"줄 표시: 초당 들어온 수와 꺼낸 수(&R)");
    m.AppendMenu(MF_STRING, ID_VIEW_ROW_WAIT, L"줄 표시: 큐 대기 시간(&W)");
    m.AppendMenu(MF_STRING, ID_VIEW_ROW_OCC, L"줄 표시: UI 스레드 점유(&O)");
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
    file.AppendMenu(MF_STRING, ID_FILE_OPENCAPDIR, L"자동 기록 폴더 열기(&F)");
    file.AppendMenu(MF_SEPARATOR);
    file.AppendMenu(MF_STRING, ID_FILE_QUIT, L"끝내기(&X)");
    bar.AppendMenu(MF_POPUP, (UINT_PTR)file.Detach(), L"파일(&F)");

    CMenu view;
    view.CreatePopupMenu();
    view.AppendMenu(MF_STRING, ID_VIEW_PAUSE, L"수집 일시정지(&P)");
    view.AppendMenu(MF_STRING, ID_VIEW_CLEAR, L"집계 초기화(&C)");
    view.AppendMenu(MF_SEPARATOR);
    CMenu graph;
    graph.CreatePopupMenu();
    FillGraphMenu(graph);
    view.AppendMenu(MF_POPUP, (UINT_PTR)graph.Detach(), L"그래프(&G)");
    view.AppendMenu(MF_SEPARATOR);
    view.AppendMenu(MF_STRING, ID_VIEW_RANGE_30, L"그래프 범위: 30초");
    view.AppendMenu(MF_STRING, ID_VIEW_RANGE_60, L"그래프 범위: 1분");
    view.AppendMenu(MF_STRING, ID_VIEW_RANGE_300, L"그래프 범위: 5분");
    view.AppendMenu(MF_STRING, ID_VIEW_RANGE_600, L"그래프 범위: 10분");
    view.AppendMenu(MF_STRING, ID_VIEW_RANGE_ALL, L"그래프 범위: 전체 (최대 1시간)");
    bar.AppendMenu(MF_POPUP, (UINT_PTR)view.Detach(), L"보기(&V)");

    CMenu log;
    log.CreatePopupMenu();
    log.AppendMenu(MF_STRING, ID_VIEW_AUTOSCROLL, L"실시간 갱신 (끄면 현재 내용에 고정)(&R)");
    log.AppendMenu(MF_SEPARATOR);
    log.AppendMenu(MF_STRING, ID_LOG_ONLYOVER, L"임계 초과만 보기(&T)");
    log.AppendMenu(MF_STRING, ID_LOG_FILTERMSG, L"집계에서 선택한 메시지만 보기(&M)");
    log.AppendMenu(MF_STRING, ID_LOG_FILTERCLEAR, L"필터 해제(&C)");
    log.AppendMenu(MF_SEPARATOR);
    log.AppendMenu(MF_STRING, ID_LOG_SHOWPOST, L"Post 호출 표시(&P)");
    log.AppendMenu(MF_STRING, ID_LOG_SHOWPROBE, L"프로브 표시(&B)");
    bar.AppendMenu(MF_POPUP, (UINT_PTR)log.Detach(), L"로그(&L)");

    CMenu opt;
    opt.CreatePopupMenu();
    opt.AppendMenu(MF_STRING, ID_OPT_SAMPLE, L"오래 걸리는 처리의 호출 스택 채집(&K)");
    opt.AppendMenu(MF_STRING, ID_OPT_POSTTRACE, L"PostMessage 송신자 추적(&P)");
    opt.AppendMenu(MF_STRING, ID_OPT_AUTOCAPTURE, L"임계 초과 시 자동 기록(&A)");
    opt.AppendMenu(MF_SEPARATOR);
    // 아래 둘은 대상의 메시지 하나하나에 커널을 거치는 훅이 걸려 대상이 느려진다. 필요할 때만 켠다.
    opt.AppendMenu(MF_STRING, ID_OPT_SENT, L"Sent 메시지 하나씩 측정 - 대상이 느려짐(&S)");
    opt.AppendMenu(MF_STRING, ID_OPT_SYSLOOPS, L"시스템 내부 루프(메뉴, 창 이동)의 메시지도 기록 - 대상이 느려짐(&L)");
    opt.AppendMenu(MF_SEPARATOR);
    opt.AppendMenu(MF_STRING, ID_OPT_SETTINGS, L"설정(&E)...");
    bar.AppendMenu(MF_POPUP, (UINT_PTR)opt.Detach(), L"옵션(&O)");

    SetMenu(&bar);
    m_hMenuDefault = bar.Detach();  // 프레임이 메뉴를 다시 설정할 때 쓰는 기본 메뉴
}

void CMainFrame::CreateLists()
{
    const DWORD style = WS_CHILD | WS_BORDER | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_SINGLESEL;
    const DWORD ex = LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP;
    CRect r(0, 0, 10, 10);

    m_listInc.Create(style, r, this, IDC_LIST_INC);
    m_listInc.SetExtendedStyle(ex);
    m_listInc.SetFont(&m_font);
    m_listInc.InsertColumn(0, L"시작", LVCFMT_LEFT, Dpi(100));
    m_listInc.InsertColumn(1, L"길이(초)", LVCFMT_RIGHT, Dpi(100));
    m_listInc.InsertColumn(2, L"원인", LVCFMT_LEFT, Dpi(130));
    m_listInc.InsertColumn(3, L"멈춘 방식 (CPU 사용 / 기다린 대상)", LVCFMT_LEFT, Dpi(330));
    m_listInc.InsertColumn(4, L"최대 대기(ms)", LVCFMT_RIGHT, Dpi(100));
    m_listInc.InsertColumn(5, L"큐 최대(건)", LVCFMT_RIGHT, Dpi(90));
    m_listInc.InsertColumn(6, L"내용", LVCFMT_LEFT, Dpi(480));
    m_listInc.InsertColumn(7, L"붙잡혀 있던 곳 (호출 스택 표본)", LVCFMT_LEFT, Dpi(420));

    m_listStats.Create(style, r, this, IDC_LIST_STATS);
    m_listStats.SetExtendedStyle(ex);
    m_listStats.SetFont(&m_font);
    m_listStats.InsertColumn(0, L"종류", LVCFMT_LEFT, Dpi(70));
    m_listStats.InsertColumn(1, L"메시지", LVCFMT_LEFT, Dpi(260));
    m_listStats.InsertColumn(2, L"건수", LVCFMT_RIGHT, Dpi(90));
    m_listStats.InsertColumn(3, L"초당", LVCFMT_RIGHT, Dpi(80));
    m_listStats.InsertColumn(4, L"평균 처리(ms)", LVCFMT_RIGHT, Dpi(100));
    m_listStats.InsertColumn(5, L"최대 처리(ms)", LVCFMT_RIGHT, Dpi(100));
    m_listStats.InsertColumn(6, L"누적 처리(ms)", LVCFMT_RIGHT, Dpi(110));
    m_listStats.InsertColumn(7, L"점유율(%)", LVCFMT_RIGHT, Dpi(80));
    m_listStats.InsertColumn(8, L"평균 대기(ms)", LVCFMT_RIGHT, Dpi(100));
    m_listStats.InsertColumn(9, L"최대 대기(ms)", LVCFMT_RIGHT, Dpi(100));
    m_listStats.InsertColumn(10, L"임계 초과", LVCFMT_RIGHT, Dpi(80));

    m_listLog.Create(style, r, this, IDC_LIST_LOG);
    m_listLog.SetExtendedStyle(ex);
    m_listLog.SetFont(&m_font);
    m_listLog.InsertColumn(0, L"시각", LVCFMT_LEFT, Dpi(100));
    m_listLog.InsertColumn(1, L"종류", LVCFMT_LEFT, Dpi(70));
    m_listLog.InsertColumn(2, L"메시지", LVCFMT_LEFT, Dpi(240));
    m_listLog.InsertColumn(3, L"창", LVCFMT_LEFT, Dpi(80));
    m_listLog.InsertColumn(4, L"wParam", LVCFMT_LEFT, Dpi(100));
    m_listLog.InsertColumn(5, L"lParam", LVCFMT_LEFT, Dpi(100));
    m_listLog.InsertColumn(6, L"대기(ms)", LVCFMT_RIGHT, Dpi(80));
    m_listLog.InsertColumn(7, L"처리(ms)", LVCFMT_RIGHT, Dpi(80));
    m_listLog.InsertColumn(8, L"비고", LVCFMT_LEFT, Dpi(320));

    m_listQueue.Create(style, r, this, IDC_LIST_QUEUE);
    m_listQueue.SetExtendedStyle(ex);
    m_listQueue.SetFont(&m_font);
    m_listQueue.InsertColumn(0, L"메시지", LVCFMT_LEFT, Dpi(360));
    m_listQueue.InsertColumn(1, L"지금 (추정)", LVCFMT_RIGHT, Dpi(120));
    m_listQueue.InsertColumn(2, L"비율(%)", LVCFMT_RIGHT, Dpi(70));
    m_listQueue.InsertColumn(3, L"과거 시점의 건수", LVCFMT_RIGHT, Dpi(120));
    m_listQueue.InsertColumn(4, L"가장 오래 기다린 것(ms)", LVCFMT_RIGHT, Dpi(160));
    m_listQueue.InsertColumn(5, L"과거 시점", LVCFMT_LEFT, Dpi(260));

    m_listPost.Create(style, r, this, IDC_LIST_POST);
    m_listPost.SetExtendedStyle(ex);
    m_listPost.SetFont(&m_font);
    m_listPost.InsertColumn(0, L"메시지", LVCFMT_LEFT, Dpi(220));
    m_listPost.InsertColumn(1, L"호출 스레드", LVCFMT_RIGHT, Dpi(90));
    m_listPost.InsertColumn(2, L"건수", LVCFMT_RIGHT, Dpi(90));
    m_listPost.InsertColumn(3, L"실패", LVCFMT_RIGHT, Dpi(70));
    m_listPost.InsertColumn(4, L"한도 초과", LVCFMT_RIGHT, Dpi(80));
    m_listPost.InsertColumn(5, L"호출 위치", LVCFMT_LEFT, Dpi(330));
    m_listPost.InsertColumn(6, L"상위 호출 1", LVCFMT_LEFT, Dpi(300));
    m_listPost.InsertColumn(7, L"상위 호출 2", LVCFMT_LEFT, Dpi(300));

    m_listHot.Create(style, r, this, IDC_LIST_HOT);
    m_listHot.SetExtendedStyle(ex);
    m_listHot.SetFont(&m_font);
    m_listHot.InsertColumn(0, L"표본 수", LVCFMT_RIGHT, Dpi(80));
    m_listHot.InsertColumn(1, L"비율(%)", LVCFMT_RIGHT, Dpi(70));
    m_listHot.InsertColumn(2, L"붙잡혀 있던 곳 (함수)", LVCFMT_LEFT, Dpi(420));
    m_listHot.InsertColumn(3, L"멈춘 방식 (CPU 사용 / 기다린 대상)", LVCFMT_LEFT, Dpi(360));
    m_listHot.InsertColumn(4, L"파일", LVCFMT_LEFT, Dpi(200));
    m_listHot.InsertColumn(5, L"줄", LVCFMT_RIGHT, Dpi(60));
    m_listHot.InsertColumn(6, L"마지막 시각", LVCFMT_LEFT, Dpi(110));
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
    m_listInc.MoveWindow(0, y, rc.Width(), listH);
    m_listStats.MoveWindow(0, y, rc.Width(), listH);
    m_listLog.MoveWindow(0, y, rc.Width(), listH);
    m_listPost.MoveWindow(0, y, rc.Width(), listH);
    m_listQueue.MoveWindow(0, y, rc.Width(), listH);
    m_listHot.MoveWindow(0, y, rc.Width(), listH);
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
    m_cfg.probeIntervalMs = (int)app->GetProfileInt(sec, L"ProbeMs", 200);
    m_cfg.autoCapture = app->GetProfileInt(sec, L"AutoCapture", 1) != 0;
    m_cfg.preSec = (int)app->GetProfileInt(sec, L"PreSec", 5);
    m_cfg.postSec = (int)app->GetProfileInt(sec, L"PostSec", 3);
    // 예전 버전은 Sent 측정이 기본으로 켜져 있었다(값 이름 "Sent"). 부담이 커서 기본을 끔으로 바꾸면서 이름도 바꿨다.
    m_cfg.opt.sent = app->GetProfileInt(sec, L"SentHook", 0) != 0;
    m_cfg.opt.sysLoops = app->GetProfileInt(sec, L"SysLoops", 0) != 0;
    m_cfg.sampleStacks = app->GetProfileInt(sec, L"SampleStacks", 1) != 0;
    m_cfg.opt.postTrace = app->GetProfileInt(sec, L"PostTrace", 0) != 0;
    m_cfg.captureDir = (LPCWSTR)app->GetProfileString(sec, L"CaptureDir", L"");
    if (m_cfg.thrWaitMs == 0) m_cfg.thrWaitMs = 200;
    if (m_cfg.thrDurMs <= 0) m_cfg.thrDurMs = 50.0;

    m_graph.SetMode((int)app->GetProfileInt(sec, L"GraphMode", GV_CAUSE));
    int rows = (int)app->GetProfileInt(sec, L"GraphRowsCause", GR_QUEUE | GR_WAIT | GR_OCC) & GR_ALL;
    m_graph.SetRows(GV_CAUSE, rows ? rows : (GR_QUEUE | GR_WAIT | GR_OCC));
    rows = (int)app->GetProfileInt(sec, L"GraphRowsFlow", GR_ALL) & GR_ALL;
    m_graph.SetRows(GV_FLOW, rows ? rows : GR_ALL);
}

void CMainFrame::SaveConfig()
{
    CWinApp* app = AfxGetApp();
    const wchar_t* sec = L"Settings";
    app->WriteProfileInt(sec, L"ThrWaitMs", (int)m_cfg.thrWaitMs);
    app->WriteProfileInt(sec, L"ThrDurUs", (int)(m_cfg.thrDurMs * 1000.0));
    app->WriteProfileInt(sec, L"ProbeMs", m_cfg.probeIntervalMs);
    app->WriteProfileInt(sec, L"AutoCapture", m_cfg.autoCapture ? 1 : 0);
    app->WriteProfileInt(sec, L"PreSec", m_cfg.preSec);
    app->WriteProfileInt(sec, L"PostSec", m_cfg.postSec);
    app->WriteProfileInt(sec, L"SentHook", m_cfg.opt.sent ? 1 : 0);
    app->WriteProfileInt(sec, L"SysLoops", m_cfg.opt.sysLoops ? 1 : 0);
    app->WriteProfileInt(sec, L"SampleStacks", m_cfg.sampleStacks ? 1 : 0);
    app->WriteProfileInt(sec, L"PostTrace", m_cfg.opt.postTrace ? 1 : 0);
    app->WriteProfileString(sec, L"CaptureDir", m_cfg.captureDir.c_str());
    app->WriteProfileInt(sec, L"GraphMode", m_graph.Mode());
    app->WriteProfileInt(sec, L"GraphRowsCause", m_graph.Rows(GV_CAUSE));
    app->WriteProfileInt(sec, L"GraphRowsFlow", m_graph.Rows(GV_FLOW));
}

void CMainFrame::ApplyConfig()
{
    m_mon.ApplyConfig(m_cfg);
    SaveConfig();
    m_logDirty = true;
    m_statsDirty = true;
    m_incDirty = true;  // 임계값이 바뀌면 밀린 구간도 달라진다
    m_graph.Refresh();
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
    // "/tab N": 처음에 보여 줄 탭 (0 문제 구간, 1 집계, 2 큐 내용, 3 로그, 4 송신자, 5 지연 지점)
    // "/graph N": 그래프 보기 방식 (0 원인 띠, 1 큐 흐름, 2 스레드 시간표, 3 메시지별)
    for (int i = 1; i + 1 < __argc; i++) {
        int n = _wtoi(__wargv[i + 1]);
        if (_wcsicmp(__wargv[i], L"/tab") == 0) {
            if (n >= 0 && n < m_tab.GetItemCount()) SelectTab(n);
        } else if (_wcsicmp(__wargv[i], L"/graph") == 0) {
            if (n >= 0 && n < GV_COUNT) m_graph.SetMode(n);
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
    m_lastCapture.clear();
    m_exitHandled = false;
    m_rates.clear();
    m_rateTick = 0;
    m_followLog = true;
    m_queueAtQpc = 0;
    if (m_sourceWnd.GetSafeHwnd()) m_sourceWnd.ShowWindow(SW_HIDE);  // 이전 대상의 주소를 보고 있다
    m_incs.clear();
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
        ok = m_mon.LoadFile(path, err);
    }
    if (!ok) {
        AfxMessageBox(err.c_str(), MB_ICONERROR);
        return;
    }
    m_cfg.thrWaitMs = m_mon.Config().thrWaitMs;
    m_cfg.thrDurMs = m_mon.Config().thrDurMs;
    m_logPath = path;
    m_rates.clear();
    m_followLog = false;
    m_queueAtQpc = 0;
    if (m_sourceWnd.GetSafeHwnd()) m_sourceWnd.ShowWindow(SW_HIDE);
    m_incs.clear();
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

void CMainFrame::OnFileOpenCapDir()
{
    std::wstring dir = m_cfg.captureDir.empty() ? ExeDir() + L"captures" : m_cfg.captureDir;
    ::CreateDirectoryW(dir.c_str(), NULL);
    ::ShellExecuteW(m_hWnd, L"open", dir.c_str(), NULL, NULL, SW_SHOWNORMAL);
}

void CMainFrame::OnFileQuit()
{
    PostMessage(WM_CLOSE);
}

// ---------------------------------------------------------------------------------------------
// 보기 / 로그 / 옵션 명령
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

void CMainFrame::OnViewFollow()
{
    m_followLog = !m_followLog;
    m_logDirty = true;
    if (m_followLog) m_queueAtQpc = 0;
    m_queueDirty = true;
    RefreshLog(true, !m_followLog);
}

void CMainFrame::OnViewRange(UINT id)
{
    m_graph.SetRangeSec(RangeSecOf(id));
}

void CMainFrame::OnViewGraph(UINT id)
{
    m_graph.SetMode((int)(id - ID_VIEW_GRAPH_CAUSE));
    SaveConfig();
}

void CMainFrame::OnViewRow(UINT id)
{
    int mode = m_graph.Mode();
    if (mode != GV_CAUSE && mode != GV_FLOW) return;
    int mask = m_graph.Rows(mode) ^ (1 << (id - ID_VIEW_ROW_QUEUE));
    if (mask == 0) return;  // 마지막 한 줄은 끄지 않는다
    m_graph.SetRows(mode, mask);
    SaveConfig();
}

void CMainFrame::OnContextMenu(CWnd* pWnd, CPoint point)
{
    if (pWnd != &m_graph) {
        CFrameWnd::OnContextMenu(pWnd, point);
        return;
    }
    if (point.x == -1 && point.y == -1) {  // 키보드로 연 경우
        CRect rc;
        m_graph.GetWindowRect(&rc);
        point = rc.TopLeft();
    }
    CMenu menu;
    menu.CreatePopupMenu();
    FillGraphMenu(menu);
    // 주인을 프레임으로 해야 체크 표시가 갱신된다.
    menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_RIGHTBUTTON, point.x, point.y, this);
}

void CMainFrame::OnLogOnlyOver()
{
    m_filter.onlyOver = !m_filter.onlyOver;
    RefreshLog(true, !m_followLog);
}

void CMainFrame::OnLogShowPost()
{
    m_showPost = !m_showPost;
    RefreshLog(true, !m_followLog);
}

void CMainFrame::OnLogShowProbe()
{
    m_showProbe = !m_showProbe;
    RefreshLog(true, !m_followLog);
}

void CMainFrame::SetMessageFilter(uint32_t message)
{
    m_filter.byMessage = true;
    m_filter.message = message;
    m_tab.SetCurSel(TAB_LOG);
    ShowTab(TAB_LOG);
    RefreshLog(true, !m_followLog);
}

void CMainFrame::SelectTab(int tab)
{
    m_tab.SetCurSel(tab);
    ShowTab(tab);
    RefreshCurrentTab(true);
}

void CMainFrame::OnLogFilterMsg()
{
    int sel = m_listStats.GetNextItem(-1, LVNI_SELECTED);
    if (sel < 0 || (size_t)sel >= m_stats.size()) return;
    if (m_stats[sel].st.type == MQM_REC_GAP) return;
    SetMessageFilter(m_stats[sel].st.message);
}

void CMainFrame::OnLogFilterClear()
{
    m_filter.byMessage = false;
    m_filter.onlyOver = false;
    RefreshLog(true, !m_followLog);
}

void CMainFrame::OnOptSent()
{
    m_cfg.opt.sent = !m_cfg.opt.sent;
    ApplyConfig();
}

void CMainFrame::OnOptPostTrace()
{
    m_cfg.opt.postTrace = !m_cfg.opt.postTrace;
    ApplyConfig();
}

void CMainFrame::OnOptSysLoops()
{
    m_cfg.opt.sysLoops = !m_cfg.opt.sysLoops;
    ApplyConfig();
}

void CMainFrame::OnOptSample()
{
    m_cfg.sampleStacks = !m_cfg.sampleStacks;
    ApplyConfig();
}

void CMainFrame::OnOptAutoCapture()
{
    m_cfg.autoCapture = !m_cfg.autoCapture;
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
void CMainFrame::OnUpdateFollow(CCmdUI* pCmdUI) { pCmdUI->SetCheck(m_followLog); }
void CMainFrame::OnUpdateRange(CCmdUI* pCmdUI)
{
    pCmdUI->SetRadio(RangeSecOf(pCmdUI->m_nID) == m_graph.RangeSec());
}
void CMainFrame::OnUpdateViewGraph(CCmdUI* pCmdUI)
{
    pCmdUI->SetRadio((int)(pCmdUI->m_nID - ID_VIEW_GRAPH_CAUSE) == m_graph.Mode());
}
void CMainFrame::OnUpdateViewRow(CCmdUI* pCmdUI)
{
    int mode = m_graph.Mode();
    bool rows = mode == GV_CAUSE || mode == GV_FLOW;
    pCmdUI->Enable(rows);
    pCmdUI->SetCheck(rows && (m_graph.Rows(mode) & (1 << (pCmdUI->m_nID - ID_VIEW_ROW_QUEUE))) ? 1 : 0);
}
void CMainFrame::OnUpdateOnlyOver(CCmdUI* pCmdUI) { pCmdUI->SetCheck(m_filter.onlyOver); }
void CMainFrame::OnUpdateShowPost(CCmdUI* pCmdUI) { pCmdUI->SetCheck(m_showPost); }
void CMainFrame::OnUpdateShowProbe(CCmdUI* pCmdUI) { pCmdUI->SetCheck(m_showProbe); }
void CMainFrame::OnUpdateFilterMsg(CCmdUI* pCmdUI)
{
    pCmdUI->Enable(m_listStats.GetSafeHwnd() && m_listStats.GetNextItem(-1, LVNI_SELECTED) >= 0);
}
void CMainFrame::OnUpdateFilterClear(CCmdUI* pCmdUI) { pCmdUI->Enable(m_filter.byMessage || m_filter.onlyOver); }
void CMainFrame::OnUpdateOptSent(CCmdUI* pCmdUI) { pCmdUI->SetCheck(m_cfg.opt.sent); }
void CMainFrame::OnUpdateOptPostTrace(CCmdUI* pCmdUI) { pCmdUI->SetCheck(m_cfg.opt.postTrace); }
void CMainFrame::OnUpdateOptAutoCapture(CCmdUI* pCmdUI) { pCmdUI->SetCheck(m_cfg.autoCapture); }
void CMainFrame::OnUpdateOptSysLoops(CCmdUI* pCmdUI) { pCmdUI->SetCheck(m_cfg.opt.sysLoops); }
void CMainFrame::OnUpdateOptSample(CCmdUI* pCmdUI) { pCmdUI->SetCheck(m_cfg.sampleStacks); }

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
    uint64_t samples = an.SampleSeq();
    if (samples) line1 += Fmt(L"   스택 표본 %ls개", FmtCount(samples).c_str());
    if (t.lost) line1 += Fmt(L"   유실 %ls건", FmtCount(t.lost).c_str());
    if (t.postFail)
        line1 += Fmt(L"   post 실패 %ls건 (한도 초과 %ls건)", FmtCount(t.postFail).c_str(), FmtCount(t.postQuota).c_str());

    std::wstring line2;
    if (st.running && !st.targetExited) {
        if (st.queueFull) {
            line2 = Fmt(L"큐가 가득 참 (한도 %ls건) - 지금 보내는 PostMessage는 실패합니다",
                        FmtCount((uint64_t)kQueueLimit).c_str());
        } else {
            // 지금 값: 대상 안에서 성공한 post 수로 추정한다 (다른 프로세스가 보낸 것은 못 센다).
            int64_t liveTotal = 0;
            bool liveExact = false;
            if (an.GetLiveQueue(liveTotal, liveExact))
                line2 = Fmt(L"지금 큐에 %ls건%ls (추정)", FmtCount((uint64_t)liveTotal).c_str(), liveExact ? L"" : L" 이상");
            if (t.lastDepth >= 0) {
                // 깊이는 "그 메시지를 보낸 시점" 기준이라 큐가 밀릴수록 늦게 알게 된다.
                uint64_t now = QpcNow();
                double ageMs = now > t.lastDepthQpc ? an.TicksToMs(now - t.lastDepthQpc) : 0.0;
                if (!line2.empty()) line2 += L"   |   ";
                if (line2.empty() || ageMs >= 500.0) {
                    line2 += Fmt(L"큐 깊이 %ls건", FmtCount((uint64_t)t.lastDepth).c_str());
                    if (ageMs >= 500.0) line2 += Fmt(L" (%.1f초 전 기준)", ageMs / 1000.0);
                    line2 += L", ";
                }
                line2 += Fmt(L"최대 %ls건", FmtCount((uint64_t)(t.maxDepth > 0 ? t.maxDepth : 0)).c_str());
                if (st.probePending && st.probePendingMs > 500.0)
                    line2 += Fmt(L"   |   큐 지연 %.1f초 이상", st.probePendingMs / 1000.0);
            } else if (line2.empty()) {
                line2 = m_cfg.probeIntervalMs > 0 ? L"큐 깊이 측정 중" : L"큐 깊이 프로브 꺼짐";
            }
        }
        if (st.curActive && st.curElapsedMs >= 100.0) {
            line2 += Fmt(L"   |   처리 중: %ls %.0f ms째", MsgName(st.curMessage).c_str(), st.curElapsedMs);
            // 방금 채집한 표본이 있으면 지금 CPU를 쓰는 중인지, 무엇을 기다리는 중인지도 알려 준다.
            StackSample last;
            if (an.GetLastSample(last)) {
                const uint64_t now = QpcNow();
                if (now >= last.qpc && an.TicksToMs(now - last.qpc) < 1000.0) {
                    std::wstring how = StallText(m_mon.Symbols(), last);
                    if (!how.empty()) line2 += L" - " + how;
                }
            }
        }
        if (st.getMsgHook || m_cfg.opt.sent) line2 += L"   |   부담 큰 훅 사용 중";
    } else if (t.maxDepth >= 0) {
        line2 = Fmt(L"최대 큐 깊이 %ls건", FmtCount((uint64_t)t.maxDepth).c_str());
    }
    if (m_filter.byMessage) line2 += L"   |   로그 필터: " + MsgName(m_filter.message);
    if (m_filter.onlyOver) line2 += L"   |   로그: 임계 초과만";
    if (!m_followLog && st.running) line2 += L"   |   로그 고정됨 (로그 > 실시간 갱신으로 해제)";
    if (st.captureCount > 0)
        line2 += Fmt(L"   |   자동 기록 %d개 (최근: %ls)", st.captureCount, BaseName(m_lastCapture).c_str());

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
        case 0: ka = a.st.type; kb = b.st.type; break;
        case 1: ka = a.st.message; kb = b.st.message; break;
        case 2: ka = (double)a.st.count; kb = (double)b.st.count; break;
        case 3: ka = a.rate; kb = b.rate; break;
        case 4: ka = (double)a.st.sumDur / (double)a.st.count; kb = (double)b.st.sumDur / (double)b.st.count; break;
        case 5: ka = (double)a.st.maxDur; kb = (double)b.st.maxDur; break;
        case 6:
        case 7: ka = (double)a.st.sumDur; kb = (double)b.st.sumDur; break;
        case 8: ka = (double)a.st.sumWait / (double)a.st.count; kb = (double)b.st.sumWait / (double)b.st.count; break;
        case 9: ka = a.st.maxWait; kb = b.st.maxWait; break;
        case 10: ka = (double)a.st.over; kb = (double)b.st.over; break;
        }
        if (ka != kb) return desc ? ka > kb : ka < kb;
        if (a.st.message != b.st.message) return a.st.message < b.st.message;
        return a.st.type < b.st.type;
    });
}

void CMainFrame::RefreshStats(bool force)
{
    if (!m_listStats.GetSafeHwnd()) return;
    bool live = IsLive();
    if (!force && !live && !m_statsDirty) return;
    m_statsDirty = false;

    // 선택한 행을 기억해 두었다가 정렬 뒤에 다시 선택한다.
    uint64_t selKey = 0;
    bool hadSel = false;
    int sel = m_listStats.GetNextItem(-1, LVNI_SELECTED);
    if (sel >= 0 && (size_t)sel < m_stats.size()) {
        selKey = StatKey(m_stats[sel].st);
        hadSel = true;
    }

    std::vector<MsgStat> v;
    Analyzer& an = m_mon.Data();
    an.GetStats(v);
    Totals t = an.GetTotals();
    m_statSpanMs = t.lastQpc > t.firstQpc ? an.TicksToMs(t.lastQpc - t.firstQpc) : 0.0;

    DWORD now = GetTickCount();
    double dt = m_rateTick ? (double)(now - m_rateTick) / 1000.0 : 0.0;
    bool updateRate = live && (m_rateTick == 0 || dt >= 0.9);
    m_stats.resize(v.size());
    for (size_t i = 0; i < v.size(); i++) {
        m_stats[i].st = v[i];
        uint64_t key = StatKey(v[i]);
        if (live) {
            RateState& rs = m_rates[key];
            if (updateRate) {
                rs.rate = (dt > 0 && v[i].count >= rs.prevCount) ? (double)(v[i].count - rs.prevCount) / dt : 0.0;
                rs.prevCount = v[i].count;
            }
            m_stats[i].rate = rs.rate;
        } else {
            m_stats[i].rate = m_statSpanMs > 0 ? (double)v[i].count * 1000.0 / m_statSpanMs : 0.0;
        }
    }
    if (updateRate) m_rateTick = now ? now : 1;
    SortStats();

    m_listStats.SetItemCountEx((int)m_stats.size(), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    if (hadSel) {
        for (size_t i = 0; i < m_stats.size(); i++) {
            if (StatKey(m_stats[i].st) == selKey) {
                if ((int)i != sel) {
                    m_listStats.SetItemState(sel, 0, LVIS_SELECTED | LVIS_FOCUSED);
                    m_listStats.SetItemState((int)i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                }
                break;
            }
        }
    }
    m_listStats.Invalidate(FALSE);
}

void CMainFrame::RefreshLog(bool force, bool full)
{
    if (!m_listLog.GetSafeHwnd()) return;
    bool follow = m_followLog && IsLive();
    if (!force && !follow && !m_logDirty) return;
    m_logDirty = false;

    LogFilter f = m_filter;
    f.typeMask = (1u << MQM_REC_MSG) | (1u << MQM_REC_SENT) | (1u << MQM_REC_GAP);
    if (m_showPost) f.typeMask |= (1u << MQM_REC_POST);
    if (m_showProbe) f.typeMask |= (1u << MQM_REC_PROBE);
    m_mon.Data().CopyHistory(m_log, f, (full || !follow) ? kFullLogRows : kLiveLogRows);

    m_listLog.SetItemCountEx((int)m_log.size(), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    if (follow && !m_log.empty()) m_listLog.EnsureVisible((int)m_log.size() - 1, FALSE);
    m_listLog.Invalidate(FALSE);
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

void CMainFrame::RefreshPosts(bool force)
{
    if (!m_listPost.GetSafeHwnd()) return;
    bool live = IsLive();
    if (!force && !live && !m_postsDirty) return;
    m_postsDirty = false;
    m_mon.Data().GetPostStats(m_posts);
    SortPosts();
    m_listPost.SetItemCountEx((int)m_posts.size(), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    m_listPost.Invalidate(FALSE);
}

void CMainFrame::RefreshAll(bool force)
{
    if (force) {
        m_statsDirty = true;
        m_logDirty = true;
        m_postsDirty = true;
        m_queueDirty = true;
        m_hotDirty = true;
        m_incDirty = true;
    }
    UpdateInfo();
    m_graph.Refresh();
    RefreshIncidents(force);
    RefreshStats(force);
    RefreshLog(force, !m_followLog);
    RefreshPosts(force);
    RefreshQueue(force);
    RefreshHot(force);
}

void CMainFrame::ShowTab(int tab)
{
    m_curTab = tab;
    if (!m_listStats.GetSafeHwnd()) return;
    m_listInc.ShowWindow(tab == TAB_INC ? SW_SHOW : SW_HIDE);
    m_listStats.ShowWindow(tab == TAB_STATS ? SW_SHOW : SW_HIDE);
    m_listLog.ShowWindow(tab == TAB_LOG ? SW_SHOW : SW_HIDE);
    m_listPost.ShowWindow(tab == TAB_POST ? SW_SHOW : SW_HIDE);
    m_listQueue.ShowWindow(tab == TAB_QUEUE ? SW_SHOW : SW_HIDE);
    m_listHot.ShowWindow(tab == TAB_HOT ? SW_SHOW : SW_HIDE);
}

void CMainFrame::OnTabChange(NMHDR*, LRESULT* pResult)
{
    *pResult = 0;
    ShowTab(m_tab.GetCurSel());
    RefreshCurrentTab(true);
}

void CMainFrame::RefreshCurrentTab(bool force)
{
    if (m_curTab == TAB_INC) RefreshIncidents(force);
    else if (m_curTab == TAB_STATS) RefreshStats(force);
    else if (m_curTab == TAB_QUEUE) RefreshQueue(force);
    else if (m_curTab == TAB_LOG) RefreshLog(force, force && !m_followLog);
    else if (m_curTab == TAB_HOT) RefreshHot(force);
    else RefreshPosts(force);
}

// 지연 지점: 오래 걸린 처리 도중에 채집한 호출 스택을 "어느 줄에서 붙잡혀 있었나"로 모아 보여 준다.
void CMainFrame::RefreshHot(bool force)
{
    if (!m_listHot.GetSafeHwnd()) return;
    bool live = IsLive();
    if (!force && !live && !m_hotDirty) return;
    m_hotDirty = false;
    if (!m_hot.Update(m_mon.Data(), m_mon.Symbols()) && !force) return;
    m_hotRows = m_hot.Items();
    std::sort(m_hotRows.begin(), m_hotRows.end(), [](const HotSpot& a, const HotSpot& b) {
        if (a.count != b.count) return a.count > b.count;
        return a.lastQpc > b.lastQpc;
    });
    m_listHot.SetItemCountEx((int)m_hotRows.size(), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    m_listHot.Invalidate(FALSE);
}

// 큐 내용: 기준 시각에 큐에 쌓여 있던 메시지를 종류별로 보여 준다.
void CMainFrame::RefreshQueue(bool force)
{
    if (!m_listQueue.GetSafeHwnd()) return;
    bool live = IsLive();
    if (!force && !live && !m_queueDirty) return;
    m_queueDirty = false;
    m_mon.Data().GetQueueSnapshot(m_queueAtQpc, m_queue);
    m_listQueue.SetItemCountEx((int)m_queue.items.size() + 1, LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    m_listQueue.Invalidate(FALSE);
}

void CMainFrame::OnTimer(UINT_PTR nIDEvent)
{
    if (nIDEvent != kTimerId) {
        CFrameWnd::OnTimer(nIDEvent);
        return;
    }
    m_tick++;
    LiveStatus st = m_mon.GetStatus();

    std::vector<std::wstring> caps;
    m_mon.TakeCaptures(caps);
    if (!caps.empty()) m_lastCapture = caps.back();

    if (st.running && st.targetExited && !m_exitHandled) {
        // 대상이 끝났다. 마지막 내용을 한 번 더 그리고 로그를 고정한다.
        m_exitHandled = true;
        m_followLog = false;
        RefreshAll(true);
        return;
    }

    UpdateInfo();
    bool live = st.running && !st.paused && !st.targetExited;
    if (live) m_graph.Refresh();
    if (m_tick % 2 == 0) RefreshCurrentTab(false);
}

// 그 시각의 로그 행으로 간다. 실시간 갱신 중이면 목록이 움직이므로 고정한다.
void CMainFrame::JumpToLog(uint64_t q)
{
    m_followLog = false;
    m_tab.SetCurSel(TAB_LOG);
    ShowTab(TAB_LOG);
    RefreshLog(true, true);
    if (m_log.empty()) return;
    size_t idx = m_log.size() - 1;
    for (size_t i = 0; i < m_log.size(); i++) {
        if (m_log[i].qpc + (m_log[i].type == MQM_REC_POST ? 0 : m_log[i].dur) >= q) {
            idx = i;
            break;
        }
    }
    int old = m_listLog.GetNextItem(-1, LVNI_SELECTED);
    if (old >= 0) m_listLog.SetItemState(old, 0, LVIS_SELECTED | LVIS_FOCUSED);
    m_listLog.SetItemState((int)idx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    m_listLog.EnsureVisible((int)idx, FALSE);
    m_listLog.SetFocus();
}

LRESULT CMainFrame::OnGraphClick(WPARAM, LPARAM)
{
    const GraphHit hit = m_graph.LastHit();
    Analyzer& an = m_mon.Data();

    if (hit.kind == GraphHit::INCIDENT) {
        // 원인 띠를 눌렀다: 문제 구간 탭에서 그 구간을 고른다.
        const std::vector<Incident>& shown = m_graph.View().Incidents();
        if (hit.incident < 0 || (size_t)hit.incident >= shown.size()) return 0;
        const Incident in = shown[(size_t)hit.incident];
        SelectTab(TAB_INC);
        for (size_t i = 0; i < m_incs.size(); i++) {
            // 그래프는 보이는 범위만 계산하므로 구간의 앞이 잘려 있을 수 있다. 겹치는 것을 찾는다.
            const Incident& r = m_incs[i].in;
            if (r.cause != in.cause || r.b0 >= in.b1 || r.b1 <= in.b0) continue;
            int old = m_listInc.GetNextItem(-1, LVNI_SELECTED);
            if (old >= 0) m_listInc.SetItemState(old, 0, LVIS_SELECTED | LVIS_FOCUSED);
            m_listInc.SetItemState((int)i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            m_listInc.EnsureVisible((int)i, FALSE);
            m_listInc.SetFocus();
            break;
        }
        return 0;
    }

    if (hit.kind == GraphHit::SPAN) {
        // 스레드 시간표의 블록을 눌렀다: 그 처리 도중에 채집한 호출 스택, 없으면 로그의 그 행.
        std::vector<StackSample> samples;
        an.GetSamplesIn(hit.qpc, hit.qpcTo, samples);
        if (samples.empty()) {
            JumpToLog(hit.qpcTo);
            return 0;
        }
        CWaitCursor wait;
        HotPick pick = m_hot.Pick(m_mon.Symbols(), samples.back().frames);
        ShowSamples(samples,
                    Fmt(L"처리 중 호출 스택 - %ls부터 %ls ms 걸림 (표본 %u개)", an.WallTime(hit.qpc).c_str(),
                        FmtMs(an.TicksToMs(hit.qpcTo - hit.qpc)).c_str(), (unsigned)samples.size()),
                    pick.file, pick.line);
        return 0;
    }

    // 누른 시각의 로그로 간다. 큐 내용 탭을 보고 있었다면 그 시각의 큐 내용을 보여 준다.
    m_followLog = false;
    m_queueAtQpc = hit.qpc;
    m_queueDirty = true;
    if (m_curTab == TAB_QUEUE) {
        RefreshQueue(true);
        return 0;
    }
    JumpToLog(hit.qpc);
    return 0;
}

// ---------------------------------------------------------------------------------------------
// 문제 구간 탭
// ---------------------------------------------------------------------------------------------
namespace {

// 표본들이 가장 많이 가리킨 지점. hits = 그 지점을 가리킨 표본 수
bool DominantPick(HotSpotTable& hot, SymbolResolver& sym, const std::vector<StackSample>& samples, HotPick& best,
                  size_t& hits)
{
    std::map<std::wstring, std::pair<size_t, HotPick> > tally;
    hits = 0;
    for (size_t i = 0; i < samples.size(); i++) {
        HotPick p = hot.Pick(sym, samples[i].frames);
        if (p.frame < 0) continue;
        std::pair<size_t, HotPick>& t = tally[p.func + L"|" + p.file + Fmt(L"|%u", (unsigned)p.line)];
        if (t.first == 0) t.second = p;
        t.first++;
        if (t.first > hits) {
            hits = t.first;
            best = t.second;
        }
    }
    return hits > 0;
}

void LastSamples(Analyzer& an, uint64_t q0, uint64_t q1, std::vector<StackSample>& out)
{
    an.GetSamplesIn(q0, q1, out);
    if (out.size() > kIncSamples) out.erase(out.begin(), out.end() - (ptrdiff_t)kIncSamples);
}

}  // namespace

// 큐가 밀린 구간을 찾아 원인별로 나눈다. 그래프와 달리 기록 전체(최대 1시간)를 본다.
void CMainFrame::RefreshIncidents(bool force)
{
    if (!m_listInc.GetSafeHwnd()) return;
    LiveStatus st = m_mon.GetStatus();
    bool live = st.running && !st.paused && !st.targetExited;
    if (!force && !live && !m_incDirty) return;
    m_incDirty = false;

    Analyzer& an = m_mon.Data();
    std::vector<Bucket> series;
    uint64_t first = 0;
    an.GetSeries(kSeriesAll, series, first);
    uint32_t thrWait = m_cfg.thrWaitMs;
    double thrDur = m_cfg.thrDurMs;
    an.GetThresholds(thrWait, thrDur);
    LiveHint hint;
    if (live) {
        hint.pendingMs = st.probePending ? st.probePendingMs : 0.0;
        hint.curActive = st.curActive;
        hint.curElapsedMs = st.curElapsedMs;
        hint.curMessage = st.curMessage;
    }
    std::vector<Incident> found;
    FindIncidents(series, first, thrWait, thrDur, live ? &hint : NULL, found);

    // 고른 구간을 기억해 두었다가 다시 고른다 (새 구간이 맨 위에 끼어들면 행 번호가 밀린다).
    uint64_t selB0 = 0;
    bool hadSel = false;
    int sel = m_listInc.GetNextItem(-1, LVNI_SELECTED);
    if (sel >= 0 && (size_t)sel < m_incs.size()) {
        selB0 = m_incs[(size_t)sel].in.b0;
        hadSel = true;
    }

    std::vector<IncRow> rows(found.size());
    for (size_t i = 0; i < found.size(); i++) {
        IncRow& r = rows[found.size() - 1 - i];  // 최근 것부터
        r.in = found[i];
        r.whereDone = false;
        if (!r.in.ongoing) {
            // 끝난 구간은 다시 계산하지 않는다.
            for (size_t k = 0; k < m_incs.size(); k++) {
                const IncRow& o = m_incs[k];
                if (o.in.ongoing || o.in.b0 != r.in.b0 || o.in.b1 != r.in.b1 || o.in.cause != r.in.cause) continue;
                r.text = o.text;
                r.where = o.where;
                r.how = o.how;
                r.whereDone = o.whereDone;
                break;
            }
        }
        if (r.text.empty()) r.text = DescribeIncident(an, r.in);
    }
    m_incs.swap(rows);

    // 밀린 구간이 없으면 그렇다는 것을 한 줄로 알린다.
    int count = (int)m_incs.size();
    if (count == 0 && an.GetTotals().records > 0) count = 1;
    m_listInc.SetItemCountEx(count, LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    if (hadSel) {
        for (size_t i = 0; i < m_incs.size(); i++) {
            if (m_incs[i].in.b0 != selB0) continue;
            if ((int)i != sel) {
                m_listInc.SetItemState(sel, 0, LVIS_SELECTED | LVIS_FOCUSED);
                m_listInc.SetItemState((int)i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            }
            break;
        }
    }
    m_listInc.Invalidate(FALSE);
}

std::wstring CMainFrame::IncText(size_t row, int col)
{
    Analyzer& an = m_mon.Data();
    if (m_incs.empty()) {
        if (row != 0 || col != 6) return std::wstring();
        uint32_t thrWait = m_cfg.thrWaitMs;
        double thrDur = m_cfg.thrDurMs;
        an.GetThresholds(thrWait, thrDur);
        return Fmt(L"밀린 구간 없음 - 큐 대기 시간이 %u ms를 넘은 적이 없습니다", thrWait);
    }
    if (row >= m_incs.size()) return std::wstring();
    IncRow& r = m_incs[row];
    const Incident& in = r.in;
    switch (col) {
    case 0: return an.WallTime(an.BucketQpc(in.b0));
    case 1: return Fmt(L"%.1f", (double)(in.b1 - in.b0) * kBucketMs / 1000.0) + (in.ongoing ? L" (진행 중)" : L"");
    case 2: return std::wstring(L"\u2003\u2003") + CauseName(in.cause);  // 앞의 빈칸에 색 표시를 그린다
    case 4: return FmtCount(in.maxWaitMs);
    case 5: return in.maxDepth >= 0 ? FmtCount((uint64_t)in.maxDepth) : std::wstring();
    case 6: return r.text;
    case 3:
    case 7:
        if (!r.whereDone) {
            // 보이는 행만, 처음 그릴 때 구한다. 폭주는 처리가 짧아 표본이 뜻이 없다.
            r.whereDone = true;
            r.where.clear();
            StallSummary sum;
            if (in.cause != CAUSE_FLOOD) {
                std::vector<StackSample> samples;
                LastSamples(an, an.BucketQpc(in.b0), an.BucketQpc(in.b1), samples);
                SummarizeStall(m_mon.Symbols(), samples, sum);
                HotPick pick;
                size_t hits = 0;
                if (DominantPick(m_hot, m_mon.Symbols(), samples, pick, hits)) {
                    r.where = pick.func;
                    if (!pick.file.empty()) r.where += Fmt(L" (%ls:%u)", BaseName(pick.file).c_str(), (unsigned)pick.line);
                    r.where += Fmt(L"  - 표본 %u개 중 %u개", (unsigned)samples.size(), (unsigned)hits);
                }
            }
            r.how = StallText(in.cpuOfBusyPct, sum);
        }
        return col == 3 ? r.how : r.where;
    }
    return std::wstring();
}

void CMainFrame::OnGetDispInfoInc(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVDISPINFO* di = reinterpret_cast<NMLVDISPINFO*>(pNMHDR);
    *pResult = 0;
    if (!(di->item.mask & LVIF_TEXT) || di->item.cchTextMax <= 0) return;
    std::wstring s = IncText((size_t)di->item.iItem, di->item.iSubItem);
    lstrcpynW(di->item.pszText, s.c_str(), di->item.cchTextMax);
}

// 원인에 따라 답이 있는 곳으로 간다.
//   폭주: 누가 보냈나 - 송신자 탭 (송신자 추적을 켰을 때), 아니면 큐가 가장 깊었던 시각의 큐 내용
//   그 밖: 그동안 채집한 호출 스택, 없으면 로그의 그 시각
void CMainFrame::OpenIncident(const IncRow& row)
{
    Analyzer& an = m_mon.Data();
    const Incident in = row.in;
    const uint64_t q0 = an.BucketQpc(in.b0), q1 = an.BucketQpc(in.b1), peak = an.BucketQpc(in.peakBucket);
    if (in.cause == CAUSE_FLOOD) {
        std::vector<PostStat> posts;
        an.GetPostStats(posts);
        if (!posts.empty()) {
            SelectTab(TAB_POST);
            return;
        }
        m_followLog = false;
        m_queueAtQpc = peak;
        m_queueDirty = true;
        SelectTab(TAB_QUEUE);
        return;
    }
    std::vector<StackSample> samples;
    LastSamples(an, q0, q1, samples);
    if (samples.empty()) {
        JumpToLog(peak);
        return;
    }
    CWaitCursor wait;
    HotPick pick;
    size_t hits = 0;
    DominantPick(m_hot, m_mon.Symbols(), samples, pick, hits);
    ShowSamples(samples,
                Fmt(L"문제 구간 - %ls  %ls부터 %.1f초 (표본 %u개)", CauseName(in.cause), an.WallTime(q0).c_str(),
                    (double)(in.b1 - in.b0) * kBucketMs / 1000.0, (unsigned)samples.size()),
                pick.file, pick.line);
}

void CMainFrame::OnDblClkInc(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMITEMACTIVATE* ia = reinterpret_cast<NMITEMACTIVATE*>(pNMHDR);
    *pResult = 0;
    if (ia->iItem < 0 || (size_t)ia->iItem >= m_incs.size()) return;
    const IncRow row = m_incs[(size_t)ia->iItem];  // 창을 여는 동안 목록이 갱신될 수 있다
    OpenIncident(row);
}

// 원인 칸 앞에 그래프의 원인 띠와 같은 색 표시를 그린다.
void CMainFrame::OnCustomDrawInc(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVCUSTOMDRAW* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(pNMHDR);
    *pResult = CDRF_DODEFAULT;
    switch (cd->nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        *pResult = CDRF_NOTIFYITEMDRAW;
        break;
    case CDDS_ITEMPREPAINT:
        *pResult = CDRF_NOTIFYSUBITEMDRAW;
        break;
    case CDDS_ITEMPREPAINT | CDDS_SUBITEM:
        if (cd->iSubItem == 2) *pResult = CDRF_NOTIFYPOSTPAINT;
        break;
    case CDDS_ITEMPOSTPAINT | CDDS_SUBITEM: {
        size_t row = (size_t)cd->nmcd.dwItemSpec;
        if (cd->iSubItem != 2 || row >= m_incs.size()) break;
        CRect rc;
        if (!m_listInc.GetSubItemRect((int)row, 2, LVIR_BOUNDS, rc)) break;
        const int sz = Dpi(10);
        RECT box = {rc.left + Dpi(7), rc.top + (rc.Height() - sz) / 2, rc.left + Dpi(7) + sz,
                    rc.top + (rc.Height() - sz) / 2 + sz};
        COLORREF old = ::SetBkColor(cd->nmcd.hdc, CauseColor(m_incs[row].in.cause));
        ::ExtTextOutW(cd->nmcd.hdc, 0, 0, ETO_OPAQUE, &box, NULL, 0, NULL);
        ::SetBkColor(cd->nmcd.hdc, old);
        break;
    }
    }
}

// ---------------------------------------------------------------------------------------------
// 목록 내용
// ---------------------------------------------------------------------------------------------
std::wstring CMainFrame::StatText(const StatRow& row, int col)
{
    const MsgStat& s = row.st;
    Analyzer& an = m_mon.Data();
    double sumMs = an.TicksToMs(s.sumDur);
    switch (col) {
    case 0: return TypeName(s.type);
    case 1: return s.type == MQM_REC_GAP ? GapName(s.message) : MsgName(s.message);
    case 2: return FmtCount(s.count);
    case 3: return Fmt(L"%.1f", row.rate);
    case 4: return s.count ? FmtMs(sumMs / (double)s.count) : std::wstring();
    case 5: return FmtMs(an.TicksToMs(s.maxDur));
    case 6: return Fmt(L"%.1f", sumMs);
    case 7: return m_statSpanMs > 0 ? Fmt(L"%.1f", sumMs * 100.0 / m_statSpanMs) : std::wstring();
    case 8: return (s.type == MQM_REC_MSG && s.count) ? Fmt(L"%.1f", (double)s.sumWait / (double)s.count) : std::wstring();
    case 9: return s.type == MQM_REC_MSG ? Fmt(L"%u", s.maxWait) : std::wstring();
    case 10: return s.over ? FmtCount(s.over) : std::wstring();
    }
    return std::wstring();
}

std::wstring CMainFrame::LogText(const MqmRecord& r, int col)
{
    Analyzer& an = m_mon.Data();
    switch (col) {
    case 0: return an.WallTime(r.qpc);
    case 1: return TypeName(r.type, r.message);
    case 2:
        if (r.type == MQM_REC_PROBE) return L"(큐 깊이 프로브)";
        if (r.type == MQM_REC_GAP) return GapName(r.message);
        return MsgName(r.message);
    case 3: return (r.type == MQM_REC_PROBE || r.type == MQM_REC_GAP) ? std::wstring() : HwndText(r.hwnd);
    case 4:
        if (r.type == MQM_REC_PROBE || r.type == MQM_REC_GAP) return std::wstring();
        return Fmt(L"%llX", (unsigned long long)r.wParam);
    case 5:
        if (r.type == MQM_REC_PROBE || r.type == MQM_REC_GAP) return std::wstring();
        return Fmt(L"%llX", (unsigned long long)r.lParam);
    case 6:
        if (r.type == MQM_REC_MSG) return Fmt(L"%u", r.waitMs);
        if (r.type == MQM_REC_PROBE) return FmtMs(an.TicksToMs(r.dur));
        return std::wstring();
    case 7:
        if (r.type == MQM_REC_MSG || r.type == MQM_REC_SENT || r.type == MQM_REC_GAP) return FmtMs(an.TicksToMs(r.dur));
        return std::wstring();
    case 8: {
        std::wstring note = RecNote(r);
        // 오래 걸린 처리에는 그 도중에 채집한 호출 스택이 있다 (행을 두 번 누르면 보여 준다).
        if ((r.type == MQM_REC_MSG || r.type == MQM_REC_SENT || r.type == MQM_REC_GAP) &&
            an.TicksToMs(r.dur) >= 20.0) {
            size_t n = an.CountSamplesIn(r.qpc, r.qpc + r.dur);
            if (n) note = Fmt(L"[스택 %u개] ", (unsigned)n) + note;
        }
        if (r.type == MQM_REC_POST) {
            std::wstring where = Fmt(L"스레드 %u  %ls", r.tid, m_mon.Symbols().Resolve(r.dur).c_str());
            note = note.empty() ? where : where + L"  " + note;
        }
        return note;
    }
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

void CMainFrame::OnGetDispInfoLog(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVDISPINFO* di = reinterpret_cast<NMLVDISPINFO*>(pNMHDR);
    *pResult = 0;
    if (!(di->item.mask & LVIF_TEXT) || di->item.cchTextMax <= 0) return;
    std::wstring s;
    size_t row = (size_t)di->item.iItem;
    if (row < m_log.size()) s = LogText(m_log[row], di->item.iSubItem);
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

// 큐 내용 탭. 값이 두 가지다.
//   지금 (추정): 대상이 센 "성공한 post 수"로 계산한 지금 큐의 모습. 대상 프로세스 안에서 보낸 것만 센다.
//   과거 시점:   꺼낸 기록으로 되짚은 그 시각의 큐. 정확하지만 큐 대기 시간만큼 과거다.
std::wstring CMainFrame::QueueText(size_t row, int col)
{
    Analyzer& an = m_mon.Data();
    const QueueSnapshot& q = m_queue;
    bool liveShown = q.liveKnown;

    if (row == 0) {  // 합계
        switch (col) {
        case 0: {
            std::wstring s = L"(전체)";
            if (liveShown && !q.liveExact)
                s += m_mon.IsOffline() ? L"  기록을 시작하기 전에 쌓인 메시지는 세지 못함"
                                       : L"  연결하기 전에 쌓인 메시지는 다 빠질 때까지 세지 못함";
            return s;
        }
        case 1:
            if (!liveShown) return L"";
            return FmtCount((uint64_t)q.liveTotal) + (q.liveExact ? L"" : L" 이상");
        case 2: return (liveShown && q.liveTotal) ? L"100.0" : L"";
        case 3: return q.atQpc ? FmtCount(q.total) : L"";
        case 5: {
            if (q.atQpc == 0) return L"아직 큐에서 꺼낸 메시지가 없음";
            std::wstring s = an.WallTime(q.atQpc);
            if (m_queueAtQpc != 0) {
                s += L"  [그래프에서 고른 시각]";
            } else if (IsLive()) {
                // 큐에서 꺼내져야 알 수 있으므로 큐 대기 시간만큼 과거의 모습이다.
                uint64_t now = QpcNow();
                double age = now > q.atQpc ? an.TicksToMs(now - q.atQpc) : 0.0;
                if (age >= 100.0) s += Fmt(L"  (%.1f초 전)", age / 1000.0);
            }
            return s;
        }
        default: return L"";
        }
    }
    if (row - 1 >= q.items.size()) return L"";
    const QueueItem& it = q.items[row - 1];
    switch (col) {
    case 0: return it.message == MQM_POSTCNT_OTHER ? std::wstring(L"(그 밖의 메시지)") : MsgName(it.message);
    case 1: return liveShown ? FmtCount((uint64_t)it.liveCount) : L"";
    case 2: return (liveShown && q.liveTotal) ? Fmt(L"%.1f", it.liveCount * 100.0 / (double)q.liveTotal) : L"";
    case 3: return q.atQpc ? FmtCount(it.count) : L"";
    case 4:
        if (it.count == 0 || q.atQpc < it.oldestPostQpc) return L"";
        return Fmt(L"%.0f", an.TicksToMs(q.atQpc - it.oldestPostQpc));
    default: return L"";
    }
}

void CMainFrame::OnGetDispInfoQueue(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVDISPINFO* di = reinterpret_cast<NMLVDISPINFO*>(pNMHDR);
    *pResult = 0;
    if (!(di->item.mask & LVIF_TEXT) || di->item.cchTextMax <= 0) return;
    std::wstring s = QueueText((size_t)di->item.iItem, di->item.iSubItem);
    lstrcpynW(di->item.pszText, s.c_str(), di->item.cchTextMax);
}

// 더블클릭: 로그를 그 메시지로 거른다.
void CMainFrame::OnDblClkQueue(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMITEMACTIVATE* ia = reinterpret_cast<NMITEMACTIVATE*>(pNMHDR);
    *pResult = 0;
    if (ia->iItem < 1 || (size_t)(ia->iItem - 1) >= m_queue.items.size()) return;
    if (m_queue.items[ia->iItem - 1].message == MQM_POSTCNT_OTHER) return;
    SetMessageFilter(m_queue.items[ia->iItem - 1].message);
}

void CMainFrame::OnColumnClickStats(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLISTVIEW* lv = reinterpret_cast<NMLISTVIEW*>(pNMHDR);
    *pResult = 0;
    if (lv->iSubItem == m_statSortCol) {
        m_statSortDesc = !m_statSortDesc;
    } else {
        m_statSortCol = lv->iSubItem;
        m_statSortDesc = lv->iSubItem >= 2;  // 숫자 열은 큰 값부터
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

void CMainFrame::OnDblClkStats(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMITEMACTIVATE* ia = reinterpret_cast<NMITEMACTIVATE*>(pNMHDR);
    *pResult = 0;
    if (ia->iItem < 0 || (size_t)ia->iItem >= m_stats.size()) return;
    if (m_stats[ia->iItem].st.type == MQM_REC_GAP) return;
    SetMessageFilter(m_stats[ia->iItem].st.message);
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

std::wstring CMainFrame::HotText(const HotSpot& h, int col)
{
    switch (col) {
    case 0: return FmtCount(h.count);
    case 1: return m_hot.Total() ? Fmt(L"%.1f", h.count * 100.0 / (double)m_hot.Total()) : std::wstring();
    case 2: return h.func;
    case 3: return StallText(h.stall);
    case 4: return h.file.empty() ? std::wstring(L"(소스 정보 없음)") : BaseName(h.file);
    case 5: return h.line ? Fmt(L"%u", (unsigned)h.line) : std::wstring();
    case 6: return m_mon.Data().WallTime(h.lastQpc);
    }
    return std::wstring();
}

void CMainFrame::OnGetDispInfoHot(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVDISPINFO* di = reinterpret_cast<NMLVDISPINFO*>(pNMHDR);
    *pResult = 0;
    if (!(di->item.mask & LVIF_TEXT) || di->item.cchTextMax <= 0) return;
    size_t row = (size_t)di->item.iItem;
    std::wstring s;
    if (row < m_hotRows.size()) s = HotText(m_hotRows[row], di->item.iSubItem);
    lstrcpynW(di->item.pszText, s.c_str(), di->item.cchTextMax);
}

// 채집한 호출 스택들을 호출 스택 창에 보여 준다 (최근 것부터).
void CMainFrame::ShowSamples(const std::vector<StackSample>& samples, const std::wstring& title,
                             const std::wstring& pickFile, uint32_t pickLine)
{
    Analyzer& an = m_mon.Data();
    std::vector<StackView> views;
    for (size_t i = samples.size(); i-- > 0;) {
        const StackSample& s = samples[i];
        StackView v;
        v.stack = s.frames;
        v.caption = Fmt(L"%ls 채집  -  그 일을 시작한 지 %.0f ms째", an.WallTime(s.qpc).c_str(),
                        s.qpc > s.startQpc ? an.TicksToMs(s.qpc - s.startQpc) : 0.0);
        std::wstring how = StallText(m_mon.Symbols(), s);
        if (!how.empty()) v.caption += L"  -  " + how;
        views.push_back(v);
        if (!s.ownerFrames.empty()) {
            // UI 스레드가 기다리던 것을 쥐고 있던 스레드가 같은 순간에 하고 있던 일
            StackView o;
            o.stack = s.ownerFrames;
            o.caption = Fmt(L"[막고 있던 스레드 %u]  같은 순간에 이 스레드가 하고 있던 일 (UI 스레드가 기다리던 것을 쥐고 있었음)",
                            (unsigned)s.ownerTid);
            views.push_back(o);
        }
    }
    m_sourceWnd.ShowStacks(&m_mon.Symbols(), views, title, L"호출 스택 (맨 위가 그 순간 실행 중이던 곳)", pickFile,
                           pickLine);
}

void CMainFrame::OnDblClkHot(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMITEMACTIVATE* ia = reinterpret_cast<NMITEMACTIVATE*>(pNMHDR);
    *pResult = 0;
    if (ia->iItem < 0 || (size_t)ia->iItem >= m_hotRows.size()) return;
    const HotSpot& h = m_hotRows[ia->iItem];
    CWaitCursor wait;
    std::vector<StackSample> samples;
    for (size_t i = 0; i < h.seqs.size(); i++) {
        StackSample s;
        if (m_mon.Data().GetSample(h.seqs[i], s)) samples.push_back(s);
    }
    if (samples.empty()) return;
    std::wstring where = h.file.empty() ? std::wstring() : Fmt(L" (%ls:%u)", BaseName(h.file).c_str(), (unsigned)h.line);
    ShowSamples(samples, L"지연 지점 - " + h.func + where + Fmt(L"  표본 %ls개", FmtCount(h.count).c_str()), h.file, h.line);
}

// 오래 걸린 처리의 행을 두 번 누르면 그 도중에 채집한 호출 스택을 보여 준다.
void CMainFrame::OnDblClkLog(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMITEMACTIVATE* ia = reinterpret_cast<NMITEMACTIVATE*>(pNMHDR);
    *pResult = 0;
    if (ia->iItem < 0 || (size_t)ia->iItem >= m_log.size()) return;
    const MqmRecord r = m_log[ia->iItem];
    if (r.type != MQM_REC_MSG && r.type != MQM_REC_SENT && r.type != MQM_REC_GAP) return;
    Analyzer& an = m_mon.Data();
    std::vector<StackSample> samples;
    an.GetSamplesIn(r.qpc, r.qpc + r.dur, samples);
    if (samples.empty()) {
        AfxMessageBox(L"이 처리 도중에 채집한 호출 스택이 없습니다.\n\n"
                      L"호출 스택은 처리가 임계값(옵션 > 설정의 처리 시간)보다 오래 걸릴 때 그 도중에 채집합니다. "
                      L"[스택 N개]라고 적힌 행을 눌러 보세요.",
                      MB_ICONINFORMATION);
        return;
    }
    CWaitCursor wait;
    HotPick pick = m_hot.Pick(m_mon.Symbols(), samples.back().frames);
    std::wstring name = r.type == MQM_REC_GAP ? GapName(r.message) : MsgName(r.message);
    ShowSamples(samples,
                Fmt(L"처리 중 호출 스택 - %ls  (%ls ms 걸림, 표본 %u개)", name.c_str(), FmtMs(an.TicksToMs(r.dur)).c_str(),
                    (unsigned)samples.size()),
                pick.file, pick.line);
}

void CMainFrame::OnClickLog(NMHDR*, LRESULT* pResult)
{
    // 행을 읽는 동안 목록이 움직이지 않게 고정한다.
    *pResult = 0;
    if (m_followLog && IsLive()) {
        m_followLog = false;
        UpdateInfo();
    }
}

void CMainFrame::OnCustomDrawLog(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVCUSTOMDRAW* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(pNMHDR);
    *pResult = CDRF_DODEFAULT;
    if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
        *pResult = CDRF_NOTIFYITEMDRAW;
    } else if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
        size_t row = (size_t)cd->nmcd.dwItemSpec;
        if (row < m_log.size()) {
            const MqmRecord& r = m_log[row];
            if (r.type == MQM_REC_SENT) cd->clrText = kSentText;
            else if (r.type == MQM_REC_GAP) cd->clrText = kGapText;
            else if (r.type == MQM_REC_POST || r.type == MQM_REC_PROBE) cd->clrText = kPostText;
            if (m_mon.Data().IsOver(r)) cd->clrTextBk = kOverBack;
        }
        *pResult = CDRF_NEWFONT;
    }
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
