#include "pch.h"
#include "SourceWnd.h"
#include "resource.h"
#include "../core/format.h"

using namespace mqm;

namespace {

const COLORREF kCallBack = RGB(255, 228, 110);  // 호출한 줄
const COLORREF kFuncBack = RGB(243, 247, 255);  // 그 줄이 들어 있는 함수
const COLORREF kNoSourceText = RGB(130, 130, 130);
const int kMaxShownChars = 259;                 // 리스트 컨트롤이 한 칸에 그리는 최대 글자 수

int Larger(int a, int b)
{
    return a > b ? a : b;
}

}  // namespace

BEGIN_MESSAGE_MAP(CSourceWnd, CWnd)
    ON_WM_CREATE()
    ON_WM_SIZE()
    ON_WM_CLOSE()
    ON_WM_GETMINMAXINFO()
    ON_BN_CLICKED(IDC_SRC_BROWSE, &CSourceWnd::OnBrowse)
    ON_BN_CLICKED(IDC_SRC_PREV, &CSourceWnd::OnPrev)
    ON_BN_CLICKED(IDC_SRC_NEXT, &CSourceWnd::OnNext)
    ON_NOTIFY(LVN_ITEMCHANGED, IDC_SRC_FRAMES, &CSourceWnd::OnFrameChanged)
    ON_NOTIFY(NM_CUSTOMDRAW, IDC_SRC_FRAMES, &CSourceWnd::OnCustomDrawFrames)
    ON_NOTIFY(LVN_GETDISPINFO, IDC_SRC_CODE, &CSourceWnd::OnGetDispInfoCode)
    ON_NOTIFY(NM_CUSTOMDRAW, IDC_SRC_CODE, &CSourceWnd::OnCustomDrawCode)
END_MESSAGE_MAP()

CSourceWnd::CSourceWnd()
    : m_sym(NULL), m_view(0), m_pickLine(0), m_cur(0), m_filling(false), m_dpi(96), m_charW(8)
{
}

void CSourceWnd::ShowCall(SymbolResolver* sym, const std::vector<uint64_t>& stack, const std::wstring& title)
{
    std::vector<StackView> views(1);
    views[0].stack = stack;
    ShowStacks(sym, views, title, L"호출 스택 (맨 위가 PostMessage를 부른 곳)", L"", 0);
}

