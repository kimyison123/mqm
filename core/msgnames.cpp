#include "msgnames.h"
#include <map>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

namespace mqm {

namespace {

struct StdName {
    uint32_t id;
    const wchar_t* name;
};

const StdName kStd[] = {
    {0x0000, L"WM_NULL"}, {0x0001, L"WM_CREATE"}, {0x0002, L"WM_DESTROY"}, {0x0003, L"WM_MOVE"},
    {0x0005, L"WM_SIZE"}, {0x0006, L"WM_ACTIVATE"}, {0x0007, L"WM_SETFOCUS"}, {0x0008, L"WM_KILLFOCUS"},
    {0x000A, L"WM_ENABLE"}, {0x000B, L"WM_SETREDRAW"}, {0x000C, L"WM_SETTEXT"}, {0x000D, L"WM_GETTEXT"},
    {0x000E, L"WM_GETTEXTLENGTH"}, {0x000F, L"WM_PAINT"}, {0x0010, L"WM_CLOSE"},
    {0x0011, L"WM_QUERYENDSESSION"}, {0x0012, L"WM_QUIT"}, {0x0013, L"WM_QUERYOPEN"},
    {0x0014, L"WM_ERASEBKGND"}, {0x0015, L"WM_SYSCOLORCHANGE"}, {0x0016, L"WM_ENDSESSION"},
    {0x0018, L"WM_SHOWWINDOW"}, {0x001A, L"WM_SETTINGCHANGE"}, {0x001B, L"WM_DEVMODECHANGE"},
    {0x001C, L"WM_ACTIVATEAPP"}, {0x001D, L"WM_FONTCHANGE"}, {0x001E, L"WM_TIMECHANGE"},
    {0x001F, L"WM_CANCELMODE"}, {0x0020, L"WM_SETCURSOR"}, {0x0021, L"WM_MOUSEACTIVATE"},
    {0x0022, L"WM_CHILDACTIVATE"}, {0x0023, L"WM_QUEUESYNC"}, {0x0024, L"WM_GETMINMAXINFO"},
    {0x0026, L"WM_PAINTICON"}, {0x0027, L"WM_ICONERASEBKGND"}, {0x0028, L"WM_NEXTDLGCTL"},
    {0x002A, L"WM_SPOOLERSTATUS"}, {0x002B, L"WM_DRAWITEM"}, {0x002C, L"WM_MEASUREITEM"},
    {0x002D, L"WM_DELETEITEM"}, {0x002E, L"WM_VKEYTOITEM"}, {0x002F, L"WM_CHARTOITEM"},
    {0x0030, L"WM_SETFONT"}, {0x0031, L"WM_GETFONT"}, {0x0032, L"WM_SETHOTKEY"}, {0x0033, L"WM_GETHOTKEY"},
    {0x0037, L"WM_QUERYDRAGICON"}, {0x0039, L"WM_COMPAREITEM"}, {0x003D, L"WM_GETOBJECT"},
    {0x0041, L"WM_COMPACTING"}, {0x0044, L"WM_COMMNOTIFY"}, {0x0046, L"WM_WINDOWPOSCHANGING"},
    {0x0047, L"WM_WINDOWPOSCHANGED"}, {0x0048, L"WM_POWER"}, {0x004A, L"WM_COPYDATA"},
    {0x004B, L"WM_CANCELJOURNAL"}, {0x004E, L"WM_NOTIFY"}, {0x0050, L"WM_INPUTLANGCHANGEREQUEST"},
    {0x0051, L"WM_INPUTLANGCHANGE"}, {0x0052, L"WM_TCARD"}, {0x0053, L"WM_HELP"},
    {0x0054, L"WM_USERCHANGED"}, {0x0055, L"WM_NOTIFYFORMAT"}, {0x007B, L"WM_CONTEXTMENU"},
    {0x007C, L"WM_STYLECHANGING"}, {0x007D, L"WM_STYLECHANGED"}, {0x007E, L"WM_DISPLAYCHANGE"},
    {0x007F, L"WM_GETICON"}, {0x0080, L"WM_SETICON"}, {0x0081, L"WM_NCCREATE"}, {0x0082, L"WM_NCDESTROY"},
    {0x0083, L"WM_NCCALCSIZE"}, {0x0084, L"WM_NCHITTEST"}, {0x0085, L"WM_NCPAINT"},
    {0x0086, L"WM_NCACTIVATE"}, {0x0087, L"WM_GETDLGCODE"}, {0x0088, L"WM_SYNCPAINT"},
    {0x00A0, L"WM_NCMOUSEMOVE"}, {0x00A1, L"WM_NCLBUTTONDOWN"}, {0x00A2, L"WM_NCLBUTTONUP"},
    {0x00A3, L"WM_NCLBUTTONDBLCLK"}, {0x00A4, L"WM_NCRBUTTONDOWN"}, {0x00A5, L"WM_NCRBUTTONUP"},
    {0x00A6, L"WM_NCRBUTTONDBLCLK"}, {0x00A7, L"WM_NCMBUTTONDOWN"}, {0x00A8, L"WM_NCMBUTTONUP"},
    {0x00A9, L"WM_NCMBUTTONDBLCLK"}, {0x00AB, L"WM_NCXBUTTONDOWN"}, {0x00AC, L"WM_NCXBUTTONUP"},
    {0x00AD, L"WM_NCXBUTTONDBLCLK"}, {0x00FE, L"WM_INPUT_DEVICE_CHANGE"}, {0x00FF, L"WM_INPUT"},
    {0x0100, L"WM_KEYDOWN"}, {0x0101, L"WM_KEYUP"}, {0x0102, L"WM_CHAR"}, {0x0103, L"WM_DEADCHAR"},
    {0x0104, L"WM_SYSKEYDOWN"}, {0x0105, L"WM_SYSKEYUP"}, {0x0106, L"WM_SYSCHAR"},
    {0x0107, L"WM_SYSDEADCHAR"}, {0x0109, L"WM_UNICHAR"}, {0x010D, L"WM_IME_STARTCOMPOSITION"},
    {0x010E, L"WM_IME_ENDCOMPOSITION"}, {0x010F, L"WM_IME_COMPOSITION"}, {0x0110, L"WM_INITDIALOG"},
    {0x0111, L"WM_COMMAND"}, {0x0112, L"WM_SYSCOMMAND"}, {0x0113, L"WM_TIMER"}, {0x0114, L"WM_HSCROLL"},
    {0x0115, L"WM_VSCROLL"}, {0x0116, L"WM_INITMENU"}, {0x0117, L"WM_INITMENUPOPUP"},
    {0x0119, L"WM_GESTURE"}, {0x011A, L"WM_GESTURENOTIFY"}, {0x011F, L"WM_MENUSELECT"},
    {0x0120, L"WM_MENUCHAR"}, {0x0121, L"WM_ENTERIDLE"}, {0x0122, L"WM_MENURBUTTONUP"},
    {0x0123, L"WM_MENUDRAG"}, {0x0124, L"WM_MENUGETOBJECT"}, {0x0125, L"WM_UNINITMENUPOPUP"},
    {0x0126, L"WM_MENUCOMMAND"}, {0x0127, L"WM_CHANGEUISTATE"}, {0x0128, L"WM_UPDATEUISTATE"},
    {0x0129, L"WM_QUERYUISTATE"}, {0x0132, L"WM_CTLCOLORMSGBOX"}, {0x0133, L"WM_CTLCOLOREDIT"},
    {0x0134, L"WM_CTLCOLORLISTBOX"}, {0x0135, L"WM_CTLCOLORBTN"}, {0x0136, L"WM_CTLCOLORDLG"},
    {0x0137, L"WM_CTLCOLORSCROLLBAR"}, {0x0138, L"WM_CTLCOLORSTATIC"}, {0x0200, L"WM_MOUSEMOVE"},
    {0x0201, L"WM_LBUTTONDOWN"}, {0x0202, L"WM_LBUTTONUP"}, {0x0203, L"WM_LBUTTONDBLCLK"},
    {0x0204, L"WM_RBUTTONDOWN"}, {0x0205, L"WM_RBUTTONUP"}, {0x0206, L"WM_RBUTTONDBLCLK"},
    {0x0207, L"WM_MBUTTONDOWN"}, {0x0208, L"WM_MBUTTONUP"}, {0x0209, L"WM_MBUTTONDBLCLK"},
    {0x020A, L"WM_MOUSEWHEEL"}, {0x020B, L"WM_XBUTTONDOWN"}, {0x020C, L"WM_XBUTTONUP"},
    {0x020D, L"WM_XBUTTONDBLCLK"}, {0x020E, L"WM_MOUSEHWHEEL"}, {0x0210, L"WM_PARENTNOTIFY"},
    {0x0211, L"WM_ENTERMENULOOP"}, {0x0212, L"WM_EXITMENULOOP"}, {0x0213, L"WM_NEXTMENU"},
    {0x0214, L"WM_SIZING"}, {0x0215, L"WM_CAPTURECHANGED"}, {0x0216, L"WM_MOVING"},
    {0x0218, L"WM_POWERBROADCAST"}, {0x0219, L"WM_DEVICECHANGE"}, {0x0220, L"WM_MDICREATE"},
    {0x0221, L"WM_MDIDESTROY"}, {0x0222, L"WM_MDIACTIVATE"}, {0x0223, L"WM_MDIRESTORE"},
    {0x0224, L"WM_MDINEXT"}, {0x0225, L"WM_MDIMAXIMIZE"}, {0x0226, L"WM_MDITILE"},
    {0x0227, L"WM_MDICASCADE"}, {0x0228, L"WM_MDIICONARRANGE"}, {0x0229, L"WM_MDIGETACTIVE"},
    {0x0230, L"WM_MDISETMENU"}, {0x0231, L"WM_ENTERSIZEMOVE"}, {0x0232, L"WM_EXITSIZEMOVE"},
    {0x0233, L"WM_DROPFILES"}, {0x0234, L"WM_MDIREFRESHMENU"}, {0x0240, L"WM_TOUCH"},
    {0x0245, L"WM_POINTERUPDATE"}, {0x0246, L"WM_POINTERDOWN"}, {0x0247, L"WM_POINTERUP"},
    {0x0281, L"WM_IME_SETCONTEXT"}, {0x0282, L"WM_IME_NOTIFY"}, {0x0283, L"WM_IME_CONTROL"},
    {0x0284, L"WM_IME_COMPOSITIONFULL"}, {0x0285, L"WM_IME_SELECT"}, {0x0286, L"WM_IME_CHAR"},
    {0x0288, L"WM_IME_REQUEST"}, {0x0290, L"WM_IME_KEYDOWN"}, {0x0291, L"WM_IME_KEYUP"},
    {0x02A0, L"WM_NCMOUSEHOVER"}, {0x02A1, L"WM_MOUSEHOVER"}, {0x02A2, L"WM_NCMOUSELEAVE"},
    {0x02A3, L"WM_MOUSELEAVE"}, {0x02B1, L"WM_WTSSESSION_CHANGE"}, {0x02E0, L"WM_DPICHANGED"},
    {0x0300, L"WM_CUT"}, {0x0301, L"WM_COPY"}, {0x0302, L"WM_PASTE"}, {0x0303, L"WM_CLEAR"},
    {0x0304, L"WM_UNDO"}, {0x0305, L"WM_RENDERFORMAT"}, {0x0306, L"WM_RENDERALLFORMATS"},
    {0x0307, L"WM_DESTROYCLIPBOARD"}, {0x0308, L"WM_DRAWCLIPBOARD"}, {0x0309, L"WM_PAINTCLIPBOARD"},
    {0x030A, L"WM_VSCROLLCLIPBOARD"}, {0x030B, L"WM_SIZECLIPBOARD"}, {0x030C, L"WM_ASKCBFORMATNAME"},
    {0x030D, L"WM_CHANGECBCHAIN"}, {0x030E, L"WM_HSCROLLCLIPBOARD"}, {0x030F, L"WM_QUERYNEWPALETTE"},
    {0x0310, L"WM_PALETTEISCHANGING"}, {0x0311, L"WM_PALETTECHANGED"}, {0x0312, L"WM_HOTKEY"},
    {0x0317, L"WM_PRINT"}, {0x0318, L"WM_PRINTCLIENT"}, {0x0319, L"WM_APPCOMMAND"},
    {0x031A, L"WM_THEMECHANGED"}, {0x031D, L"WM_CLIPBOARDUPDATE"}, {0x031E, L"WM_DWMCOMPOSITIONCHANGED"},
    {0x031F, L"WM_DWMNCRENDERINGCHANGED"}, {0x0320, L"WM_DWMCOLORIZATIONCOLORCHANGED"},
    {0x0321, L"WM_DWMWINDOWMAXIMIZEDCHANGE"},
    // MFC 내부 메시지 (afxpriv.h)
    {0x0360, L"WM_QUERYAFXWNDPROC"}, {0x0361, L"WM_SIZEPARENT"}, {0x0362, L"WM_SETMESSAGESTRING"},
    {0x0363, L"WM_IDLEUPDATECMDUI"}, {0x0364, L"WM_INITIALUPDATE"}, {0x0365, L"WM_COMMANDHELP"},
    {0x0366, L"WM_HELPHITTEST"}, {0x0367, L"WM_EXITHELPMODE"}, {0x0368, L"WM_RECALCPARENT"},
    {0x0369, L"WM_SIZECHILD"}, {0x036A, L"WM_KICKIDLE"}, {0x036B, L"WM_QUERYCENTERWND"},
    {0x036C, L"WM_DISABLEMODAL"}, {0x036D, L"WM_FLOATSTATUS"}, {0x036E, L"WM_ACTIVATETOPLEVEL"},
    {0x0373, L"WM_SOCKET_NOTIFY"}, {0x0374, L"WM_SOCKET_DEAD"}, {0x0375, L"WM_POPMESSAGESTRING"},
    {0x0376, L"WM_OCC_LOADFROMSTREAM"}, {0x0377, L"WM_OCC_LOADFROMSTORAGE"}, {0x0378, L"WM_OCC_INITNEW"},
    {0x0379, L"WM_QUEUE_SENTINEL"},
    {0x03E0, L"WM_DDE_INITIATE"}, {0x03E1, L"WM_DDE_TERMINATE"}, {0x03E2, L"WM_DDE_ADVISE"},
    {0x03E3, L"WM_DDE_UNADVISE"}, {0x03E4, L"WM_DDE_ACK"}, {0x03E5, L"WM_DDE_DATA"},
    {0x03E6, L"WM_DDE_REQUEST"}, {0x03E7, L"WM_DDE_POKE"}, {0x03E8, L"WM_DDE_EXECUTE"},
};

CsLock g_lock;
std::map<uint32_t, std::wstring> g_user;   // 사용자 매핑과 파일에서 불러온 이름
std::map<uint32_t, std::wstring> g_cache;  // 계산한 이름

const wchar_t* StdLookup(uint32_t id)
{
    int lo = 0, hi = (int)(sizeof(kStd) / sizeof(kStd[0])) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (kStd[mid].id == id) return kStd[mid].name;
        if (kStd[mid].id < id) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

std::wstring Trim(const std::wstring& s)
{
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return L"";
    size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

bool ParseId(const std::wstring& tok, uint32_t& id)
{
    std::wstring t = tok;
    for (size_t i = 0; i < t.size(); i++) t[i] = (wchar_t)towupper(t[i]);
    uint32_t base = 0;
    std::wstring num = t;
    if (t.compare(0, 7, L"WM_USER") == 0) { base = 0x0400; num = t.substr(7); }
    else if (t.compare(0, 6, L"WM_APP") == 0) { base = 0x8000; num = t.substr(6); }
    if (base) {
        num = Trim(num);
        if (num.empty()) { id = base; return true; }
        if (num[0] != L'+') return false;
        num = Trim(num.substr(1));
    }
    if (num.empty()) return false;
    wchar_t* end = NULL;
    unsigned long v = wcstoul(num.c_str(), &end, 0);
    if (!end || *end != 0) return false;
    id = base + (uint32_t)v;
    return true;
}

}  // namespace

int LoadUserMsgNames(const std::wstring& path)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD size = GetFileSize(h, NULL);
    if (size == INVALID_FILE_SIZE || size > 4 * 1024 * 1024) { CloseHandle(h); return 0; }
    std::vector<char> raw(size + 1);
    DWORD got = 0;
    ReadFile(h, raw.data(), size, &got, NULL);
    CloseHandle(h);
    raw[got] = 0;

    // UTF-8로 읽고, 실패하면 시스템 코드 페이지로 읽는다.
    const char* p = raw.data();
    int len = (int)got;
    if (len >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
        p += 3;
        len -= 3;
    }
    std::wstring text;
    if (len > 0) {
        UINT cp = CP_UTF8;
        int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, p, len, NULL, 0);
        if (n <= 0) { cp = CP_ACP; n = MultiByteToWideChar(cp, 0, p, len, NULL, 0); }
        if (n > 0) {
            text.resize(n);
            MultiByteToWideChar(cp, 0, p, len, &text[0], n);
        }
    }

