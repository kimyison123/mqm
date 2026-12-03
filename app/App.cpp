#include "pch.h"
#include "App.h"
#include "MainFrm.h"

CMqmApp theApp;

BOOL CMqmApp::InitInstance()
{
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_WIN95_CLASSES | ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    CWinApp::InitInstance();
    SetRegistryKey(L"mqm");  // 설정은 HKCU\Software\mqm 아래에 저장한다

    CMainFrame* frame = new CMainFrame;  // 창이 파괴될 때 스스로 삭제된다
    if (!frame->CreateFrame()) return FALSE;
    m_pMainWnd = frame;
    frame->ShowWindow(m_nCmdShow);
    frame->UpdateWindow();
    frame->HandleCommandLine();
    return TRUE;
}