void CSourceWnd::ShowStacks(SymbolResolver* sym, const std::vector<StackView>& views, const std::wstring& title,
                            const std::wstring& topLabel, const std::wstring& pickFile, uint32_t pickLine)
{
    if (!GetSafeHwnd()) {
        WNDCLASS wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = ::DefWindowProc;
        wc.hInstance = AfxGetInstanceHandle();
        wc.hCursor = ::LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = AfxGetApp()->LoadIcon(IDR_MAINFRAME);
        wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
        wc.lpszClassName = MQM_SOURCE_WND_CLASS;
        if (!AfxRegisterClass(&wc)) return;

        HDC screen = ::GetDC(NULL);
        int dpi = ::GetDeviceCaps(screen, LOGPIXELSY);
        ::ReleaseDC(NULL, screen);
        if (dpi <= 0) dpi = 96;
        // 메인 창과 따로 움직이도록 소유자 없이 만든다. 메인 창이 닫힐 때 함께 닫는다.
        if (!CreateEx(0, MQM_SOURCE_WND_CLASS, title.c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                      CW_USEDEFAULT, ::MulDiv(960, dpi, 96), ::MulDiv(800, dpi, 96), NULL, NULL))
            return;
    }
    SetWindowText(title.c_str());
    m_sym = sym;
    m_views = views;
    m_pickFile = pickFile;
    m_pickLine = pickLine;

    LVCOLUMN col;
    ZeroMemory(&col, sizeof(col));
    col.mask = LVCF_TEXT;
    col.pszText = const_cast<LPWSTR>(topLabel.c_str());
    m_frames.SetColumn(1, &col);

    // 넘겨 볼 것이 있을 때만 이전/다음 줄을 보여 준다.
    bool nav = m_views.size() > 1 || (!m_views.empty() && !m_views[0].caption.empty());
    m_prev.ShowWindow(nav ? SW_SHOW : SW_HIDE);
    m_next.ShowWindow(nav ? SW_SHOW : SW_HIDE);
    m_viewInfo.ShowWindow(nav ? SW_SHOW : SW_HIDE);
    Layout();

    // 줄 위치를 맞추려면 창 크기가 정해져 있어야 하므로 먼저 보여 준다.
    ShowWindow(IsIconic() ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow();
    ShowView(0);
}

void CSourceWnd::ShowView(size_t index)
{
    m_view = index;
    m_stack.clear();
    if (m_sym && index < m_views.size()) {
        // 호출 스택을 만든다. 인라인된 함수는 안쪽부터 한 줄씩 펼친다.
        const std::vector<uint64_t>& stack = m_views[index].stack;
        for (size_t i = 0; i < stack.size(); i++) {
            if (stack[i] == 0 || m_sym->IsHookFrame(stack[i])) continue;  // mqm 자신의 훅 프레임은 뺀다
            SourceChain chain;
            if (m_sym->GetSource(stack[i], chain)) {
                for (size_t k = 0; k < chain.size(); k++) {
                    Frame f;
                    f.text = chain[k].text.empty() ? m_sym->Resolve(stack[i]) : chain[k].text;
                    f.loc = chain[k];
                    m_stack.push_back(f);
                }
            } else {
                Frame f;
                f.text = m_sym->Resolve(stack[i]);
                m_stack.push_back(f);
            }
        }
    }

    // 목록을 채우고 줄 하나를 고른다: 지정한 줄이 있으면 그 줄, 없으면 소스를 아는 가장 안쪽 줄.
    m_filling = true;
    m_frames.DeleteAllItems();
    int pick = -1, wanted = -1;
    for (size_t i = 0; i < m_stack.size(); i++) {
        const Frame& f = m_stack[i];
        // "모듈!함수+오프셋 (파일:줄)"에서 이름만 떼어 낸다. 파일과 줄은 따로 칸이 있다.
        std::wstring name = f.text;
        if (!f.loc.file.empty()) {
            size_t paren = name.rfind(L" (");
            if (paren != std::wstring::npos) name = name.substr(0, paren);
            if (f.loc.inlined) name = L"[인라인] " + name;
        }
        m_frames.InsertItem((int)i, i == 0 ? L"=>" : L"");
        m_frames.SetItemText((int)i, 1, name.c_str());
        if (!f.loc.file.empty()) {
            std::wstring file = f.loc.file;
            size_t slash = file.find_last_of(L"\\/");
            if (slash != std::wstring::npos) file = file.substr(slash + 1);
            m_frames.SetItemText((int)i, 2, file.c_str());
            m_frames.SetItemText((int)i, 3, Fmt(L"%u", (unsigned)f.loc.line).c_str());
        }
        if (pick < 0 && !f.loc.file.empty()) pick = (int)i;
        if (wanted < 0 && m_pickLine != 0 && f.loc.line == m_pickLine && f.loc.file == m_pickFile) wanted = (int)i;
    }
    if (wanted >= 0) pick = wanted;
    if (pick < 0 && !m_stack.empty()) pick = 0;
    if (pick >= 0) {
        m_frames.SetItemState(pick, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        m_frames.EnsureVisible(pick, FALSE);
    }
    m_filling = false;

    if (m_viewInfo.GetSafeHwnd()) {
        std::wstring info;
        if (index < m_views.size()) {
            info = m_views.size() > 1 ? Fmt(L"%u / %u   ", (unsigned)(index + 1), (unsigned)m_views.size()) : std::wstring();
            info += m_views[index].caption;
        }
        m_viewInfo.SetWindowText(info.c_str());
        m_prev.EnableWindow(index > 0);
        m_next.EnableWindow(index + 1 < m_views.size());
    }
    ShowFrame(pick);
}

void CSourceWnd::OnPrev()
{
    if (m_view > 0) ShowView(m_view - 1);
}

void CSourceWnd::OnNext()
{
    if (m_view + 1 < m_views.size()) ShowView(m_view + 1);
}

BOOL CSourceWnd::PreTranslateMessage(MSG* pMsg)
{
    if (pMsg->message == WM_KEYDOWN && pMsg->wParam == VK_ESCAPE &&
        (pMsg->hwnd == m_hWnd || ::IsChild(m_hWnd, pMsg->hwnd))) {
        ShowWindow(SW_HIDE);
        return TRUE;
    }
    return CWnd::PreTranslateMessage(pMsg);
}

int CSourceWnd::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
    if (CWnd::OnCreate(lpCreateStruct) == -1) return -1;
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
    m_mono.CreateFont(-::MulDiv(10, m_dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    {
        CClientDC dc(this);
        CFont* old = dc.SelectObject(&m_mono);
        m_charW = dc.GetTextExtent(L"0", 1).cx;
        dc.SelectObject(old);
        if (m_charW <= 0) m_charW = 8;
    }

    CRect r(0, 0, 10, 10);
    DWORD ex = LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER;
    if (!m_prev.Create(L"< 이전", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, r, this, IDC_SRC_PREV) ||
        !m_next.Create(L"다음 >", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, r, this, IDC_SRC_NEXT) ||
        !m_viewInfo.Create(L"", WS_CHILD | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, r, this, IDC_SRC_VIEWINFO))
        return -1;
    m_prev.SetFont(&m_font);
    m_next.SetFont(&m_font);
    m_viewInfo.SetFont(&m_font);
    if (!m_frames.Create(WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                         r, this, IDC_SRC_FRAMES))
        return -1;
    m_frames.SetExtendedStyle(ex);
    m_frames.SetFont(&m_font);
    // Visual Studio의 호출 스택 창과 같은 순서: 맨 위(=>)가 PostMessage를 부른 곳이고 아래로 갈수록 호출한 쪽.
    m_frames.InsertColumn(0, L"", LVCFMT_LEFT, Dpi(30));
    m_frames.InsertColumn(1, L"호출 스택 (맨 위가 PostMessage를 부른 곳)", LVCFMT_LEFT, Dpi(560));
    m_frames.InsertColumn(2, L"파일", LVCFMT_LEFT, Dpi(200));
    m_frames.InsertColumn(3, L"줄", LVCFMT_RIGHT, Dpi(60));

    if (!m_info.Create(L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, r, this,
                       IDC_SRC_INFO))
        return -1;
    m_info.SetFont(&m_font);
    if (!m_browse.Create(L"소스 파일 찾기...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, r, this, IDC_SRC_BROWSE))
        return -1;
    m_browse.SetFont(&m_font);

    if (!m_code.Create(WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL |
                           LVS_NOCOLUMNHEADER,
                       r, this, IDC_SRC_CODE))
        return -1;
    m_code.SetExtendedStyle(ex);
    m_code.SetFont(&m_mono);
    m_code.InsertColumn(0, L"줄", LVCFMT_LEFT, m_charW * 8 + Dpi(12));
    m_code.InsertColumn(1, L"소스", LVCFMT_LEFT, Dpi(800));
    return 0;
}

void CSourceWnd::OnSize(UINT nType, int cx, int cy)
{
    CWnd::OnSize(nType, cx, cy);
    if (nType != SIZE_MINIMIZED) Layout();
}

void CSourceWnd::OnGetMinMaxInfo(MINMAXINFO* lpMMI)
{
    lpMMI->ptMinTrackSize.x = Dpi(520);
    lpMMI->ptMinTrackSize.y = Dpi(360);
}

void CSourceWnd::OnClose()
{
    ShowWindow(SW_HIDE);  // 다음에 다시 쓴다
}

void CSourceWnd::Layout()
{
    if (!m_code.GetSafeHwnd()) return;
    CRect rc;
    GetClientRect(&rc);
    int m = Dpi(8), framesH = Dpi(176), rowH = Dpi(26), buttonW = Dpi(140), navW = Dpi(70);
    int w = rc.Width() - 2 * m;
    if (w < 10) w = 10;
    int top = m;
    if (m_prev.GetSafeHwnd() && (m_prev.GetStyle() & WS_VISIBLE)) {
        // 스택 여러 개를 넘겨 보는 줄
        m_prev.MoveWindow(m, top, navW, rowH);
        m_next.MoveWindow(m + navW + Dpi(4), top, navW, rowH);
        int x = m + 2 * navW + Dpi(14);
        m_viewInfo.MoveWindow(x, top + Dpi(5), Larger(10, rc.right - m - x), rowH - Dpi(6));
        top += rowH + Dpi(6);
        framesH = Dpi(196);
    }
    m_frames.MoveWindow(m, top, w, framesH);
    m_frames.SetColumnWidth(1, Larger(Dpi(200), w - Dpi(30) - Dpi(200) - Dpi(60) - Dpi(8) - ::GetSystemMetrics(SM_CXVSCROLL)));
    int y = top + framesH + Dpi(6);
    m_info.MoveWindow(m, y + Dpi(5), Larger(10, w - buttonW - m), rowH - Dpi(6));
    m_browse.MoveWindow(rc.right - m - buttonW, y, buttonW, rowH);
    y += rowH + Dpi(6);
    m_code.MoveWindow(m, y, w, Larger(10, rc.bottom - m - y));
    FitCodeColumn();
}

// 소스 칸의 너비를 가장 긴 줄에 맞춘다 (가로 스크롤). 짧으면 창 너비만큼 채운다.
void CSourceWnd::FitCodeColumn()
{
    if (!m_code.GetSafeHwnd()) return;
    size_t longest = 0;
    for (size_t i = 0; i < m_lines.size(); i++)
        if (m_lines[i].size() > longest) longest = m_lines[i].size();
    if (longest > (size_t)kMaxShownChars) longest = (size_t)kMaxShownChars;
    CRect rc;
    m_code.GetClientRect(&rc);
    int fill = rc.Width() - m_code.GetColumnWidth(0);
    int need = (int)longest * m_charW + Dpi(24);
    m_code.SetColumnWidth(1, Larger(fill, need));
}

void CSourceWnd::ShowFrame(int row)
{
    m_cur = row;
    m_loc = SourceLoc();
    m_lines.clear();

    std::wstring info;
    if (row < 0 || (size_t)row >= m_stack.size()) {
        info = L"호출 위치를 알 수 없습니다.";
    } else if (m_stack[row].loc.file.empty()) {
        info = L"이 위치의 소스 정보가 없습니다. 그 모듈의 .pdb(줄 정보 포함)가 있어야 파일과 줄을 알 수 있습니다.";
    } else {
        m_loc = m_stack[row].loc;
        const SourceLoc& loc = m_loc;
        std::wstring path = m_locator.Find(loc.file);
        std::wstring err;
        if (path.empty()) {
            info = Fmt(L"%u번째 줄 - 이 PC에 소스 파일이 없습니다. [소스 파일 찾기]로 위치를 알려 주세요:  %ls",
                       (unsigned)loc.line, loc.file.c_str());
        } else if (!LoadSourceLines(path, m_lines, err)) {
            info = err;
        } else {
            std::wstring name = path;
            size_t slash = name.find_last_of(L"\\/");
            if (slash != std::wstring::npos) name = name.substr(slash + 1);
            info = Fmt(L"%ls  %u번째 줄", name.c_str(), (unsigned)loc.line);
            if (loc.line > m_lines.size()) info += L" (파일이 빌드할 때와 다릅니다)";
            info += L"   -   " + path;
        }
    }
    m_info.SetWindowText(info.c_str());
    m_browse.EnableWindow(!m_loc.file.empty());

    m_code.SetItemCountEx((int)m_lines.size(), 0);
    FitCodeColumn();
    ScrollToCall();
    m_code.Invalidate(FALSE);
}

// 호출한 줄이 보이도록 옮긴다. 함수가 한 화면에 들어오면 함수 첫머리부터 보여 준다.
void CSourceWnd::ScrollToCall()
{
    if (m_lines.empty() || m_loc.line == 0) return;
    int line = (m_loc.line < m_lines.size() ? (int)m_loc.line : (int)m_lines.size()) - 1;
    int perPage = m_code.GetCountPerPage();
    if (perPage < 1) perPage = 1;
    int top = line - perPage / 3;
    int funcFirst = (int)m_loc.funcFirst - 1;
    if (m_loc.funcFirst > 0 && funcFirst <= line && line - funcFirst < perPage - 4) top = funcFirst - 2;
    if (top < 0) top = 0;
    CRect item;
    if (!m_code.GetItemRect(0, &item, LVIR_BOUNDS) || item.Height() <= 0) return;
    m_code.Scroll(CSize(0, (top - m_code.GetTopIndex()) * item.Height()));
}

void CSourceWnd::OnFrameChanged(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLISTVIEW* lv = reinterpret_cast<NMLISTVIEW*>(pNMHDR);
    *pResult = 0;
    if (m_filling || lv->iItem < 0) return;
    if (!(lv->uChanged & LVIF_STATE)) return;
    if ((lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED))
        ShowFrame(lv->iItem);
}

// 소스 정보가 없는 프레임(시스템 DLL 등)은 흐리게 그린다.
void CSourceWnd::OnCustomDrawFrames(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVCUSTOMDRAW* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(pNMHDR);
    *pResult = CDRF_DODEFAULT;
    if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
        *pResult = CDRF_NOTIFYITEMDRAW;
    } else if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
        size_t row = (size_t)cd->nmcd.dwItemSpec;
        if (row < m_stack.size() && m_stack[row].loc.file.empty()) cd->clrText = kNoSourceText;
        *pResult = CDRF_NEWFONT;
    }
}

void CSourceWnd::OnBrowse()
{
    if (m_loc.file.empty()) return;
    std::wstring name = m_loc.file;
    size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring::npos) name = name.substr(slash + 1);
    CFileDialog dlg(TRUE, NULL, name.c_str(), OFN_FILEMUSTEXIST | OFN_HIDEREADONLY,
                    L"소스 파일 (*.cpp;*.c;*.cc;*.cxx;*.h;*.hpp;*.inl)|*.cpp;*.c;*.cc;*.cxx;*.h;*.hpp;*.inl|"
                    L"모든 파일 (*.*)|*.*||",
                    this);
    if (dlg.DoModal() != IDOK) return;
    m_locator.Learn(m_loc.file, std::wstring((LPCWSTR)dlg.GetPathName()));
    ShowFrame(m_cur);
}

void CSourceWnd::OnGetDispInfoCode(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVDISPINFO* di = reinterpret_cast<NMLVDISPINFO*>(pNMHDR);
    *pResult = 0;
    if (!(di->item.mask & LVIF_TEXT) || di->item.cchTextMax <= 0) return;
    size_t row = (size_t)di->item.iItem;
    if (row >= m_lines.size()) {
        di->item.pszText[0] = 0;
        return;
    }
    if (di->item.iSubItem == 0) {
        std::wstring s = Fmt(L"%ls%5u", row + 1 == m_loc.line ? L"=>" : L"  ", (unsigned)(row + 1));
        lstrcpynW(di->item.pszText, s.c_str(), di->item.cchTextMax);
    } else {
        lstrcpynW(di->item.pszText, m_lines[row].c_str(), di->item.cchTextMax);
    }
}

void CSourceWnd::OnCustomDrawCode(NMHDR* pNMHDR, LRESULT* pResult)
{
    NMLVCUSTOMDRAW* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(pNMHDR);
    *pResult = CDRF_DODEFAULT;
    if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
        *pResult = CDRF_NOTIFYITEMDRAW;
    } else if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
        uint32_t line = (uint32_t)cd->nmcd.dwItemSpec + 1;
        if (line == m_loc.line) cd->clrTextBk = kCallBack;
        else if (m_loc.funcLast != 0 && line >= m_loc.funcFirst && line <= m_loc.funcLast) cd->clrTextBk = kFuncBack;
        *pResult = CDRF_NEWFONT;
    }
}
