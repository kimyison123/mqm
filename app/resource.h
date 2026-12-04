// resource.h - 리소스와 명령 ID
#pragma once

// 대화 상자
#define IDD_TARGET              101
#define IDD_OPTIONS             102

// 대화 상자 컨트롤
#define IDC_TARGET_LIST         1001
#define IDC_REFRESH             1002
#define IDC_TARGET_HINT         1003
#define IDC_THR_WAIT            1010
#define IDC_THR_DUR             1011
#define IDC_PROBE_MS            1012
#define IDC_AUTOCAPTURE         1013
#define IDC_PRE_SEC             1014
#define IDC_POST_SEC            1015
#define IDC_OPT_SENT            1016
#define IDC_OPT_POST            1017
#define IDC_CAPTURE_DIR         1018

// 메인 창의 자식 컨트롤
#define IDC_INFO                2001
#define IDC_GRAPH               2002
#define IDC_TAB                 2003
#define IDC_LIST_STATS          2004
#define IDC_LIST_LOG            2005
#define IDC_LIST_POST           2006
#define IDC_LIST_QUEUE          2007
#define IDC_LIST_HOT            2008
#define IDC_LIST_INC            2009
#define IDC_SRC_FRAMES          2101
#define IDC_SRC_INFO            2102
#define IDC_SRC_BROWSE          2103
#define IDC_SRC_CODE            2104
#define IDC_SRC_PREV            2105
#define IDC_SRC_NEXT            2106
#define IDC_SRC_VIEWINFO        2107

// 명령
#define ID_FILE_ATTACH          32771
#define ID_FILE_DETACH          32772
#define ID_FILE_OPENLOG         32773
#define ID_FILE_SAVELOG         32774
#define ID_FILE_OPENCAPDIR      32775
#define ID_FILE_QUIT            32776
#define ID_VIEW_PAUSE           32780
#define ID_VIEW_CLEAR           32781
#define ID_VIEW_AUTOSCROLL      32782
#define ID_VIEW_RANGE_30        32783
#define ID_VIEW_RANGE_60        32784
#define ID_VIEW_RANGE_300       32785
#define ID_VIEW_RANGE_600       32786
#define ID_VIEW_RANGE_ALL       32787
#define ID_LOG_ONLYOVER         32790
#define ID_LOG_SHOWPOST         32791
#define ID_LOG_SHOWPROBE        32792
#define ID_LOG_FILTERMSG        32793
#define ID_LOG_FILTERCLEAR      32794
#define ID_OPT_SENT             32800
#define ID_OPT_POSTTRACE        32801
#define ID_OPT_AUTOCAPTURE      32802
#define ID_OPT_SETTINGS         32803
#define ID_OPT_SYSLOOPS         32804
#define ID_OPT_SAMPLE           32805
#define ID_VIEW_GRAPH_CAUSE     32810
#define ID_VIEW_GRAPH_FLOW      32811
#define ID_VIEW_GRAPH_TIMELINE  32812
#define ID_VIEW_GRAPH_BYMSG     32813
#define ID_VIEW_ROW_QUEUE       32815
#define ID_VIEW_ROW_RATE        32816
#define ID_VIEW_ROW_WAIT        32817
#define ID_VIEW_ROW_OCC         32818
