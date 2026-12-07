// SourceWnd.h - 호출 스택 창: 호출 스택과 소스 코드 (해당 줄을 강조)
//   - 송신 위치: PostMessage를 부른 곳의 스택 1개
//   - 스택 여러 개를 이전/다음으로 넘겨 보는 기능도 있다 (지금은 송신 위치 1개만 쓴다)
#pragma once

#include "../core/symbols.h"
#include "../core/source.h"

#define MQM_SOURCE_WND_CLASS L"MqmSourceWnd"

// 보여 줄 호출 스택 1개
struct StackView {
    std::vector<uint64_t> stack;  // stack[0]이 맨 위(가장 안쪽), 뒤로 갈수록 호출한 쪽
    std::wstring caption;         // 여러 개를 넘겨 볼 때 보여 주는 설명
};

class CSourceWnd : public CWnd
{
public:
    CSourceWnd();

    // 창이 없으면 만들고, 주어진 호출 스택을 보여 준다. stack[0]이 PostMessage를 부른 곳이고 뒤로 갈수록 위다.
    void ShowCall(mqm::SymbolResolver* sym, const std::vector<uint64_t>& stack, const std::wstring& title);
    // 스택 여러 개를 넘겨 가며 보여 준다. topLabel은 목록 머리글("호출 스택 (맨 위가 ...)").
    // pickFile/pickLine이 있으면 그 줄의 프레임을 처음에 고른다.
    void ShowStacks(mqm::SymbolResolver* sym, const std::vector<StackView>& views, const std::wstring& title,
                    const std::wstring& topLabel, const std::wstring& pickFile, uint32_t pickLine);

protected:
    virtual BOOL PreTranslateMessage(MSG* pMsg);
    afx_msg int OnCreate(LPCREATESTRUCT lpCreateStruct);
    afx_msg void OnSize(UINT nType, int cx, int cy);
    afx_msg void OnClose();
    afx_msg void OnGetMinMaxInfo(MINMAXINFO* lpMMI);
    afx_msg void OnBrowse();
    afx_msg void OnPrev();
    afx_msg void OnNext();
    afx_msg void OnFrameChanged(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnCustomDrawFrames(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnGetDispInfoCode(NMHDR* pNMHDR, LRESULT* pResult);
    afx_msg void OnCustomDrawCode(NMHDR* pNMHDR, LRESULT* pResult);
    DECLARE_MESSAGE_MAP()

private:
    int  Dpi(int px) const { return ::MulDiv(px, m_dpi, 96); }
    void Layout();
    void ShowView(size_t index);  // index번째 스택을 목록에 채운다
    void ShowFrame(int row);      // 호출 스택의 row번째 줄의 소스를 보여 준다
    void FitCodeColumn();
    void ScrollToCall();

    // 호출 스택의 한 줄. 인라인된 함수는 주소 하나가 여러 줄로 펼쳐진다.
    struct Frame {
        std::wstring   text;
        mqm::SourceLoc loc;  // file이 비어 있으면 소스 정보 없음
    };

    mqm::SymbolResolver* m_sym;
    std::vector<StackView> m_views;
    size_t    m_view;
    std::wstring m_pickFile;
    uint32_t  m_pickLine;
    mqm::SourceLocator m_locator;
    std::vector<Frame> m_stack;
    int       m_cur;
    bool      m_filling;

    mqm::SourceLoc m_loc;               // 지금 보여 주는 위치 (file이 비어 있으면 소스 정보 없음)
    std::vector<std::wstring> m_lines;  // 읽은 소스

    int       m_dpi;
    int       m_charW;
    CFont     m_font, m_mono;
    CButton   m_prev, m_next;
    CStatic   m_viewInfo;
    CListCtrl m_frames;
    CStatic   m_info;
    CButton   m_browse;
    CListCtrl m_code;
};