    int count = 0;
    size_t pos = 0;
    AutoLock lk(g_lock);
    while (pos < text.size()) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        std::wstring line = Trim(text.substr(pos, eol - pos));
        pos = eol + 1;
        if (line.empty() || line[0] == L'#' || line[0] == L';') continue;
        // 마지막 공백 뒤가 이름, 그 앞이 ID ("WM_APP + 1 NAME" 형태도 허용)
        size_t sp = line.find_last_of(L" \t");
        if (sp == std::wstring::npos) continue;
        std::wstring idTok = Trim(line.substr(0, sp));
        std::wstring name = Trim(line.substr(sp + 1));
        uint32_t id;
        if (name.empty() || !ParseId(idTok, id)) continue;
        g_user[id] = name;
        g_cache.erase(id);
        count++;
    }
    return count;
}

bool ParseMsgId(const std::wstring& text, uint32_t& id)
{
    return ParseId(Trim(text), id);
}

void AddMsgName(uint32_t id, const std::wstring& name)
{
    AutoLock lk(g_lock);
    g_user[id] = name;
    g_cache.erase(id);
}

std::wstring MsgName(uint32_t id)
{
    AutoLock lk(g_lock);
    std::map<uint32_t, std::wstring>::iterator u = g_user.find(id);
    if (u != g_user.end()) return u->second;
    std::map<uint32_t, std::wstring>::iterator c = g_cache.find(id);
    if (c != g_cache.end()) return c->second;

    std::wstring name;
    const wchar_t* stdName = StdLookup(id);
    if (stdName) {
        name = stdName;
    } else if (id >= 0xC000 && id <= 0xFFFF) {
        // 등록 메시지는 클립보드 형식과 같은 아톰 테이블을 쓴다.
        wchar_t buf[128];
        int n = GetClipboardFormatNameW(id, buf, 128);
        if (n > 0) name = Fmt(L"\"%ls\" (0x%04X)", buf, id);
        else name = Fmt(L"등록 메시지 0x%04X", id);
    } else if (id >= 0x8000 && id < 0xC000) {
        name = Fmt(L"WM_APP+%u (0x%04X)", id - 0x8000, id);
    } else if (id >= 0x0400 && id < 0x8000) {
        name = Fmt(L"WM_USER+%u (0x%04X)", id - 0x0400, id);
    } else {
        name = Fmt(L"0x%04X", id);
    }
    g_cache[id] = name;
    return name;
}

}  // namespace mqm
