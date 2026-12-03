// SourceWnd.h - 송신 위치 창: 호출 경로와 소스 코드 (호출한 줄을 강조)
#pragma once

#include "../core/symbols.h"
#include "../core/source.h"

#define MQM_SOURCE_WND_CLASS L"MqmSourceWnd"

class CSourceWnd : public CWnd
{
public:
    CSourceWnd();

    // 창이 없으면 만들고, 주어진 호출 경로를 보여 준다. addrs[0]이 PostMessage를 부른 곳이다.
    void ShowCall(mqm::SymbolResolver* sym, const uint64_t addrs[3], const std::wstring& title);

protected:
    virtual BOOL PreTranslateMessage(MSG* pMsg);
    afx_msg int OnCreate(LPCREATESTRUCT lpCreateStruct);
    afx_msg void OnSize(UINT nType, int cx, int cy);
    afx_msg void OnClose();
    afx_msg void OnGetMinMaxInfo(MINMAXINFO* lpMMI);
    afx_msg void OnBrowse();
    afx_msg void OnFrameChanged(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnGetDispInfoCode(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnCustomDrawCode(NMHDR* pNMHDR, LRESULT* pResult);
    DECLARE_MESSAGE_MAP()

private:
    int  Dpi(int px) const { return ::MulDiv(px, m_dpi, 96); }
    void Layout();
    void ShowFrame(int index);  // index: 0 = PostMessage를 부른 곳, 1, 2 = 그 위
    void FitCodeColumn();
    void ScrollToCall();

    mqm::SymbolResolver* m_sym;
    mqm::SourceLocator   m_locator;
    uint64_t  m_addr[3];
    int       m_cur;
    bool      m_filling;

    mqm::SourceLoc m_loc;               // 지금 보여 주는 위치 (file이 비어 있으면 소스 정보 없음)
    std::vector<std::wstring> m_lines;  // 읽은 소스

    int       m_dpi;
    int       m_charW;
    CFont     m_font, m_mono;
    CListCtrl m_frames;
    CStatic   m_info;
    CButton   m_browse;
    CListCtrl m_code;
};
