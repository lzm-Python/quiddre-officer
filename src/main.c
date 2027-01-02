/*
 * Quiddre Officer 0.7.0
 * 自研排版内核第二层：在行盒/段落流/分页之上接入内联图片与页眉页脚。
 * 编辑、光标、选区、IME 全部自绘，不再依赖 RichEdit 做正文。
 * RichEdit 只留作 RTF 导入导出的桥。
 */

#define WINVER 0x0601
#define _WIN32_WINNT 0x0601

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <richedit.h>
#include <imm.h>
#include <wincodec.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "qdoc.h"
#include "qstyle.h"
#include "layout.h"
#include "qref.h"
#include "qsl.h"
#include "oofile.h"
#include "more.h"
#include "md.h"
#include "csv.h"
#include "rtf.h"
#include "pdf.h"
#include "html.h"
#include "json.h"
#include "ext22.h"
#include "more27.h"
#include "uof.h"
#include "wps.h"
static BOOL IsImportOnly(const wchar_t *p);
static BOOL IsSheet22(const wchar_t *p);
#include "txt.h"
#include "pnm.h"
#include "pngenc.h"
#include "wpl.h"
#include "cfbw.h"
#include "xlsw.h"
#include "xlsbw.h"
#include "docw.h"
#include "pptw.h"
#include "pptp.h"
#include "legacy.h"
#include "ofd.h"
#include "oldbin.h"
#include "odf.h"
#include "xlsb.h"

#define APP_NAME   L"Quiddre Officer"
#define APP_VER L"4.7"

/* 新版外壳的几何：标题栏 34 + 选项卡 37 + 功能区 108 */
#define TITLE_H   34
#define TABS_H    37
#define RIBBON_H  108
#define TOP_H     (TITLE_H + TABS_H + RIBBON_H)
#define STATUS_H  26
#define PAGE_GAP  20
#define LEFT_W    186
#define RIGHT_W   238

#define TAB_FILE  0
#define TAB_HOME  1
#define TAB_INS   2
#define TAB_TBL   3
#define TAB_PAGE  4
#define TAB_VIEW  5
#define TAB_REVIEW 6
#define TAB_COUNT 7

/* 功能区按钮形态 */
#define RK_BIG    0     /* 图标在上、文字在下的大按钮 */
#define RK_MINI   1     /* 一列里的小按钮 */
#define RK_FIELD  2     /* 带边框的取值框 */

/* 图标 */
enum {
    IC_NONE = 0, IC_NEW, IC_OPEN, IC_SAVE, IC_PDF, IC_PRINT, IC_EXPORT, IC_IMPORT,
    IC_BOLD, IC_UNDER, IC_AL, IC_AC, IC_AR, IC_LIST, IC_NUM, IC_SPACE, IC_INDENT,
    IC_LINE, IC_UNDO, IC_REDO, IC_FIND, IC_REPL, IC_COPY, IC_CUT, IC_PASTE,
    IC_TABLE, IC_IMAGE, IC_HEADER, IC_FOOTER, IC_MERGE_R, IC_MERGE_D, IC_BORDER,
    IC_HDR, IC_PAGE, IC_ZIN, IC_ZOUT, IC_HELP, IC_PAPER, IC_MARGIN, IC_DOC, IC_QREF,
    IC_SIZE_UP, IC_SIZE_DN, IC_PARA, IC_CHAR, IC_ITAL, IC_SUP, IC_SUB, IC_COLOR,
    IC_FACE, IC_SHEETADD, IC_SHEETNEXT, IC_NUMFMT,
    IC_SORTA, IC_SORTD, IC_FILTER, IC_FREEZE, IC_CHART,
    IC_STY_B, IC_STY_H1, IC_STY_H2, IC_STY_H3, IC_TOC,
    IC_CMT, IC_CMT_LST, IC_CMT_DEL, IC_TRACK, IC_REV_ACC, IC_REV_REJ
};

#define ID_NEW      1013
#define ID_OPEN     1001
#define ID_SAVE     1002
#define ID_TXT      1003
#define ID_BOLD     1004
#define ID_UNDER    1005
#define ID_SIZE     1006
#define ID_LINE     1007
#define ID_INDENT   1008
#define ID_LEFT     1009
#define ID_CENTER   1010
#define ID_RIGHT    1011
#define ID_TIMER    1012

/* 4.7：自动备份要用到，实现放在文件尾部（WndProc 在前） */
static int g_autoTick;
static void AutosaveTick(void);
#define ID_ZOOM_IN  1014
#define ID_ZOOM_OUT 1015
#define ID_ZOOM_100 1016
#define ID_EXP_QROF 1017
#define ID_EXP_RTF  1018
#define ID_ABOUT    1019
#define ID_IMG      1020
#define ID_HDR      1021
#define ID_FTR      1022
#define ID_TBL      1023
#define ID_PAGE     1024
#define ID_PDF      1025
#define ID_PRINT    1026
#define ID_LIST     1027
#define ID_NUM      1028
#define ID_SPACE    1029
#define ID_FIND     1030
#define ID_REPL     1031
#define ID_COPY     1032
#define ID_CUT      1033
#define ID_PASTE    1034
#define ID_MRGR     1035
#define ID_MRGD     1036
#define ID_BORD     1037
#define ID_TBHR     1038
#define ID_DOCX     1039
#define ID_SAVEDOC  1040
#define ID_PAPER_A4 1041
#define ID_PAPER_LT 1042
#define ID_MRG_N    1043
#define ID_MRG_W    1044
#define ID_BORD_ON  1045
#define ID_BORD_OFF 1046
#define ID_WIN_MIN  1050
#define ID_WIN_MAX  1051
#define ID_WIN_CLOSE 1052
#define ID_QREF     1053
#define ID_UNDO     1054
#define ID_REDO     1055
#define ID_LIST_OFF 1056
#define ID_BORD_T   1057
#define ID_BORD_R   1058
#define ID_BORD_B   1059
#define ID_BORD_L   1060
#define ID_MRG_C    1061
#define ID_PAGE_SETUP 1062
#define ID_SIZE_UP  1063
#define ID_SIZE_DN  1064
#define ID_SH_ADDR  1065
#define ID_SH_ADDC  1066
#define ID_SH_DELR  1067
#define ID_SH_DELC  1068
#define ID_SH_CLR   1069
#define ID_SH_BACK  1070
#define ID_SH_TXT   1071
#define ID_SH_NEW   1072
#define ID_SH_SORTA  1210
#define ID_SH_SORTD  1211
#define ID_SH_FILTER 1212
#define ID_SH_FREEZE 1213
#define ID_SH_CHART  1214
#define ID_SH_MRGR   1215
#define ID_SH_MRGD   1216
#define ID_SH_UNMGR  1217
#define ID_SL_NEW   1073
#define ID_SL_ADD   1074
#define ID_SL_DEL   1075
#define ID_SL_UP    1076
#define ID_SL_DN    1077
#define ID_SL_BOX   1078
#define ID_SL_DELBOX 1079
#define ID_SL_BACK  1080
#define ID_SL_SZUP  1081
#define ID_SL_SZDN  1082
#define ID_SL_BOLD  1083
#define ID_SL_AL    1084
#define ID_SL_AC    1085
#define ID_SL_AR    1086
#define ID_SL_IMG   1087
#define ID_SL_DELIMG 1088
#define ID_SL_FIT   1089
#define ID_SL_IMGBIG 1090
#define ID_SL_IMGSML 1091
#define ID_SL_RECT   1200
#define ID_SL_ARROW  1201
#define ID_SL_ELLIPSE 1202
#define ID_SL_COLOR  1203
#define ID_SH_IMG   1092
#define ID_SH_DELIMG 1093
#define ID_EXP_DOCX  1094
#define ID_EXP_XLSX  1095
#define ID_EXP_PPTX  1096
#define ID_ITAL      1097
#define ID_SUP       1098
#define ID_SUB       1099
#define ID_COLOR     1100
#define ID_FACE      1101
#define ID_SHEETADD  1102
#define ID_SHEETNEXT 1103
#define ID_NUMFMT    1104
#define ID_DIA_NEW   1110
#define ID_DIA_OPEN  1111
#define ID_STY_B     1105
#define ID_STY_H1    1106
#define ID_STY_H2    1107
#define ID_STY_H3    1108
#define ID_TOC_INS   1109
#define ID_TOC_UPD   1112
/* 3.2：审阅 */
#define ID_CMT_ADD   1113
#define ID_CMT_LST   1114
#define ID_CMT_DEL   1115
#define ID_TRACK     1116
#define ID_REV_ACC   1117
#define ID_REV_REJ   1118

#define COPYRIGHT_LINE1 L"© 2026 Quiddre (LZM). All Rights Reserved."
#define COPYRIGHT_LINE2 L"本软件为 Quiddre 生态系统的一部分，遵循开源协议，30年不闭源。"

typedef struct {
    int x, y, w, h;
    int kind;                 /* RK_BIG / RK_MINI / RK_FIELD */
    int icon;
    const wchar_t *label;
    int id;
    int tab;
} RibbonItem;
typedef struct { int x0, x1; const wchar_t *title; int tab; } RibbonGroup;

static HWND   g_main = NULL;
static HWND   g_rtf  = NULL;      /* 隐藏的 RTF 桥 */
static HFONT  g_fontUI = NULL;
static HFONT  g_fontSmall = NULL;

static QDoc    g_doc;
static QLayout g_lay;

static double g_zoomUI = 1.0;     /* 用户倍率，1.0 = 适合宽度 */
static double g_scale  = 1.0;
static int    g_scroll  = 0;
static int    g_caretOn = 1;

/* 拖列宽：tab 号 + 边界左边那一列 + 起始鼠标位置与两列原宽 */
static int    g_dragTbl = -1, g_dragCol = -1, g_dragX0 = 0;
static int    g_dragW0 = 0, g_dragTot = 0;

static HDC     g_pageDC = NULL;
static HBITMAP g_pageBmp = NULL;
static int     g_pageW = 0, g_pageH = 0;   /* 离屏位图当前的页面尺寸 */

static wchar_t g_comp[256];
static int     g_compLen = 0;

static QDoc *g_undo[64];
static int   g_nundo = 0;
static QDoc *g_redo[32];
static int   g_nredo = 0;

static RibbonItem  g_items[64];
static int         g_itemCount = 0;
static RibbonGroup g_groups[16];
static int         g_groupCount = 0;
static int         g_activeTab = TAB_HOME;
static wchar_t     g_trackLabel[24] = L"修订：关";
static int         g_hoverTab  = -1;
static int         g_hoverItem = -1;
static int         g_hoverWin  = -1;      /* 标题栏 0 最小化 1 最大化 2 关闭 */
static int         g_hoverThumb = -1;
static RECT        g_tabRects[TAB_COUNT];
static RECT        g_winRects[3];
static RECT        g_thumbRects[64];
static int         g_thumbCount = 0;

/* 右栏状态 */
static int  g_rbTab = 0;                  /* 0 段落 1 字符 2 页面 */
static int  g_hoverRb = -1;               /* 右栏里鼠标停靠项的 id */
static int  g_pageTab = 0;                /* 0 文档 1 Qref 表格 */

/* Qref 表格状态 */
static QRef    g_sheet;
static wchar_t g_sheetFile[MAX_PATH] = L"";
static int     g_sheetScroll  = 0;        /* 纵向滚动 px */
static int     g_sheetScrollX = 0;        /* 横向滚动 px */
static int     g_sheetInited  = 0;

/* 3.3：修订开关分文档与表格两套，按当前页确定读哪一套 */
static int TrackOn(void)
{
    return g_pageTab == 1 ? QRefTrack(&g_sheet) : g_doc.track;
}

/* QRSL 幻灯片状态 */
static QSl     g_deck;
static wchar_t g_deckFile[MAX_PATH] = L"";
static int     g_deckInit = 0;
static HFONT g_fontRib = NULL;
static HFONT g_fontTiny = NULL;
static HFONT g_fontDoc = NULL;

/* 图片解码缓存：run 指针做键，文档一改就整体清掉 */
typedef struct { const QRun *run; IWICBitmapSource *src; int w, h; } ImgSlot;
static ImgSlot g_img[48];
static int     g_imgn = 0;
static IWICImagingFactory *g_wic = NULL;

static wchar_t g_file[MAX_PATH] = L"";
static int     g_fontIdx = 1;
static int     g_lineIdx = 0;
static int     g_indent  = 0;

static const int FONT_PT[5] = { 9, 12, 14, 16, 18 };
static const wchar_t *FONT_NAME[5] = { L"小五", L"小四", L"四号", L"三号", L"小二" };
static const wchar_t *LINE_NAME[3] = { L"单倍", L"1.5 倍", L"双倍" };
static const wchar_t *TAB_NAME[TAB_COUNT] = { L"文件", L"开始", L"插入", L"表格", L"页面", L"视图", L"审阅" };

/* ---------- 流回调（RTF 桥） ---------- */

typedef struct { HANDLE h; } StreamCtx;

static DWORD CALLBACK OutStream(DWORD_PTR cookie, LPBYTE buf, LONG cb, LONG *pcb)
{
    StreamCtx *c = (StreamCtx *)cookie;
    DWORD written = 0;
    if (WriteFile(c->h, buf, (DWORD)cb, &written, NULL)) { *pcb = (LONG)written; return 0; }
    *pcb = 0;
    return 1;
}

static DWORD CALLBACK InStream(DWORD_PTR cookie, LPBYTE buf, LONG cb, LONG *pcb)
{
    StreamCtx *c = (StreamCtx *)cookie;
    DWORD read = 0;
    if (ReadFile(c->h, buf, (DWORD)cb, &read, NULL)) { *pcb = (LONG)read; return 0; }
    *pcb = 0;
    return 0;
}

/* ---------- 撤销 ---------- */

static void ImgCacheClear(void);   /* 定义在后面 */
static void ClearUndo(void);       /* 定义在后面 */
static void DrawTables(HDC d, int pi, int phase);   /* 定义在后面 */
static int  CurCell(int *cell);    /* 定义在后面 */
static void DoItem(int id);        /* 定义在后面 */
static void DrawSlides(HDC dc, int width, int bottom);
static void SlideMode(int on);
static void SlideNew(void);
static void SlideOpen(void);
static void SlideSave(void);
static void BakUpW(const wchar_t *path);
static BOOL ExportPdfFile(const wchar_t *path);
static BOOL QslPath(const wchar_t *path);
static void AfterEdit(void);       /* 图表窗口插文档后要走这条路 */
static int  SlHit(int mx, int my);
static int  SlWheel(int delta);
static void SlChar(wchar_t ch);
static void SlBack(void);
static void SlDelete(void);
static void SlEnter(void);
static void SlTabNext(int dir);
static void SlMoveH(int dir);
static void SlMoveV(int dir);
static void SlHomeEnd(int end);
static int  SlKey(WPARAM vk, BOOL shift, BOOL ctrl);
static unsigned char *SlReadFileBytes(const wchar_t *path, int *outLen);

static void UndoPush(void)
{
    g_nredo = 0;     /* 新的改动让重做栈作废 */
    if (g_nundo == 64)
    {
        QDocFree(g_undo[0]);
        free(g_undo[0]);
        memmove(&g_undo[0], &g_undo[1], sizeof(QDoc *) * 63);
        g_nundo--;
    }
    g_undo[g_nundo++] = QDocClone(&g_doc);
}

static void UndoPop(void)
{
    if (g_nundo == 0) return;
    QDoc *d = g_undo[--g_nundo];
    ImgCacheClear();
    if (g_nredo < 32) g_redo[g_nredo++] = QDocClone(&g_doc);
    QDocCopy(&g_doc, d);
    QDocFree(d);
    free(d);
    QDocSyncCaretFmt(&g_doc);
}

/* ---------- 几何 ---------- */

static int ViewH(void)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int h = rc.bottom - TOP_H - STATUS_H;
    return h > 0 ? h : 1;
}

/* 页面度量一律问文档：改纸型/边距后所有几何都跟着走 */
static int DocPW(void) { return g_doc.pw > 0 ? g_doc.pw : PAGE_W; }
static int DocPH(void) { return g_doc.ph > 0 ? g_doc.ph : PAGE_H; }
static int DocCW(void) { return DocPW() - g_doc.ml - g_doc.mr; }
static int DocCHt(void) { return DocPH() - g_doc.mt - g_doc.mb; }

static void UpdateScrollbar(void)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int ph = (int)(DocPH() * g_scale) + PAGE_GAP;
    int total = g_lay.n * ph + 40;
    int vh = ViewH();

    if (g_scroll > total - vh) g_scroll = total - vh;
    if (g_scroll < 0) g_scroll = 0;

    SCROLLINFO si;
    ZeroMemory(&si, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = total;
    si.nPage = vh;
    si.nPos = g_scroll;
    SetScrollInfo(g_main, SB_VERT, &si, TRUE);
}

static void PageRect(int i, RECT *r)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int pw = (int)(DocPW() * g_scale);
    int ph = (int)(DocPH() * g_scale);
    int x0 = LEFT_W, x1 = rc.right - RIGHT_W;
    if (x1 < x0 + 80) x1 = x0 + 80;
    int left = x0 + (x1 - x0 - pw) / 2;
    if (left < x0 + 4) left = x0 + 4;
    int top = TOP_H + 22 + i * (ph + PAGE_GAP) - g_scroll;

    r->left = left;
    r->top = top;
    r->right = left + pw;
    r->bottom = top + ph;
}

static void Relayout(void)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int avail = rc.right - LEFT_W - RIGHT_W - 76;
    if (avail < 120) avail = 120;
    double fit = (double)avail / DocPW();
    if (fit > 1.0) fit = 1.0;      /* 默认最多 100%，两侧留桌面底 */
    if (fit < 0.2) fit = 0.2;
    g_scale = fit * g_zoomUI;

    LayoutBuild(&g_lay, &g_doc);
    UpdateScrollbar();
}

static void ScrollToCaret(void)
{
    int page, x, y, h;
    if (!LayoutCaretRect(&g_lay, &g_doc, g_doc.pos, &page, &x, &y, &h)) return;

    int ph = (int)(DocPH() * g_scale) + PAGE_GAP;
    int top = TOP_H + 16 + page * ph + (int)(y * g_scale);   /* 与 PageRect 同一坐标系 */
    int bottom = top + (int)(h * g_scale) + 8;
    int vh = ViewH();

    if (top - g_scroll < 8) g_scroll = top - 8;
    if (bottom - g_scroll > vh - 8) g_scroll = bottom - vh + 8;
    if (g_scroll < 0) g_scroll = 0;
    UpdateScrollbar();
}

/* ---------- 绘制基础 ---------- */

static void FillBox(HDC dc, int x, int y, int w, int h, COLORREF color)
{
    RECT r = { x, y, x + w, y + h };
    HBRUSH br = CreateSolidBrush(color);
    FillRect(dc, &r, br);
    DeleteObject(br);
}

static void DrawLabel(HDC dc, HFONT font, COLORREF color, const wchar_t *text,
                      int x, int y, int w, int h, UINT flags)
{
    RECT r = { x, y, x + w, y + h };
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    HGDIOBJ old = SelectObject(dc, font);
    DrawTextW(dc, text, -1, &r, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}

/* ---------- 图片缓存 ---------- */

static void ImgCacheClear(void)
{
    for (int i = 0; i < g_imgn; i++)
        if (g_img[i].src) g_img[i].src->lpVtbl->Release(g_img[i].src);
    g_imgn = 0;
}

/* WIC 解码：PNG / JPEG / GIF / BMP / TIFF 都走这条路，解成 32bpp 预乘 BGRA */
static IWICBitmapSource *ImgDecode(const unsigned char *bytes, int len, int *ow, int *oh)
{
    if (!g_wic || !bytes || len <= 0) return NULL;

    IWICStream *stm = NULL;
    if (FAILED(g_wic->lpVtbl->CreateStream(g_wic, &stm)) || !stm) return NULL;
    if (FAILED(stm->lpVtbl->InitializeFromMemory(stm, (BYTE *)bytes, (DWORD)len)))
    { stm->lpVtbl->Release(stm); return NULL; }

    IWICBitmapDecoder *dec = NULL;
    HRESULT hr = g_wic->lpVtbl->CreateDecoderFromStream(g_wic, (IStream *)stm, NULL,
                                                        WICDecodeMetadataCacheOnDemand, &dec);
    if (FAILED(hr) || !dec) { stm->lpVtbl->Release(stm); return NULL; }

    IWICBitmapFrameDecode *frame = NULL;
    hr = dec->lpVtbl->GetFrame(dec, 0, &frame);

    IWICFormatConverter *conv = NULL;
    if (SUCCEEDED(hr) && frame)
    {
        hr = g_wic->lpVtbl->CreateFormatConverter(g_wic, &conv);
        if (SUCCEEDED(hr) && conv)
            hr = conv->lpVtbl->Initialize(conv, (IWICBitmapSource *)frame,
                                          &GUID_WICPixelFormat32bppPBGRA,
                                          WICBitmapDitherTypeNone, NULL, 0.0,
                                          WICBitmapPaletteTypeCustom);
        frame->lpVtbl->Release(frame);
    }
    dec->lpVtbl->Release(dec);
    stm->lpVtbl->Release(stm);

    if (FAILED(hr) || !conv) return NULL;

    UINT w = 0, h = 0;
    conv->lpVtbl->GetSize(conv, &w, &h);
    if (ow) *ow = (int)w;
    if (oh) *oh = (int)h;
    return (IWICBitmapSource *)conv;
}

static IWICBitmapSource *ImgGet(const QRun *r)
{
    for (int i = 0; i < g_imgn; i++)
        if (g_img[i].run == r) return g_img[i].src;

    if (!r->img || r->imglen <= 0) return NULL;
    if (g_imgn == (int)(sizeof(g_img) / sizeof(g_img[0]))) ImgCacheClear();

    int w = 0, h = 0;
    IWICBitmapSource *src = ImgDecode(r->img, r->imglen, &w, &h);
    if (!src) return NULL;

    g_img[g_imgn].run = r;
    g_img[g_imgn].src = src;
    g_img[g_imgn].w = w;
    g_img[g_imgn].h = h;
    g_imgn++;
    return src;
}

/* 把 WIC 位图缩放着画到 GDI 上（AlphaBlend 保留透明） */
static void ImgBlit(HDC dc, int x, int y, int dw, int dh, IWICBitmapSource *src, int sw, int sh)
{
    if (!src || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;

    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = sw;
    bi.bmiHeader.biHeight = -sh;          /* 负数 = 自上而下 */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!mem || !bm || !bits)
    {
        if (bm) DeleteObject(bm);
        if (mem) DeleteDC(mem);
        return;
    }

    WICRect rc = { 0, 0, sw, sh };
    if (FAILED(src->lpVtbl->CopyPixels(src, &rc, (UINT)sw * 4, (UINT)sw * sh * 4, (BYTE *)bits)))
    {
        DeleteObject(bm); DeleteDC(mem); return;
    }

    HGDIOBJ oldb = SelectObject(mem, bm);
    BLENDFUNCTION bf;
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    AlphaBlend(dc, x, y, dw, dh, mem, 0, 0, sw, sh, bf);
    SelectObject(mem, oldb);
    DeleteObject(bm);
    DeleteDC(mem);
}

/* ---------- 页眉页脚字段 ---------- */

/* 把 {P} 换成当前页、{N} 换成总页数 */
static void FmtField(const wchar_t *src, wchar_t *out, int cap, int page, int total)
{
    int o = 0;
    for (int i = 0; src[i] && o < cap - 12; i++)
    {
        if (src[i] == L'{' && (src[i + 1] == L'P' || src[i + 1] == L'p' ||
                               src[i + 1] == L'N' || src[i + 1] == L'n') && src[i + 2] == L'}')
        {
            wchar_t t[16];
            wsprintfW(t, L"%d", (src[i + 1] == L'P' || src[i + 1] == L'p') ? page : total);
            for (int k = 0; t[k] && o < cap - 2; k++) out[o++] = t[k];
            i += 2;
        }
        else out[o++] = src[i];
    }
    out[o] = 0;
}

/* ---------- 页面绘制 ---------- */

/* 正文绘制：坐标就是页面坐标（0..PW / 0..PH），屏幕、打印、导出 PDF 共用这一份 */
static void DrawPageContent(HDC d, int pi, int screen)
{
    int PW = DocPW(), PH = DocPH();
    int ML = g_doc.ml, MT = g_doc.mt, CW = DocCW();

    FillBox(d, 0, 0, PW, PH, RGB(255, 255, 255));

    /* 页边距参考线（屏幕上给个准头，打印与导出时不出） */
    if (screen)
    {
        HPEN pen = CreatePen(PS_DOT, 1, RGB(232, 233, 236));
        HGDIOBJ op = SelectObject(d, pen);
        MoveToEx(d, ML, 0, NULL);              LineTo(d, ML, PH);
        MoveToEx(d, PW - g_doc.mr, 0, NULL);   LineTo(d, PW - g_doc.mr, PH);
        MoveToEx(d, 0, MT, NULL);              LineTo(d, PW, MT);
        MoveToEx(d, 0, PH - g_doc.mb, NULL);   LineTo(d, PW, PH - g_doc.mb);
        SelectObject(d, op);
        DeleteObject(pen);
    }

    const QPage *pg = &g_lay.pages[pi];
    int selA = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
    int selB = g_doc.pos < g_doc.anchor ? g_doc.anchor : g_doc.pos;
    SetBkMode(d, TRANSPARENT);
    DrawTables(d, pi, 0);

    for (int li = 0; li < pg->n; li++)
    {
        const QLine *ln = &pg->lines[li];
        const QPara *p = &g_doc.paras[ln->par];

        int lineStart = QDocOffset(&g_doc, ln->par, ln->s);
        int lineEnd = QDocOffset(&g_doc, ln->par, ln->e);

        if (screen && selB > selA && lineEnd > selA && lineStart < selB)
        {
            int a = selA > lineStart ? selA - lineStart : 0;
            int b = selB < lineEnd ? selB - lineStart : ln->e - ln->s;
            int x0 = ln->x0 + LayoutRangeW(p, ln->s, ln->s + a);
            int x1 = ln->x0 + LayoutRangeW(p, ln->s, ln->s + b);
            FillBox(d, x0, ln->y, x1 - x0 > 0 ? x1 - x0 : 1, ln->h, RGB(206, 223, 248));
        }

        /* 项目符号 / 编号：画在段落左边，悬挂缩进由排版层给出 */
        if (ln->mk)
        {
            int ms = ln->ms > 0 ? ln->ms : 12;
            wchar_t mk[24];
            if (ln->mk == 1) { mk[0] = 0x2022; mk[1] = 0; }
            else wsprintfW(mk, L"%d.", ln->mn > 0 ? ln->mn : 1);

            int mw = 0;
            for (int k = 0; mk[k]; k++) mw += LayoutCharW(ms, 0, mk[k]);

            int fh = 0, fasc = 0;
            HFONT mf = LayoutFont(ms, 0, &fh, &fasc);
            HGDIOBJ om = SelectObject(d, mf);
            SetTextColor(d, RGB(23, 23, 23));
            TextOutW(d, ln->x0 - 8 - mw, ln->y + ln->base - fasc, mk, lstrlenW(mk));
            SelectObject(d, om);
        }

        int acc = 0;
        for (int r = 0; r < p->nrun; r++)
        {
            const QRun *rn = &p->runs[r];
            int rs = acc, re = acc + rn->len;
            acc = re;
            if (re <= ln->s) continue;
            if (rs >= ln->e) break;

            int a = ln->s > rs ? ln->s : rs;
            int b = ln->e < re ? ln->e : re;
            if (b <= a) continue;

            if (rn->kind == 1)
            {
                IWICBitmapSource *src = ImgGet(rn);
                int ix = ln->x0 + LayoutRangeW(p, ln->s, a);
                int iy = ln->y + ln->base - rn->imgH;

                if (src)
                {
                    int sw = rn->imgW, sh = rn->imgH;
                    for (int k = 0; k < g_imgn; k++)
                        if (g_img[k].run == rn) { sw = g_img[k].w; sh = g_img[k].h; break; }
                    ImgBlit(d, ix, iy, rn->imgW, rn->imgH, src, sw, sh);
                }
                else
                {
                    FillBox(d, ix, iy, rn->imgW, rn->imgH, RGB(238, 238, 238));
                    DrawLabel(d, g_fontSmall, RGB(150, 150, 150), L"图片读不出",
                              ix, iy, rn->imgW, rn->imgH, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
                continue;
            }

            int h = 0, asc = 0;
            /* 1.2：上下标按 58% 字号画，基线按原字号上下偏 */
            int eff = rn->vert ? ((rn->size * 58 + 50) / 100) : rn->size;
            HFONT f = LayoutFontEx(eff, rn->bold, rn->italic, rn->face, &h, &asc);
            int x = ln->x0 + LayoutRangeW(p, ln->s, a);
            int fullpx = rn->size * 96 / 72;
            int dy = 0;
            if (rn->vert > 0) dy = -(fullpx * 34) / 100;
            else if (rn->vert < 0) dy = (fullpx * 12) / 100;
            int y = ln->y + ln->base - asc + dy;
            int wpx = LayoutRangeW(p, a, b);

            /* 3.2：批注底衬（浅黄）+ 删除线/插入下划线 */
            int parx = (int)(p - g_doc.paras);
            for (int ci = 0; ci < g_doc.ncmt; ci++)
            {
                const QCmt *cm = &g_doc.cmts[ci];
                if (cm->par != parx || cm->len <= 0) continue;
                int cs = cm->off > a ? cm->off : a;
                int ce = (cm->off + cm->len) < b ? (cm->off + cm->len) : b;
                if (ce <= cs) continue;
                int cx = ln->x0 + LayoutRangeW(p, ln->s, cs);
                int cw = LayoutRangeW(p, cs, ce);
                FillBox(d, cx, y, cw, asc + 3, RGB(255, 244, 189));
            }

            HGDIOBJ old = SelectObject(d, f);
            if (rn->rev == 2)
                SetTextColor(d, RGB(152, 148, 144));
            else if (rn->color)
                SetTextColor(d, RGB((rn->color >> 16) & 0xFF, (rn->color >> 8) & 0xFF, rn->color & 0xFF));
            else
                SetTextColor(d, RGB(26, 26, 26));

            int hasSep = 0;
            for (int k = a; k < b; k++)
                if (rn->text[k - rs] == QCELL_CH) { hasSep = 1; break; }

            if (!hasSep) TextOutW(d, x, y, rn->text + (a - rs), b - a);
            else
            {
                int xx = x;
                for (int k = a; k < b; k++)
                {
                    wchar_t c = rn->text[k - rs];
                    if (c == QCELL_CH) continue;
                    TextOutW(d, xx, y, &c, 1);
                    xx += LayoutCharWEx(rn->size, rn->bold, rn->italic, rn->face, c);
                }
            }
            SelectObject(d, old);

            if (rn->under)
                FillBox(d, x, y + asc + 2, wpx, 1, RGB(26, 26, 26));
            if (rn->rev == 1)
                FillBox(d, x, y + asc + 2, wpx, 1, RGB(21, 138, 90));
            else if (rn->rev == 2)
                FillBox(d, x, y + asc / 2, wpx, 1, RGB(176, 60, 60));
        }
    }

    DrawTables(d, pi, 1);

    /* 页眉页脚：每页都画，字段按本页替换 */
    if (g_doc.header[0] || g_doc.footer[0])
    {
        int hh = 0, aa = 0;
        HFONT hf = LayoutFont(9, 0, &hh, &aa);
        HGDIOBJ of = SelectObject(d, hf);
        SetTextColor(d, RGB(112, 112, 112));

        if (g_doc.header[0])
        {
            wchar_t hb[300];
            FmtField(g_doc.header, hb, 300, pi + 1, g_lay.n);
            int hy = MT / 2 - hh / 2;
            RECT hr = { ML, hy, PW - g_doc.mr, hy + hh };
            DrawTextW(d, hb, -1, &hr, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            FillBox(d, ML, hy + hh + 4, CW, 1, RGB(200, 201, 205));
        }
        if (g_doc.footer[0])
        {
            wchar_t fb[300];
            FmtField(g_doc.footer, fb, 300, pi + 1, g_lay.n);
            int fy = PH - g_doc.mb / 2 - hh + 4;
            FillBox(d, ML, fy - 6, CW, 1, RGB(200, 201, 205));
            RECT fr = { ML, fy, PW - g_doc.mr, fy + hh + 4 };
            DrawTextW(d, fb, -1, &fr, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
        SelectObject(d, of);
    }
}

/* 屏幕绘制：先按页面原尺寸画进离屏位图，再整体缩放贴到窗口 */
static void DrawPageTo(HDC dest, int pi, RECT pr)
{
    int PW = DocPW(), PH = DocPH();

    if (!g_pageDC || g_pageW != PW || g_pageH != PH)
    {
        if (g_pageBmp) DeleteObject(g_pageBmp);
        if (g_pageDC) DeleteDC(g_pageDC);
        g_pageDC = CreateCompatibleDC(dest);
        g_pageBmp = CreateCompatibleBitmap(dest, PW, PH);
        SelectObject(g_pageDC, g_pageBmp);
        g_pageW = PW;
        g_pageH = PH;
    }

    DrawPageContent(g_pageDC, pi, 1);

    SetStretchBltMode(dest, HALFTONE);
    SetBrushOrgEx(dest, 0, 0, NULL);
    StretchBlt(dest, pr.left, pr.top, pr.right - pr.left, pr.bottom - pr.top,
               g_pageDC, 0, 0, PW, PH, SRCCOPY);
}

/* 表格：phase 0 画底色（表头格浅灰），phase 1 画每格自己的四边框线 */
static void DrawTables(HDC d, int pi, int phase)
{
    for (int i = 0; i < g_lay.nfrag; i++)
    {
        const QTableFrag *f = &g_lay.frags[i];
        if (f->page != pi) continue;

        if (phase == 0)
        {
            for (int b = 0; b < f->nbox; b++)
            {
                const QCellBox *bx = &f->box[b];
                if (!bx->fill) continue;
                FillBox(d, bx->x, bx->y, bx->w, bx->h, RGB(246, 247, 250));
            }
            continue;
        }

        HPEN pen = CreatePen(PS_SOLID, 1, RGB(150, 153, 160));
        HGDIOBJ op = SelectObject(d, pen);
        for (int b = 0; b < f->nbox; b++)
        {
            const QCellBox *bx = &f->box[b];
            int x0 = bx->x, y0 = bx->y, x1 = bx->x + bx->w, y1 = bx->y + bx->h;
            if (bx->bd & 1) { MoveToEx(d, x0, y0, NULL);     LineTo(d, x1, y0); }
            if (bx->bd & 8) { MoveToEx(d, x0, y0, NULL);     LineTo(d, x0, y1); }
            if (bx->bd & 2) { MoveToEx(d, x1 - 1, y0, NULL); LineTo(d, x1 - 1, y1); }
            if (bx->bd & 4) { MoveToEx(d, x0, y1 - 1, NULL); LineTo(d, x1, y1 - 1); }
        }
        SelectObject(d, op);
        DeleteObject(pen);
    }
}

static void DrawCaret(HDC dc)
{
    if (!g_caretOn) return;
    int page, x, y, h;
    if (!LayoutCaretRect(&g_lay, &g_doc, g_doc.pos, &page, &x, &y, &h)) return;

    RECT pr;
    PageRect(page, &pr);
    RECT rc;
    GetClientRect(g_main, &rc);
    if (pr.bottom < TOP_H || pr.top > rc.bottom - STATUS_H) return;

    int cx = pr.left + (int)(x * g_scale);
    int cy = pr.top + (int)(y * g_scale);
    int ch = (int)(h * g_scale * 0.82);
    if (ch < 8) ch = 8;
    if (cx < pr.left) cx = pr.left;
    if (cx > pr.right - 1) cx = pr.right - 1;
    FillBox(dc, cx, cy + 1, 2, ch, RGB(20, 20, 20));

    if (g_compLen > 0)
    {
        HFONT f = g_fontUI;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(20, 20, 20));
        HGDIOBJ old = SelectObject(dc, f);
        TextOutW(dc, cx + 3, cy - 2, g_comp, g_compLen);
        SelectObject(dc, old);
    }
}

/* ---------- 版面配色（与 1.0 设计稿一致） ---------- */

#define C_PAPER   RGB(244,241,234)
#define C_SHEET   RGB(252,250,245)
#define C_INK     RGB(27,34,44)
#define C_INK2    RGB(74,83,97)
#define C_INK3    RGB(138,144,153)
#define C_LINE    RGB(220,213,198)
#define C_LINE_S  RGB(233,227,214)
#define C_BLUE    RGB(30,58,107)
#define C_WASH    RGB(232,237,246)
#define C_WHITE   RGB(255,255,255)

static void Frame(HDC dc, RECT r, COLORREF c)
{
    HPEN pen = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ op = SelectObject(dc, pen);
    HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Rectangle(dc, r.left, r.top, r.right, r.bottom);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(pen);
}

static void RoundFill(HDC dc, int x, int y, int w, int h, int rad, COLORREF fill, COLORREF border)
{
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ op = SelectObject(dc, pen);
    HBRUSH br = CreateSolidBrush(fill);
    HGDIOBJ ob = SelectObject(dc, br);
    RoundRect(dc, x, y, x + w, y + h, rad, rad);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

static void DotFill(HDC dc, int cx, int cy, int r, COLORREF c)
{
    HBRUSH br = CreateSolidBrush(c);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, cx - r, cy - r, cx + r + 1, cy + r + 1);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(br);
}

/* ---------- 图标：全部用直线/圆/矩形画，24 格坐标 ---------- */

static void DrawIco(HDC dc, int id, int x, int y, int s, COLORREF c)
{
    if (id == IC_NONE) return;
    int w2 = s / 2;
#define SX(v) (x + ((v) * s) / 24)
#define SY(v) (y + ((v) * s) / 24)
#define LINE(a,b,cc,d) do{ MoveToEx(dc, SX(a), SY(b), NULL); LineTo(dc, SX(cc), SY(d)); }while(0)

    HPEN pen = CreatePen(PS_SOLID, s >= 20 ? 2 : 1, c);
    HGDIOBJ op = SelectObject(dc, pen);
    HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));

    switch (id)
    {
    case IC_NEW:
        Rectangle(dc, SX(5), SY(3), SX(19), SY(21));
        LINE(13,3,19,9); LINE(13,3,13,9); LINE(13,9,19,9);
        LINE(8,13,16,13); LINE(8,16,16,16);
        break;
    case IC_OPEN:
        LINE(3,20,3,7); LINE(3,7,10,7); LINE(10,7,12,10); LINE(12,10,21,10);
        LINE(21,10,21,20); LINE(21,20,3,20);
        LINE(6,13,18,13);
        break;
    case IC_SAVE:
        Rectangle(dc, SX(4), SY(4), SX(20), SY(20));
        Rectangle(dc, SX(8), SY(4), SX(16), SY(9));
        Rectangle(dc, SX(7), SY(13), SX(17), SY(20));
        break;
    case IC_PDF:
        LINE(13,3,19,9); LINE(13,3,13,9); LINE(13,9,19,9);
        LINE(18,9,18,20); LINE(18,20,6,20); LINE(6,20,6,3); LINE(6,3,13,3);
        LINE(9,15,15,15); LINE(12,12,12,18);
        break;
    case IC_PRINT:
        Rectangle(dc, SX(7), SY(3), SX(17), SY(9));
        Rectangle(dc, SX(3), SY(9), SX(21), SY(16));
        Rectangle(dc, SX(7), SY(14), SX(17), SY(21));
        break;
    case IC_EXPORT:
        Rectangle(dc, SX(4), SY(13), SX(20), SY(20));
        LINE(12,3,12,13); LINE(8,7,12,3); LINE(16,7,12,3);
        break;
    case IC_IMPORT:
        Rectangle(dc, SX(4), SY(13), SX(20), SY(20));
        LINE(12,3,12,13); LINE(8,9,12,13); LINE(16,9,12,13);
        break;
    case IC_BOLD:
        LINE(8,5,14,5); LINE(14,5,16,7); LINE(16,7,16,9); LINE(16,9,14,11);
        LINE(8,5,8,19); LINE(8,11,15,11); LINE(15,11,17,13); LINE(17,13,17,17);
        LINE(17,17,15,19); LINE(15,19,8,19);
        break;
    case IC_UNDER:
        LINE(7,4,7,13); LINE(7,13,9,17); LINE(9,17,15,17); LINE(15,17,17,13);
        LINE(17,13,17,4); LINE(5,21,19,21);
        break;
    case IC_AL:
        LINE(4,5,20,5); LINE(4,9,14,9); LINE(4,13,20,13); LINE(4,17,14,17);
        break;
    case IC_AC:
        LINE(4,5,20,5); LINE(7,9,17,9); LINE(4,13,20,13); LINE(7,17,17,17);
        break;
    case IC_AR:
        LINE(4,5,20,5); LINE(10,9,20,9); LINE(4,13,20,13); LINE(10,17,20,17);
        break;
    case IC_LIST:
        DotFill(dc, SX(5), SY(6), 1, c);
        DotFill(dc, SX(5), SY(12), 1, c);
        DotFill(dc, SX(5), SY(18), 1, c);
        LINE(9,6,20,6); LINE(9,12,20,12); LINE(9,18,20,18);
        break;
    case IC_NUM: {
        LINE(10,6,21,6); LINE(10,12,21,12); LINE(10,18,21,18);
        HPEN thin = CreatePen(PS_SOLID, 1, c);
        HGDIOBJ ot = SelectObject(dc, thin);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, c);
        HGDIOBJ of = SelectObject(dc, g_fontTiny);
        TextOutW(dc, SX(3), SY(2), L"1", 1);
        TextOutW(dc, SX(3), SY(13), L"2", 1);
        SelectObject(dc, of);
        SelectObject(dc, ot);
        DeleteObject(thin);
        break; }
    case IC_ITAL:
        LINE(8,5,16,5); LINE(8,19,16,19); LINE(13,5,11,19);
        break;
    case IC_SUP: {
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, c);
        HGDIOBJ of = SelectObject(dc, g_fontTiny);
        TextOutW(dc, SX(2), SY(9), L"x", 1);
        TextOutW(dc, SX(13), SY(1), L"2", 1);
        SelectObject(dc, of);
        break; }
    case IC_SUB: {
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, c);
        HGDIOBJ of = SelectObject(dc, g_fontTiny);
        TextOutW(dc, SX(2), SY(6), L"x", 1);
        TextOutW(dc, SX(13), SY(14), L"2", 1);
        SelectObject(dc, of);
        break; }
    case IC_COLOR: {
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, c);
        HGDIOBJ of = SelectObject(dc, g_fontUI);
        TextOutW(dc, SX(6), SY(1), L"A", 1);
        SelectObject(dc, of);
        HBRUSH b1 = CreateSolidBrush(RGB(192,0,0));
        HBRUSH b2 = CreateSolidBrush(RGB(0,112,192));
        HBRUSH b3 = CreateSolidBrush(RGB(0,122,51));
        RECT r1 = { SX(3), SY(18), SX(9), SY(21) };
        RECT r2 = { SX(9), SY(18), SX(15), SY(21) };
        RECT r3 = { SX(15), SY(18), SX(21), SY(21) };
        FillRect(dc, &r1, b1); FillRect(dc, &r2, b2); FillRect(dc, &r3, b3);
        DeleteObject(b1); DeleteObject(b2); DeleteObject(b3);
        break; }
    case IC_FACE: {
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, c);
        HGDIOBJ of = SelectObject(dc, g_fontDoc);
        TextOutW(dc, SX(7), SY(1), L"A", 1);
        SelectObject(dc, of);
        LINE(4,21,20,21);
        break; }
    case IC_SHEETADD:
        Rectangle(dc, SX(3), SY(5), SX(15), SY(19));
        Rectangle(dc, SX(8), SY(2), SX(20), SY(14));
        LINE(15,18,21,18); LINE(18,15,18,21);
        break;
    case IC_SHEETNEXT:
        Rectangle(dc, SX(2), SY(6), SX(13), SY(20));
        Rectangle(dc, SX(9), SY(3), SX(21), SY(16));
        LINE(12,16,19,16); LINE(16,13,19,16); LINE(16,19,19,16);
        break;
    case IC_NUMFMT: {
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, c);
        HGDIOBJ of = SelectObject(dc, g_fontTiny);
        TextOutW(dc, SX(2), SY(8), L"0.0", 3);
        SelectObject(dc, of);
        break; }
    case IC_SPACE:
        LINE(4,4,20,4); LINE(4,20,20,20);
        LINE(12,7,12,17); LINE(9,10,12,7); LINE(15,10,12,7);
        LINE(9,14,12,17); LINE(15,14,12,17);
        break;
    case IC_INDENT:
        LINE(4,5,20,5); LINE(9,10,20,10); LINE(9,14,20,14); LINE(4,19,20,19);
        LINE(4,9,7,12); LINE(7,12,4,15);
        break;
    case IC_LINE:
        LINE(4,5,20,5); LINE(4,9,20,9); LINE(4,15,20,15); LINE(4,19,20,19);
        LINE(12,11,12,13);
        break;
    case IC_UNDO:
        {
        LINE(5,11,12,11); LINE(12,11,15,13); LINE(15,13,15,16); LINE(15,16,12,18);
        LINE(12,18,8,18); LINE(5,11,9,7);
        break; }
    case IC_REDO:
        LINE(19,11,12,11); LINE(12,11,9,13); LINE(9,13,9,16); LINE(9,16,12,18);
        LINE(12,18,16,18); LINE(19,11,15,7);
        break;
    case IC_FIND:
        Ellipse(dc, SX(4), SY(4), SX(16), SY(16));
        LINE(15,15,21,21);
        break;
    case IC_REPL:
        LINE(3,8,15,8); LINE(12,5,15,8); LINE(12,11,15,8);
        LINE(21,16,9,16); LINE(12,13,9,16); LINE(12,19,9,16);
        break;
    case IC_COPY:
        Rectangle(dc, SX(4), SY(4), SX(14), SY(14));
        Rectangle(dc, SX(9), SY(9), SX(20), SY(20));
        break;
    case IC_CUT:
        LINE(6,4,15,16); LINE(18,4,9,16);
        DotFill(dc, SX(8), SY(18), 2, c);
        DotFill(dc, SX(16), SY(18), 2, c);
        break;
    case IC_PASTE:
        Rectangle(dc, SX(5), SY(5), SX(19), SY(21));
        Rectangle(dc, SX(9), SY(3), SX(15), SY(7));
        LINE(8,11,16,11); LINE(8,15,16,15);
        break;
    case IC_TABLE:
        Rectangle(dc, SX(3), SY(5), SX(21), SY(19));
        LINE(3,10,21,10); LINE(3,14,21,14);
        LINE(9,10,9,19); LINE(15,10,15,19);
        break;
    case IC_IMAGE:
        Rectangle(dc, SX(3), SY(5), SX(21), SY(19));
        DotFill(dc, SX(8), SY(10), 1, c);
        LINE(4,17,10,12); LINE(10,12,14,16); LINE(14,16,17,13); LINE(17,13,21,17);
        break;
    case IC_HEADER:
        Rectangle(dc, SX(3), SY(4), SX(21), SY(20));
        LINE(3,10,21,10); LINE(7,7,17,7);
        break;
    case IC_FOOTER:
        Rectangle(dc, SX(3), SY(4), SX(21), SY(20));
        LINE(3,14,21,14); LINE(7,17,17,17);
        break;
    case IC_MERGE_R:
        Rectangle(dc, SX(3), SY(6), SX(21), SY(18));
        LINE(12,6,12,18);
        LINE(6,12,11,12); LINE(8,10,6,12); LINE(8,14,6,12);
        break;
    case IC_MERGE_D:
        Rectangle(dc, SX(4), SY(4), SX(20), SY(20));
        LINE(4,12,20,12);
        LINE(12,7,12,11); LINE(10,9,12,7); LINE(14,9,12,7);
        break;
    case IC_BORDER:
        Rectangle(dc, SX(3), SY(5), SX(21), SY(19));
        LINE(12,5,12,19); LINE(3,12,21,12);
        break;
    case IC_SORTA:
        LINE(4,6,13,6); LINE(4,11,10,11); LINE(4,16,7,16);
        LINE(17,16,17,7); LINE(14,10,17,7); LINE(20,10,17,7);
        break;
    case IC_SORTD:
        LINE(4,6,13,6); LINE(4,11,10,11); LINE(4,16,7,16);
        LINE(17,7,17,16); LINE(14,13,17,16); LINE(20,13,17,16);
        break;
    case IC_FILTER:
        LINE(4,6,20,6); LINE(4,7,11,13); LINE(20,7,13,13); LINE(12,13,12,19);
        break;
    case IC_FREEZE:
        Rectangle(dc, SX(3), SY(4), SX(21), SY(20));
        LINE(3,10,21,10); LINE(10,4,10,20);
        break;
    case IC_CHART:
        Rectangle(dc, SX(4), SY(13), SX(8), SY(20));
        Rectangle(dc, SX(10), SY(8), SX(14), SY(20));
        Rectangle(dc, SX(16), SY(11), SX(20), SY(20));
        break;
    case IC_STY_B:
        LINE(4,7,20,7); LINE(4,11,20,11); LINE(4,15,16,15);
        break;
    case IC_STY_H1:
        LINE(4,4,20,4); LINE(4,6,20,6);
        LINE(4,10,20,10); LINE(4,14,14,14); LINE(4,18,14,18);
        break;
    case IC_STY_H2:
        LINE(6,4,18,4); LINE(6,6,18,6);
        LINE(6,10,18,10); LINE(6,14,13,14); LINE(6,18,13,18);
        break;
    case IC_STY_H3:
        LINE(8,4,16,4); LINE(8,6,16,6);
        LINE(8,10,16,10); LINE(8,14,12,14); LINE(8,18,12,18);
        break;
    case IC_TOC:
        LINE(4,6,12,6); LINE(15,6,16,6); LINE(18,6,19,6);
        LINE(4,10,13,10); LINE(15,10,16,10); LINE(18,10,19,10);
        LINE(4,14,11,14); LINE(15,14,16,14); LINE(18,14,19,14);
        LINE(4,18,13,18); LINE(15,18,16,18); LINE(18,18,19,18);
        break;
    case IC_CMT:
        Rectangle(dc, SX(4), SY(5), SX(18), SY(17));
        LINE(6,7,6,15); LINE(8,9,16,9); LINE(8,12,16,12);
        break;
    case IC_CMT_LST:
        LINE(4,5,14,5); LINE(4,9,14,9); LINE(4,13,14,13);
        LINE(17,5,18,5); LINE(17,9,18,9); LINE(17,13,18,13);
        break;
    case IC_CMT_DEL:
        Rectangle(dc, SX(4), SY(5), SX(17), SY(17));
        LINE(8,8,14,14); LINE(14,8,8,14);
        break;
    case IC_TRACK:
        LINE(5,17,15,7); LINE(15,7,18,10); LINE(8,20,4,20);
        break;
    case IC_REV_ACC:
        LINE(5,11,9,16); LINE(9,16,19,5);
        break;
    case IC_REV_REJ:
        LINE(6,6,18,18); LINE(18,6,6,18);
        break;
    case IC_HDR:        Rectangle(dc, SX(3), SY(5), SX(21), SY(19));
        {
        int i; HPEN bp = CreatePen(PS_SOLID, (SY(9) - SY(5)) > 0 ? (SY(9) - SY(5)) : 1, RGB(232,237,246));
        HGDIOBJ obp = SelectObject(dc, bp);
        LINE(4,7,20,7);
        SelectObject(dc, obp); DeleteObject(bp);
        (void)i; }
        LINE(3,9,21,9);
        break;
    case IC_PAGE:
        Rectangle(dc, SX(5), SY(3), SX(19), SY(21));
        LINE(8,7,16,7); LINE(8,11,16,11); LINE(8,15,13,15);
        break;
    case IC_ZIN:
        Ellipse(dc, SX(3), SY(3), SX(17), SY(17));
        LINE(10,6,10,14); LINE(6,10,14,10);
        LINE(16,16,21,21);
        break;
    case IC_ZOUT:
        Ellipse(dc, SX(3), SY(3), SX(17), SY(17));
        LINE(6,10,14,10);
        LINE(16,16,21,21);
        break;
    case IC_HELP:
        Ellipse(dc, SX(3), SY(3), SX(21), SY(21));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, c);
        {
        HGDIOBJ of = SelectObject(dc, g_fontRib);
        TextOutW(dc, SX(9), SY(6), L"?", 1);
        SelectObject(dc, of);
        }
        break;
    case IC_PAPER:
        Rectangle(dc, SX(5), SY(3), SX(19), SY(21));
        LINE(8,3,8,21); LINE(16,3,16,21);
        break;
    case IC_MARGIN:
        Rectangle(dc, SX(3), SY(3), SX(21), SY(21));
        Rectangle(dc, SX(7), SY(7), SX(17), SY(17));
        break;
    case IC_DOC:
        LINE(6,3,14,3); LINE(14,3,19,8); LINE(19,8,19,21); LINE(19,21,6,21); LINE(6,21,6,3);
        LINE(9,12,16,12); LINE(9,16,14,16);
        break;
    case IC_QREF:
        Rectangle(dc, SX(3), SY(5), SX(21), SY(19));
        LINE(3,10,21,10); LINE(3,14,21,14);
        LINE(9,10,9,19); LINE(15,10,15,19);
        LINE(4,7,20,7);
        break;
    case IC_SIZE_UP:
    case IC_SIZE_DN:
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, c);
        {
        HGDIOBJ of = SelectObject(dc, g_fontRib);
        TextOutW(dc, SX(2), SY(4), L"A", 1);
        SelectObject(dc, of);
        }
        if (id == IC_SIZE_UP) { LINE(19,12,19,20); LINE(16,16,19,12); LINE(22,16,19,12); }
        else                  { LINE(19,12,19,20); LINE(16,16,19,20); LINE(22,16,19,20); }
        break;
    default: break;
    }

    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(pen);
#undef SX
#undef SY
#undef LINE
}

/* ---------- 功能区排版 ---------- */

typedef struct { int icon; const wchar_t *label; int id; } MDef;

static void RibAdd(int tab, int kind, int x, int y, int w, int h,
                   int icon, const wchar_t *label, int id)
{
    if (g_itemCount >= (int)(sizeof(g_items) / sizeof(g_items[0]))) return;
    RibbonItem *it = &g_items[g_itemCount++];
    it->x = x; it->y = y; it->w = w; it->h = h;
    it->kind = kind; it->icon = icon; it->label = label; it->id = id; it->tab = tab;
}

static void RibBig(int tab, int *x, int y, int icon, const wchar_t *label, int id)
{
    RibAdd(tab, RK_BIG, *x, y, 58, 68, icon, label, id);
    *x += 62;
}

static void RibField(int tab, int x, int y, int w, const wchar_t *text, int id)
{
    RibAdd(tab, RK_FIELD, x, y, w, 26, IC_NONE, text, id);
}

static void RibStack(int tab, int x, int yb, int w, int n, const MDef *d)
{
    for (int i = 0; i < n; i++)
        RibAdd(tab, RK_MINI, x, yb + i * 25, w, 23, d[i].icon, d[i].label, d[i].id);
}

static void RibGroup(int tab, int x0, int x1, const wchar_t *title)
{
    if (g_groupCount >= (int)(sizeof(g_groups) / sizeof(g_groups[0]))) return;
    RibbonGroup *g = &g_groups[g_groupCount++];
    g->x0 = x0; g->x1 = x1; g->title = title; g->tab = tab;
}

static int g_paper = 0;      /* 0 A4 1 Letter，跟文档同步 */
static int g_mrgIdx = 0;     /* 0 常规 1 窄 2 宽 */

static const int MRG_VAL[3][4] = { {96,96,96,96}, {48,48,48,48}, {72,80,72,80} };
static const wchar_t *MRG_NAME[3] = { L"常规 96 · 96", L"窄 48 · 48", L"宽 72 · 80" };

static BOOL TabEnabled(int i)
{
    if (g_pageTab == 1) return (i == TAB_FILE || i == TAB_TBL || i == TAB_VIEW || i == TAB_REVIEW);
    if (g_pageTab == 2) return (i == TAB_FILE || i == TAB_TBL || i == TAB_VIEW);
    return TRUE;
}

static void LayoutRibbon(void)
{
    int x, s;
    int yb = TITLE_H + TABS_H + 8;      /* 内容顶 */
    int yf = yb + 32;                    /* 字段下面那排 */
    int sh = (g_pageTab == 1);
    int sl = (g_pageTab == 2);

    g_itemCount = 0;
    g_groupCount = 0;

    /* ---------------- 文件 ---------------- */
    x = 12; s = x;
    if (!sh && !sl)
    {
        RibBig(TAB_FILE, &x, yb, IC_NEW,  L"新建", ID_NEW);
        RibBig(TAB_FILE, &x, yb, IC_OPEN, L"打开", ID_OPEN);
        RibBig(TAB_FILE, &x, yb, IC_SAVE, L"保存", ID_SAVE);
        RibGroup(TAB_FILE, s, x - 6, L"文件");

        x += 8; s = x;
        RibStack(TAB_FILE, x, yb, 150, 3, (const MDef[]){
            { IC_IMPORT, L"打开 DOCX 可编辑", ID_DOCX },
            { IC_DOC,    L"导出 DOCX", ID_EXP_DOCX },
            { IC_SAVE,   L"导出 QROF", ID_EXP_QROF } });
        x += 156;
        RibStack(TAB_FILE, x, yb, 96, 2, (const MDef[]){
            { IC_EXPORT, L"导出 RTF", ID_EXP_RTF },
            { IC_EXPORT, L"导出 TXT", ID_TXT } });
        x += 102;
        RibGroup(TAB_FILE, s, x - 6, L"格式");

        x += 8; s = x;
        RibBig(TAB_FILE, &x, yb, IC_PDF,   L"导出 PDF", ID_PDF);
        RibBig(TAB_FILE, &x, yb, IC_PRINT, L"打印",     ID_PRINT);
        RibGroup(TAB_FILE, s, x - 6, L"输出");

        /* 2.4：图表（QRDM）单独一个窗口，不占文档页签 */
        x += 8; s = x;
        RibBig(TAB_FILE, &x, yb, IC_QREF, L"新建图表", ID_DIA_NEW);
        RibBig(TAB_FILE, &x, yb, IC_OPEN, L"打开图表", ID_DIA_OPEN);
        RibGroup(TAB_FILE, s, x - 6, L"图表");
    }
    else if (sh)
    {
        RibBig(TAB_FILE, &x, yb, IC_NEW,  L"新建表格", ID_SH_NEW);
        RibBig(TAB_FILE, &x, yb, IC_OPEN, L"打开",     ID_OPEN);
        RibBig(TAB_FILE, &x, yb, IC_SAVE, L"保存",     ID_SAVE);
        RibGroup(TAB_FILE, s, x - 6, L"Qref 文件");

        x += 8; s = x;
        RibStack(TAB_FILE, x, yb, 128, 3, (const MDef[]){
            { IC_EXPORT, L"导出 XLSX",      ID_EXP_XLSX },
            { IC_EXPORT, L"导出 TSV / TXT", ID_SH_TXT },
            { IC_QREF,   L"回文档",          ID_SH_BACK } });
        x += 134;
        RibGroup(TAB_FILE, s, x - 6, L"输出");
    }
    else if (sl)
    {
        RibBig(TAB_FILE, &x, yb, IC_NEW,  L"新建幻灯片", ID_SL_NEW);
        RibBig(TAB_FILE, &x, yb, IC_OPEN, L"打开",       ID_OPEN);
        RibBig(TAB_FILE, &x, yb, IC_SAVE, L"保存",       ID_SAVE);
        RibGroup(TAB_FILE, s, x - 6, L"QRSL 文件");

        x += 8; s = x;
        RibStack(TAB_FILE, x, yb, 128, 3, (const MDef[]){
            { IC_EXPORT, L"导出 PPTX", ID_EXP_PPTX },
            { IC_PAGE,   L"加一页",    ID_SL_ADD },
            { IC_QREF,   L"回文档",    ID_SL_BACK } });
        x += 134;
        RibGroup(TAB_FILE, s, x - 6, L"页面");
    }

    if (!sh && !sl)
    {
        /* ---------------- 开始 ---------------- */
        x = 12; s = x;
        RibField(TAB_HOME, x, yb, 84, L"小四 12pt", ID_SIZE);
        RibStack(TAB_HOME, x, yf, 84, 2, (const MDef[]){
            { IC_BOLD,  L"加粗", ID_BOLD },
            { IC_UNDER, L"下划线", ID_UNDER } });
        x += 90;
        RibGroup(TAB_HOME, s, x - 6, L"字体");
        x += 8; s = x;
        RibBig(TAB_HOME, &x, yb, IC_ITAL, L"斜体", ID_ITAL);
        RibStack(TAB_HOME, x, yb, 96, 2, (const MDef[]){
            { IC_SUP, L"上标", ID_SUP },
            { IC_SUB, L"下标", ID_SUB } });
        x += 102;
        RibGroup(TAB_HOME, s, x - 6, L"字符效果");

        x += 8; s = x;
        RibBig(TAB_HOME, &x, yb, IC_COLOR, L"字色", ID_COLOR);
        RibBig(TAB_HOME, &x, yb, IC_FACE,  L"字体", ID_FACE);
        RibGroup(TAB_HOME, s, x - 6, L"字体与颜色");
        x += 8; s = x;
        RibBig(TAB_HOME, &x, yb, IC_AL, L"左对齐", ID_LEFT);
        RibBig(TAB_HOME, &x, yb, IC_AC, L"居中",   ID_CENTER);
        RibBig(TAB_HOME, &x, yb, IC_AR, L"右对齐", ID_RIGHT);
        RibGroup(TAB_HOME, s, x - 6, L"段落对齐");

        x += 8; s = x;
        RibStack(TAB_HOME, x, yb, 96, 4, (const MDef[]){
            { IC_STY_B,  L"正文",      ID_STY_B },
            { IC_STY_H1, L"标题 1",    ID_STY_H1 },
            { IC_STY_H2, L"标题 2",    ID_STY_H2 },
            { IC_STY_H3, L"标题 3",    ID_STY_H3 } });
        x += 102;
        RibGroup(TAB_HOME, s, x - 6, L"样式");

        x += 8; s = x;
        RibStack(TAB_HOME, x, yb, 90, 2, (const MDef[]){
            { IC_LIST, L"项目符号", ID_LIST },
            { IC_NUM,  L"编号",     ID_NUM } });
        x += 96;
        RibStack(TAB_HOME, x, yb, 96, 3, (const MDef[]){
            { IC_SPACE,  L"段距", ID_SPACE },
            { IC_LINE,   L"行距", ID_LINE },
            { IC_INDENT, L"首行缩进", ID_INDENT } });
        x += 102;
        RibGroup(TAB_HOME, s, x - 6, L"列表与间距");

        x += 8; s = x;
        RibBig(TAB_HOME, &x, yb, IC_UNDO, L"撤销",     ID_UNDO);
        RibBig(TAB_HOME, &x, yb, IC_REDO, L"重做",     ID_REDO);
        RibBig(TAB_HOME, &x, yb, IC_FIND, L"查找替换", ID_FIND);
        RibGroup(TAB_HOME, s, x - 6, L"编辑");

        x += 8; s = x;
        RibStack(TAB_HOME, x, yb, 96, 3, (const MDef[]){
            { IC_COPY,  L"复制", ID_COPY },
            { IC_CUT,   L"剪切", ID_CUT },
            { IC_PASTE, L"粘贴", ID_PASTE } });
        x += 102;
        RibGroup(TAB_HOME, s, x - 6, L"剪贴板");

        /* ---------------- 插入 ---------------- */
        x = 12; s = x;
        RibBig(TAB_INS, &x, yb, IC_TABLE, L"表格", ID_TBL);
        RibBig(TAB_INS, &x, yb, IC_IMAGE, L"图片", ID_IMG);
        RibGroup(TAB_INS, s, x - 6, L"对象");

        x += 8; s = x;
        RibBig(TAB_INS, &x, yb, IC_HEADER, L"页眉", ID_HDR);
        RibBig(TAB_INS, &x, yb, IC_FOOTER, L"页脚", ID_FTR);
        RibGroup(TAB_INS, s, x - 6, L"页眉与页脚");

        x += 8; s = x;
        RibStack(TAB_INS, x, yb, 100, 2, (const MDef[]){
            { IC_TOC, L"插入目录", ID_TOC_INS },
            { IC_TOC, L"更新目录", ID_TOC_UPD } });
        x += 106;
        RibGroup(TAB_INS, s, x - 6, L"目录");

        /* ---------------- 审阅 ---------------- */
        x = 12; s = x;
        RibBig(TAB_REVIEW, &x, yb, IC_CMT,     L"插入批注", ID_CMT_ADD);
        RibBig(TAB_REVIEW, &x, yb, IC_CMT_LST, L"批注列表", ID_CMT_LST);
        RibBig(TAB_REVIEW, &x, yb, IC_CMT_DEL, L"删除批注", ID_CMT_DEL);
        RibGroup(TAB_REVIEW, s, x - 6, L"批注");

        x += 8; s = x;
        swprintf(g_trackLabel, 24, L"修订：%s", TrackOn() ? L"开" : L"关");
        RibBig(TAB_REVIEW, &x, yb, IC_TRACK, g_trackLabel, ID_TRACK);
        RibGroup(TAB_REVIEW, s, x - 6, L"修订模式");

        x += 8; s = x;
        RibStack(TAB_REVIEW, x, yb, 100, 2, (const MDef[]){
            { IC_REV_ACC, L"接受全部", ID_REV_ACC },
            { IC_REV_REJ, L"拒绝全部", ID_REV_REJ } });
        x += 106;
        RibGroup(TAB_REVIEW, s, x - 6, L"修订处理");
    }

    /* ---------------- 表格 ---------------- */
    x = 12; s = x;
    if (!sh && !sl)
    {
        RibBig(TAB_TBL, &x, yb, IC_MERGE_R, L"合并右", ID_MRGR);
        RibBig(TAB_TBL, &x, yb, IC_MERGE_D, L"合并下", ID_MRGD);
        RibBig(TAB_TBL, &x, yb, IC_BORDER,  L"边框",   ID_BORD);
        RibBig(TAB_TBL, &x, yb, IC_HDR,     L"表头跨页", ID_TBHR);
        RibGroup(TAB_TBL, s, x - 6, L"结构");

        x += 8; s = x;
        RibStack(TAB_TBL, x, yb, 96, 2, (const MDef[]){
            { IC_BORDER, L"四边全开", ID_BORD_ON },
            { IC_BORDER, L"四边全关", ID_BORD_OFF } });
        x += 102;
        RibGroup(TAB_TBL, s, x - 6, L"边框");
    }
    else if (sh)
    {
        RibBig(TAB_TBL, &x, yb, IC_TABLE,   L"加一行", ID_SH_ADDR);
        RibBig(TAB_TBL, &x, yb, IC_TABLE,   L"加一列", ID_SH_ADDC);
        RibBig(TAB_TBL, &x, yb, IC_MERGE_D, L"删本行", ID_SH_DELR);
        RibBig(TAB_TBL, &x, yb, IC_BORDER,  L"删本列", ID_SH_DELC);
        RibGroup(TAB_TBL, s, x - 6, L"行列");

        x += 8; s = x;
        RibStack(TAB_TBL, x, yb, 108, 2, (const MDef[]){
            { IC_NEW,    L"清空表格", ID_SH_CLR },
            { IC_EXPORT, L"导出 TXT", ID_SH_TXT } });
        x += 114;
        RibGroup(TAB_TBL, s, x - 6, L"整表");

        x += 8; s = x;
        RibBig(TAB_TBL, &x, yb, IC_IMAGE, L"插入图片", ID_SH_IMG);
        RibBig(TAB_TBL, &x, yb, IC_BORDER, L"删图片",  ID_SH_DELIMG);
        RibGroup(TAB_TBL, s, x - 6, L"格内图片");
        x += 8; s = x;
        RibBig(TAB_TBL, &x, yb, IC_SHEETADD,  L"新工作表",   ID_SHEETADD);
        RibBig(TAB_TBL, &x, yb, IC_SHEETNEXT, L"切换工作表", ID_SHEETNEXT);
        RibBig(TAB_TBL, &x, yb, IC_NUMFMT,    L"数字格式",   ID_NUMFMT);
        RibGroup(TAB_TBL, s, x - 6, L"工作簿与格式");
        x += 8; s = x;
        RibBig(TAB_TBL, &x, yb, IC_SORTA, L"升序", ID_SH_SORTA);
        RibBig(TAB_TBL, &x, yb, IC_SORTD, L"降序", ID_SH_SORTD);
        RibStack(TAB_TBL, x, yb, 104, 2, (const MDef[]){
            { IC_FILTER, L"筛选",     ID_SH_FILTER },
            { IC_FREEZE, L"冻结窗格", ID_SH_FREEZE } });
        x += 110;
        RibGroup(TAB_TBL, s, x - 6, L"数据整理");
        x += 8; s = x;
        RibBig(TAB_TBL, &x, yb, IC_CHART,   L"图表",     ID_SH_CHART);
        RibBig(TAB_TBL, &x, yb, IC_MERGE_R, L"合并右",   ID_SH_MRGR);
        RibBig(TAB_TBL, &x, yb, IC_MERGE_D, L"合并下",   ID_SH_MRGD);
        RibBig(TAB_TBL, &x, yb, IC_BORDER,  L"拆开合并", ID_SH_UNMGR);
        RibGroup(TAB_TBL, s, x - 6, L"图表与合并");

        /* 3.3：表格也进审阅页，批注与单元格修订在同一处 */
        x = 12; s = x;
        RibBig(TAB_REVIEW, &x, yb, IC_CMT,     L"插入批注", ID_CMT_ADD);
        RibBig(TAB_REVIEW, &x, yb, IC_CMT_LST, L"批注列表", ID_CMT_LST);
        RibBig(TAB_REVIEW, &x, yb, IC_CMT_DEL, L"删除批注", ID_CMT_DEL);
        RibGroup(TAB_REVIEW, s, x - 6, L"批注");
        x += 8; s = x;
        swprintf(g_trackLabel, 24, L"修订：%s", TrackOn() ? L"开" : L"关");
        RibBig(TAB_REVIEW, &x, yb, IC_TRACK, g_trackLabel, ID_TRACK);
        RibGroup(TAB_REVIEW, s, x - 6, L"修订模式");
        x += 8; s = x;
        RibStack(TAB_REVIEW, x, yb, 100, 2, (const MDef[]){
            { IC_REV_ACC, L"接受全部", ID_REV_ACC },
            { IC_REV_REJ, L"拒绝全部", ID_REV_REJ } });
        x += 106;
        RibGroup(TAB_REVIEW, s, x - 6, L"修订处理");
    }
    else
    {
        RibBig(TAB_TBL, &x, yb, IC_PAGE,   L"加一页",   ID_SL_ADD);
        RibBig(TAB_TBL, &x, yb, IC_MERGE_D, L"删本页",  ID_SL_DEL);
        RibBig(TAB_TBL, &x, yb, IC_PAGE,   L"上移",     ID_SL_UP);
        RibBig(TAB_TBL, &x, yb, IC_DOC,    L"下移",     ID_SL_DN);
        RibGroup(TAB_TBL, s, x - 6, L"页面");

        x += 8; s = x;
        RibStack(TAB_TBL, x, yb, 108, 2, (const MDef[]){
            { IC_IMAGE,  L"加文本框",   ID_SL_BOX },
            { IC_BORDER, L"删文本框",   ID_SL_DELBOX } });
        x += 114;
        RibGroup(TAB_TBL, s, x - 6, L"文本框");
        x += 8; s = x;
        RibBig(TAB_TBL, &x, yb, IC_BORDER, L"矩形", ID_SL_RECT);
        RibBig(TAB_TBL, &x, yb, IC_BORDER, L"箭头", ID_SL_ARROW);
        RibBig(TAB_TBL, &x, yb, IC_BORDER, L"椭圆", ID_SL_ELLIPSE);
        RibBig(TAB_TBL, &x, yb, IC_BORDER, L"换色", ID_SL_COLOR);
        RibGroup(TAB_TBL, s, x - 6, L"形状");

        x += 8; s = x;
        RibBig(TAB_TBL, &x, yb, IC_IMAGE, L"插入图片", ID_SL_IMG);
        RibBig(TAB_TBL, &x, yb, IC_PAGE,  L"铺满画布", ID_SL_FIT);
        RibBig(TAB_TBL, &x, yb, IC_BORDER, L"删图片",  ID_SL_DELIMG);
        RibGroup(TAB_TBL, s, x - 6, L"图片");
    }

    if (!sh && !sl)
    {
        /* ---------------- 页面 ---------------- */
        x = 12; s = x;
        RibBig(TAB_PAGE, &x, yb, IC_PAGE, L"纸张与边距", ID_PAGE);
        RibGroup(TAB_PAGE, s, x - 6, L"页面设置");

        x += 8; s = x;
        RibStack(TAB_PAGE, x, yb, 128, 2, (const MDef[]){
            { IC_PAPER, L"A4 210 × 297",     ID_PAPER_A4 },
            { IC_PAPER, L"Letter 216 × 279", ID_PAPER_LT } });
        x += 134;
        RibGroup(TAB_PAGE, s, x - 6, L"纸张");

        x += 8; s = x;
        RibStack(TAB_PAGE, x, yb, 128, 3, (const MDef[]){
            { IC_MARGIN, L"常规 96 · 96", ID_MRG_C },
            { IC_MARGIN, L"窄 48 · 48",   ID_MRG_W },
            { IC_MARGIN, L"宽 72 · 80",   ID_MRG_N } });
        x += 134;
        RibGroup(TAB_PAGE, s, x - 6, L"页边距");
    }

    /* ---------------- 视图 ---------------- */
    x = 12; s = x;
    if (!sh && !sl)
    {
        RibBig(TAB_VIEW, &x, yb, IC_ZIN,  L"放大", ID_ZOOM_IN);
        RibBig(TAB_VIEW, &x, yb, IC_ZOUT, L"缩小", ID_ZOOM_OUT);
        RibBig(TAB_VIEW, &x, yb, IC_PAGE, L"100%", ID_ZOOM_100);
        RibGroup(TAB_VIEW, s, x - 6, L"显示比例");

        x += 8; s = x;
    }
    RibBig(TAB_VIEW, &x, yb, IC_HELP, L"关于", ID_ABOUT);
    RibGroup(TAB_VIEW, s, x - 6, L"其他");


    /* 选项卡与窗口按钮 */
    int tx = 14;
    for (int i = 0; i < TAB_COUNT; i++)
    {
        int tw = 58;
        g_tabRects[i].left = tx;  g_tabRects[i].top = TITLE_H;
        g_tabRects[i].right = tx + tw; g_tabRects[i].bottom = TITLE_H + TABS_H;
        tx += tw + 2;
    }
}

/* ---------- 标题栏 / 选项卡 / 功能区 绘制 ---------- */

static RECT g_swRects[3];
static wchar_t g_shownName[MAX_PATH] = L"";

static void PaintTitle(HDC dc, int width)
{
    FillBox(dc, 0, 0, width, TITLE_H, RGB(251, 248, 241));
    FillBox(dc, 0, TITLE_H - 1, width, 1, C_LINE_S);

    /* 应用标记 */
    RoundFill(dc, 12, 8, 19, 19, 5, C_BLUE, C_BLUE);
    DrawLabel(dc, g_fontTiny, C_WHITE, L"Q", 12, 8, 19, 19,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    /* 文件名：文档用 g_file，Qref 用 g_sheetFile，幻灯片用 g_deckFile */
    const wchar_t *name;
    if (g_pageTab == 1)      name = g_sheetFile[0] ? g_sheetFile : L"未命名.qref";
    else if (g_pageTab == 2) name = g_deckFile[0] ? g_deckFile : L"未命名.qrsl";
    else                     name = g_file[0] ? g_file : L"未命名";
    const wchar_t *base = name;
    for (const wchar_t *p = name; *p; p++) if (*p == L'\\' || *p == L'/') base = p + 1;
    wchar_t title[300];
    wcscpy_s(title, 300, base);
    DrawLabel(dc, g_fontUI, C_INK, title, 40, 0, 380, TITLE_H,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    int nw = 0;
    {
        HDC h = dc;
        SIZE sz;
        HGDIOBJ of = SelectObject(h, g_fontUI);
        GetTextExtentPoint32W(h, title, lstrlenW(title), &sz);
        SelectObject(h, of);
        nw = sz.cx;
    }
    int tx = 44 + nw;
    int sheetDirty = (g_pageTab == 1) ? g_sheet.dirty
                   : (g_pageTab == 2) ? g_deck.dirty : 0;
    DotFill(dc, tx + 2, TITLE_H / 2, 2, sheetDirty ? RGB(196, 146, 58) : RGB(110, 158, 114));
    DrawLabel(dc, g_fontTiny, C_INK3, sheetDirty ? L"未保存" : L"已保存到本地",
              tx + 9, 0, 120, TITLE_H,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    /* 文档 / Qref / 幻灯片 切换 */
    int swx = width - 3 * 32 - 8 - 204;
    if (swx > tx + 130)
    {
        RoundFill(dc, swx, 7, 200, 20, 10, RGB(237, 232, 220), RGB(237, 232, 220));
        g_swRects[0].left = swx + 2; g_swRects[0].top = 9;
        g_swRects[0].right = swx + 67; g_swRects[0].bottom = 25;
        g_swRects[1].left = swx + 67; g_swRects[1].top = 9;
        g_swRects[1].right = swx + 133; g_swRects[1].bottom = 25;
        g_swRects[2].left = swx + 133; g_swRects[2].top = 9;
        g_swRects[2].right = swx + 198; g_swRects[2].bottom = 25;
        for (int i = 0; i < 3; i++)
        {
            BOOL on = (g_pageTab == i);
            const wchar_t *lb = i == 0 ? L"文档" : i == 1 ? L"Qref 表格" : L"幻灯片";
            if (on) RoundFill(dc, g_swRects[i].left, 9, 64, 16, 8, C_SHEET, C_LINE_S);
            DrawLabel(dc, g_fontTiny, on ? C_BLUE : C_INK2, lb,
                      g_swRects[i].left, 9, 64, 16,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    /* 窗口按钮 */
    int bx = width - 3 * 32;
    for (int i = 0; i < 3; i++)
    {
        g_winRects[i].left = bx + i * 32; g_winRects[i].top = 0;
        g_winRects[i].right = bx + i * 32 + 32; g_winRects[i].bottom = TITLE_H - 1;
        BOOL hot = (g_hoverWin == i);
        if (hot) FillBox(dc, g_winRects[i].left, g_winRects[i].top, 32, TITLE_H - 1,
                         i == 2 ? RGB(180, 71, 47) : RGB(233, 227, 214));
        COLORREF fg = hot && i == 2 ? C_WHITE : C_INK2;
        int cx = g_winRects[i].left + 16, cy = (TITLE_H - 1) / 2;
        HPEN pen = CreatePen(PS_SOLID, 1, fg);
        HGDIOBJ op = SelectObject(dc, pen);
        HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        if (i == 0) { MoveToEx(dc, cx - 5, cy, NULL); LineTo(dc, cx + 5, cy); }
        if (i == 1) Rectangle(dc, cx - 5, cy - 5, cx + 5, cy + 5);
        if (i == 2) { MoveToEx(dc, cx - 4, cy - 4, NULL); LineTo(dc, cx + 4, cy + 4);
                      MoveToEx(dc, cx + 4, cy - 4, NULL); LineTo(dc, cx - 4, cy + 4); }
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(pen);
    }
}

static void PaintTabs(HDC dc, int width)
{
    FillBox(dc, 0, TITLE_H, width, TABS_H, RGB(248, 245, 238));
    FillBox(dc, 0, TITLE_H + TABS_H - 1, width, 1, C_LINE);

    for (int i = 0; i < TAB_COUNT; i++)
    {
        BOOL en = TabEnabled(i);
        BOOL on = (i == g_activeTab);
        BOOL hot = (i == g_hoverTab) && !on && en;
        RECT r = g_tabRects[i];
        r.bottom -= 1;
        if (on)
        {
            FillBox(dc, r.left, r.top + 3, r.right - r.left, r.bottom - r.top - 2, C_SHEET);
            FillBox(dc, r.left, r.top + 3, 1, r.bottom - r.top - 2, C_LINE);
            FillBox(dc, r.right - 1, r.top + 3, 1, r.bottom - r.top - 2, C_LINE);
            FillBox(dc, r.left + 1, r.top + 3, r.right - r.left - 2, 1, C_LINE);
        }
        else if (hot)
        {
            FillBox(dc, r.left, r.top + 5, r.right - r.left, r.bottom - r.top - 6, RGB(239, 234, 221));
        }
        DrawLabel(dc, g_fontRib, !en ? RGB(186, 182, 172) : (on ? C_BLUE : C_INK2), TAB_NAME[i],
                  r.left, r.top + 3, r.right - r.left, r.bottom - r.top - 2,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

static void PaintRibbon(HDC dc, int width)
{
    int top = TITLE_H + TABS_H;
    FillBox(dc, 0, top, width, RIBBON_H, C_SHEET);
    FillBox(dc, 0, TOP_H - 1, width, 1, C_LINE);

    for (int gi = 0; gi < g_groupCount; gi++)
    {
        RibbonGroup *g = &g_groups[gi];
        if (g->tab != g_activeTab) continue;
        FillBox(dc, g->x1 + 4, top + 6, 1, RIBBON_H - 30, C_LINE_S);
        DrawLabel(dc, g_fontTiny, C_INK3, g->title,
                  g->x0, TOP_H - 21, g->x1 - g->x0, 16,
                  DT_CENTER | DT_SINGLELINE);
    }

    int selA = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
    int selB = g_doc.pos < g_doc.anchor ? g_doc.anchor : g_doc.pos;
    int cs = g_doc.curSize, cb = g_doc.curBold, cu = g_doc.curUnder;
    QDocCharFmtAt(&g_doc, selB > selA ? selA : g_doc.pos, &cs, &cb, &cu);

    int par = 0, off = 0;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    const QPara *cp = &g_doc.paras[par];

    wchar_t buf[96];
    for (int i = 0; i < g_itemCount; i++)
    {
        RibbonItem *it = &g_items[i];
        if (it->tab != g_activeTab) continue;

        BOOL hot = (i == g_hoverItem);
        BOOL on = FALSE;
        const wchar_t *text = it->label;

        if (it->id == ID_SIZE)      { wsprintfW(buf, L"%s %dpt", FONT_NAME[g_fontIdx], cs); text = buf; }
        else if (it->id == ID_LINE) { on = (g_lineIdx != 0); wsprintfW(buf, L"行距 %s", LINE_NAME[g_lineIdx]); text = buf; }
        else if (it->id == ID_INDENT) { on = g_indent != 0; text = g_indent ? L"缩进 开" : L"首行缩进"; }
        else if (it->id == ID_BOLD)  on = cb != 0;
        else if (it->id == ID_UNDER) on = cu != 0;
        else if (it->id == ID_LEFT)   on = (cp->align == 0);
        else if (it->id == ID_CENTER) on = (cp->align == 1);
        else if (it->id == ID_RIGHT)  on = (cp->align == 2);
        else if (it->id == ID_LIST)   on = (cp->list == 1);
        else if (it->id == ID_NUM)    on = (cp->list == 2);
        else if (it->id == ID_PAPER_A4) on = (g_paper == 0);
        else if (it->id == ID_PAPER_LT) on = (g_paper == 1);
        else if (it->id == ID_MRG_N)    on = (g_mrgIdx == 2);
        else if (it->id == ID_MRG_W)    on = (g_mrgIdx == 1);
        else if (it->id == ID_MRG_C)    on = (g_mrgIdx == 0);

        if (it->kind == RK_BIG)
        {
            if (on)       RoundFill(dc, it->x, it->y, it->w, it->h, 7, C_WASH, C_WASH);
            else if (hot) RoundFill(dc, it->x, it->y, it->w, it->h, 7, C_WASH, C_WASH);
            COLORREF fg = on ? C_BLUE : C_INK2;
            COLORREF ig = on ? C_BLUE : C_INK;
            DrawIco(dc, it->icon, it->x + (it->w - 22) / 2, it->y + 9, 22, ig);
            DrawLabel(dc, g_fontTiny, fg, text, it->x, it->y + 38, it->w, 24,
                      DT_CENTER | DT_SINGLELINE);
        }
        else if (it->kind == RK_FIELD)
        {
            RECT r = { it->x, it->y, it->x + it->w, it->y + it->h };
            FillBox(dc, r.left, r.top, it->w, it->h, C_WHITE);
            Frame(dc, r, hot ? RGB(180, 173, 156) : C_LINE);
            DrawLabel(dc, g_fontTiny, C_INK, text, r.left + 8, r.top, it->w - 22, it->h,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            int cx = r.right - 11, cy = r.top + it->h / 2;
            HPEN pen = CreatePen(PS_SOLID, 1, C_INK3);
            HGDIOBJ op2 = SelectObject(dc, pen);
            MoveToEx(dc, cx - 3, cy - 2, NULL); LineTo(dc, cx, cy + 2); LineTo(dc, cx + 3, cy - 2);
            SelectObject(dc, op2);
            DeleteObject(pen);
        }
        else
        {
            if (on)       RoundFill(dc, it->x, it->y, it->w, it->h, 5, C_WASH, C_WASH);
            else if (hot) RoundFill(dc, it->x, it->y, it->w, it->h, 5, C_WASH, C_WASH);
            COLORREF fg = on ? C_BLUE : C_INK2;
            DrawIco(dc, it->icon, it->x + 7, it->y + 4, 15, on ? C_BLUE : C_INK2);
            DrawLabel(dc, g_fontTiny, fg, text, it->x + 26, it->y, it->w - 30, it->h,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }
}

/* ---------- 左栏：真缩略图 ---------- */

static void DrawThumb(HDC dest, int pi, RECT box)
{
    int w = box.right - box.left, h = box.bottom - box.top;
    if (w < 8 || h < 8) return;
    HDC tdc = CreateCompatibleDC(dest);
    HBITMAP bmp = CreateCompatibleBitmap(dest, w, h);
    HGDIOBJ ob = SelectObject(tdc, bmp);
    int saved = SaveDC(tdc);
    SetMapMode(tdc, MM_ANISOTROPIC);
    SetWindowExtEx(tdc, DocPW(), DocPH(), NULL);
    SetViewportExtEx(tdc, w, h, NULL);
    SetWindowOrgEx(tdc, 0, 0, NULL);
    SetViewportOrgEx(tdc, 0, 0, NULL);
    DrawPageContent(tdc, pi, 0);
    RestoreDC(tdc, saved);
    SetMapMode(tdc, MM_TEXT);
    BitBlt(dest, box.left, box.top, w, h, tdc, 0, 0, SRCCOPY);
    SelectObject(tdc, ob);
    DeleteObject(bmp);
    DeleteDC(tdc);
}

static int CurPageNo(void)
{
    int ph = (int)(DocPH() * g_scale) + PAGE_GAP;
    int page = ph > 0 ? (g_scroll + ph / 2) / ph + 1 : 1;
    if (page > g_lay.n) page = g_lay.n;
    if (page < 1) page = 1;
    return page;
}

static void PaintLeftBar(HDC dc, int top, int bottom)
{
    FillBox(dc, 0, top, LEFT_W, bottom - top, RGB(247, 244, 237));
    FillBox(dc, LEFT_W - 1, top, 1, bottom - top, C_LINE_S);

    DrawLabel(dc, g_fontTiny, C_INK3, L"页面", 14, top + 6, 100, 18,
              DT_LEFT | DT_SINGLELINE);

    int tw = LEFT_W - 40;
    int th = tw * DocPH() / DocPW();
    int y = top + 30;
    int cur = CurPageNo();
    g_thumbCount = 0;

    for (int i = 0; i < g_lay.n; i++)
    {
        if (y + th > bottom - 6) break;
        RECT box = { 20, y, 20 + tw, y + th };
        FillBox(dc, box.left + 2, box.top + 3, tw, th, RGB(226, 221, 209));
        FillBox(dc, box.left, box.top, tw, th, C_WHITE);
        DrawThumb(dc, i, box);
        Frame(dc, box, (i + 1 == cur) ? C_BLUE : C_LINE);
        if (i + 1 == cur)
        {
            HPEN pen = CreatePen(PS_SOLID, 2, C_BLUE);
            HGDIOBJ op = SelectObject(dc, pen);
            HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, box.left - 1, box.top - 1, box.right + 1, box.bottom + 1);
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(pen);
        }
        wchar_t no[16];
        wsprintfW(no, L"%d", i + 1);
        DrawLabel(dc, g_fontTiny, (i + 1 == cur) ? C_BLUE : C_INK3, no,
                  box.left, box.bottom + 2, tw, 16, DT_CENTER | DT_SINGLELINE);

        if (g_thumbCount < 64) g_thumbRects[g_thumbCount++] = box;
        y = box.bottom + 22;
    }
}

/* ---------- 右栏：属性面板 ---------- */

static RECT g_rbRects[24];
static int  g_rbIds[24];
static int  g_rbN = 0;

static void RbRow(HDC dc, int x, int *y, int w, const wchar_t *label,
                  const wchar_t *val, int id)
{
    DrawLabel(dc, g_fontTiny, C_INK2, label, x, *y, w - 96, 24,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    RECT box = { x + w - 96, *y, x + w, *y + 24 };
    FillBox(dc, box.left, box.top, 96, 24, C_WHITE);
    Frame(dc, box, C_LINE);
    DrawLabel(dc, g_fontTiny, C_INK, val, box.left + 8, *y, 80, 24,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (g_rbN < 24) { g_rbRects[g_rbN] = box; g_rbIds[g_rbN] = id; g_rbN++; }
    *y += 30;
}

static void RbChips(HDC dc, int x, int *y, int w, int n,
                    const wchar_t **labels, const int *ids, const int *ons)
{
    int gap = 4;
    int cw = (w - gap * (n - 1)) / n;
    for (int i = 0; i < n; i++)
    {
        RECT r = { x + i * (cw + gap), *y, x + i * (cw + gap) + cw, *y + 26 };
        BOOL on = ons[i] != 0;
        BOOL hot = (g_hoverRb == ids[i]);
        if (on)      RoundFill(dc, r.left, r.top, r.right - r.left, 26, 4, C_BLUE, C_BLUE);
        else         RoundFill(dc, r.left, r.top, r.right - r.left, 26, 4,
                               hot ? C_WASH : C_WHITE, hot ? C_WASH : C_LINE);
        DrawLabel(dc, g_fontTiny, on ? C_WHITE : C_INK2, labels[i],
                  r.left, r.top, r.right - r.left, 26, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (g_rbN < 24) { g_rbRects[g_rbN] = r; g_rbIds[g_rbN] = ids[i]; g_rbN++; }
    }
    *y += 32;
}

static void RbSection(HDC dc, int x, int *y, int w, const wchar_t *t)
{
    DrawLabel(dc, g_fontTiny, C_INK3, t, x, *y, w, 16, DT_LEFT | DT_SINGLELINE);
    *y += 19;
}

static void PaintRightBar(HDC dc, int top, int bottom, int width)
{
    int x0 = width - RIGHT_W;
    FillBox(dc, x0, top, RIGHT_W, bottom - top, RGB(247, 244, 237));
    FillBox(dc, x0, top, 1, bottom - top, C_LINE_S);

    g_rbN = 0;
    static const wchar_t *RB[3] = { L"段落", L"字符", L"页面" };
    int tx = x0 + 10;
    for (int i = 0; i < 3; i++)
    {
        RECT r = { tx, top, tx + 54, top + 30 };
        BOOL on = (g_rbTab == i);
        DrawLabel(dc, g_fontTiny, on ? C_BLUE : C_INK3, RB[i], r.left, r.top,
                  54, 30, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (on) FillBox(dc, r.left + 8, top + 28, 38, 2, C_BLUE);
        if (g_rbN < 24) { g_rbRects[g_rbN] = r; g_rbIds[g_rbN] = 200 + i; g_rbN++; }
        tx += 54;
    }
    FillBox(dc, x0, top + 30, RIGHT_W, 1, C_LINE_S);

    int x = x0 + 12, y = top + 42, w = RIGHT_W - 24;
    int par = 0, off = 0;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    const QPara *cp = &g_doc.paras[par];
    int cs = g_doc.curSize, cb = g_doc.curBold, cu = g_doc.curUnder;
    QDocCharFmtAt(&g_doc, g_doc.pos, &cs, &cb, &cu);

    wchar_t buf[96];
    if (g_rbTab == 0)
    {
        wsprintfW(buf, L"%s", LINE_NAME[g_lineIdx]);
        RbRow(dc, x, &y, w, L"行距", buf, ID_LINE);
        wsprintfW(buf, L"%d / %d pt", cp->sb, cp->sa);
        RbRow(dc, x, &y, w, L"段前 / 段后", buf, ID_SPACE);

        RbSection(dc, x, &y, w, L"对齐");
        {
            const wchar_t *lb[3] = { L"左", L"中", L"右" };
            int ids[3] = { ID_LEFT, ID_CENTER, ID_RIGHT };
            int ons[3] = { cp->align == 0, cp->align == 1, cp->align == 2 };
            RbChips(dc, x, &y, w, 3, lb, ids, ons);
        }
        RbSection(dc, x, &y, w, L"列表");
        {
            const wchar_t *lb[3] = { L"无", L"• 点", L"1. 号" };
            int ids[3] = { ID_LIST_OFF, ID_LIST, ID_NUM };
            int ons[3] = { cp->list == 0, cp->list == 1, cp->list == 2 };
            RbChips(dc, x, &y, w, 3, lb, ids, ons);
        }
        RbSection(dc, x, &y, w, L"单元格边框");
        {
            int cell = 0, tb = CurCell(&cell);
            int mask = 0;
            if (tb >= 0 && cell < QTBL_MAXCOL) mask = cp->cborder[cell];
            const wchar_t *lb[4] = { L"上", L"右", L"下", L"左" };
            int ids[4] = { ID_BORD_T, ID_BORD_R, ID_BORD_B, ID_BORD_L };
            int ons[4] = { mask & 1, (mask >> 1) & 1, (mask >> 2) & 1, (mask >> 3) & 1 };
            RbChips(dc, x, &y, w, 4, lb, ids, ons);
        }
        RbSection(dc, x, &y, w, L"页面");
        wsprintfW(buf, L"%s", g_paper ? L"Letter" : L"A4");
        RbRow(dc, x, &y, w, L"纸张", buf, ID_PAGE);
        wsprintfW(buf, L"%d · %d", g_doc.mt, g_doc.ml);
        RbRow(dc, x, &y, w, L"页边距", buf, ID_PAGE_SETUP);
    }
    else if (g_rbTab == 1)
    {
        wsprintfW(buf, L"%s %dpt", FONT_NAME[g_fontIdx], cs);
        RbRow(dc, x, &y, w, L"字号", buf, ID_SIZE);
        wsprintfW(buf, L"%.1f", 1.0);
        RbSection(dc, x, &y, w, L"字形");
        {
            const wchar_t *lb[3] = { L"B", L"U", L"A" };
            int ids[3] = { ID_BOLD, ID_UNDER, ID_SIZE };
            int ons[3] = { cb != 0, cu != 0, 0 };
            RbChips(dc, x, &y, w, 3, lb, ids, ons);
        }
        RbSection(dc, x, &y, w, L"段落");
        {
            const wchar_t *lb[2] = { L"增大字号", L"减小字号" };
            int ids[2] = { ID_SIZE_UP, ID_SIZE_DN };
            int ons[2] = { 0, 0 };
            RbChips(dc, x, &y, w, 2, lb, ids, ons);
        }
        RbSection(dc, x, &y, w, L"统计");
        wsprintfW(buf, L"%d 字", QDocTextLen(&g_doc));
        RbRow(dc, x, &y, w, L"文档字数", buf, 0);
    }
    else
    {
        wsprintfW(buf, L"%d × %d", DocPW(), DocPH());
        RbRow(dc, x, &y, w, L"纸面像素", buf, 0);
        wsprintfW(buf, L"%s", g_paper ? L"Letter" : L"A4");
        RbRow(dc, x, &y, w, L"纸张", buf, ID_PAGE);
        wsprintfW(buf, L"%d · %d", g_doc.mt, g_doc.ml);
        RbRow(dc, x, &y, w, L"页边距", buf, ID_PAGE_SETUP);
        wsprintfW(buf, L"%d / %d", g_doc.mt, g_doc.mb);
        RbRow(dc, x, &y, w, L"上下", buf, 0);
        wsprintfW(buf, L"%d / %d", g_doc.ml, g_doc.mr);
        RbRow(dc, x, &y, w, L"左右", buf, 0);
        RbSection(dc, x, &y, w, L"操作");
        {
            const wchar_t *lb[2] = { L"页面设置…", L"应用" };
            int ids[2] = { ID_PAGE_SETUP, ID_PAGE_SETUP };
            int ons[2] = { 0, 0 };
            RbChips(dc, x, &y, w, 2, lb, ids, ons);
        }
    }
}

/* ---------- 状态栏 ---------- */

static void ShColName(int c, wchar_t *out);

static void PaintStatus(HDC dc, int width, int bottom)
{
    int top = bottom - STATUS_H;
    FillBox(dc, 0, top, width, STATUS_H, RGB(248, 245, 238));
    FillBox(dc, 0, top, width, 1, C_LINE);

    if (g_pageTab == 2)
    {
        int nb = (g_deck.np > 0) ? g_deck.p[g_deck.cur].nb : 0;
        int isPic = (nb > 0 && g_deck.cb < nb &&
                     QSlBoxIsImage(&g_deck, g_deck.cur, g_deck.cb)) ? 1 : 0;
        wchar_t sl0[220];
        wsprintfW(sl0, L"QRSL 幻灯片    %d / %d 页  ·  第 %d / %d 个%s框  ·  %s",
                  g_deck.cur + 1, g_deck.np, g_deck.cb + 1, nb,
                  isPic ? L"图片" : L"文本",
                  g_deck.dirty ? L"未保存" : L"已保存");
        DrawLabel(dc, g_fontTiny, C_INK2, sl0, 14, top, 700, STATUS_H,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        DrawLabel(dc, g_fontTiny, C_INK3,
                  L"Tab 换框 · 方向键走字 · Ctrl+S 保存",
                  width - 420, top, 400, STATUS_H,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    if (g_pageTab == 1)
    {
        wchar_t cell[8];
        ShColName(g_sheet.cc, cell);
        wchar_t left[200];
        wsprintfW(left, L"Qref 表格    %d 行 × %d 列  ·  当前 %s%d  ·  %s",
                  g_sheet.rows, g_sheet.cols, cell, g_sheet.cr + 1,
                  g_sheet.dirty ? L"未保存" : L"已保存");
        DrawLabel(dc, g_fontTiny, C_INK2, left, 14, top, 640, STATUS_H,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        DrawLabel(dc, g_fontTiny, C_INK3,
                  L"Tab 下一格 · Enter 换行 · 方向键走格 · Ctrl+V 粘一片",
                  width - 520, top, 500, STATUS_H,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    int chars = QDocTextLen(&g_doc);
    wchar_t left[200];
    wsprintfW(left, L"编辑中    字数 %d  ·  段 %d  ·  表 %d",
              chars, g_doc.npar, g_doc.ntbl);
    DrawLabel(dc, g_fontTiny, C_INK2, left, 14, top, 420, STATUS_H,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    wchar_t mid[80];
    wsprintfW(mid, L"第 %d 页 / 共 %d 页", CurPageNo(), g_lay.n);
    DrawLabel(dc, g_fontTiny, C_INK2, mid, 440, top, 200, STATUS_H,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    /* 缩放条：右侧 */
    int bx = width - 160, by = top + STATUS_H / 2;
    FillBox(dc, bx, by - 1, 78, 3, RGB(225, 218, 202));
    int z = (int)(g_zoomUI * 100.0);
    if (z < 60) z = 60;
    if (z > 160) z = 160;
    FillBox(dc, bx, by - 1, (z - 60) * 78 / 100, 3, C_BLUE);
    wchar_t zt[32];
    wsprintfW(zt, L"%d%%", z);
    DrawLabel(dc, g_fontTiny, C_INK2, L"缩放", bx - 46, top, 44, STATUS_H,
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    DrawLabel(dc, g_fontTiny, C_INK, zt, bx + 88, top, 56, STATUS_H,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

/* ---------- 主绘制 ---------- */

/* ---------- Qref 纯表格视图 ---------- */

#define SH_HDRW 46          /* 行号列宽 */
#define SH_HDRH 24          /* 列标行高 */
#define SH_PAD  12

static int ShBodyL(void) { return SH_PAD + SH_HDRW; }
static int ShBodyT(void) { return TOP_H + SH_PAD + SH_HDRH; }
static int ShBodyR(int width) { return width - SH_PAD; }
static int ShBodyB(int bottom) { return bottom - STATUS_H - SH_PAD; }

static int ShExtraW(void)
{
    RECT rc;
    if (!g_main || g_sheet.cols <= 0) return 0;
    GetClientRect(g_main, &rc);
    int vw = ShBodyR(rc.right) - ShBodyL();
    int tot = 0;
    for (int i = 0; i < g_sheet.cols && i < QREF_MAXCOL; i++) tot += g_sheet.cw[i];
    if (tot >= vw) return 0;
    return (vw - tot) / g_sheet.cols;      /* 列宽不够铺满就平均摊开，只影响显示 */
}

static int ShColW(int c)
{
    int base = (c >= 0 && c < QREF_MAXCOL) ? g_sheet.cw[c] : QREF_DEFCOLW;
    return base + ShExtraW();
}

/* 2.4：冻结带尺寸 */
static int ShFrzW(void)
{
    int n = QRefFrzC(&g_sheet), w = 0;
    for (int i = 0; i < n && i < QREF_MAXCOL; i++) w += ShColW(i);
    return w;
}

static int ShFrzH(void)
{
    int n = QRefFrzR(&g_sheet), h = 0;
    for (int i = 0; i < n && i < g_sheet.rows; i++) h += QRefRowH(&g_sheet, i);
    return h;
}

static int ShColX(int c)
{
    int fz = QRefFrzC(&g_sheet);
    int x;
    if (c <= fz)
    {
        x = ShBodyL();
        for (int i = 0; i < c && i < QREF_MAXCOL; i++) x += ShColW(i);
        return x;
    }
    x = ShBodyL() + ShFrzW() - g_sheetScrollX;
    for (int i = fz; i < c && i < QREF_MAXCOL; i++) x += ShColW(i);
    return x;
}

/* 行可能因为格里有图片而变高，所以行顶要么累加、要么按行高查表 */
static int ShRowTop(int r)          /* 内容坐标，不含滚动 */
{
    if (r <= 0) return 0;
    if (r > g_sheet.rows) r = g_sheet.rows;
    if (!g_sheet.rh) return r * QREF_ROWH;
    int y = 0;
    for (int i = 0; i < r; i++) y += QRefRowH(&g_sheet, i);
    return y;
}

static int ShRowY(int r)
{
    int fz = QRefFrzR(&g_sheet);
    if (r <= fz) return ShBodyT() + ShRowTop(r);
    int y = ShFrzH() - g_sheetScroll;
    for (int i = fz; i < r; i++)
    {
        if (QRefRowHidden(&g_sheet, i)) continue;
        y += QRefRowH(&g_sheet, i);
    }
    return ShBodyT() + y;
}

/* 表格视图里的格内图片缓存：格子指针 + 字节指针做键 */
typedef struct { const unsigned char *p; int n; IWICBitmapSource *src; int w, h; } ShImgSlot;
static ShImgSlot g_shImg[24];
static int       g_shImgn = 0;

static void ShImgClear(void)
{
    for (int i = 0; i < g_shImgn; i++)
        if (g_shImg[i].src) g_shImg[i].src->lpVtbl->Release(g_shImg[i].src);
    g_shImgn = 0;
}

static IWICBitmapSource *ShImgGet(const unsigned char *p, int n, int *w, int *h)
{
    if (!p || n <= 0) return NULL;
    for (int i = 0; i < g_shImgn; i++)
        if (g_shImg[i].p == p && g_shImg[i].n == n)
        {
            if (w) *w = g_shImg[i].w;
            if (h) *h = g_shImg[i].h;
            return g_shImg[i].src;
        }
    if (g_shImgn == (int)(sizeof(g_shImg) / sizeof(g_shImg[0]))) ShImgClear();
    int iw = 0, ih = 0;
    IWICBitmapSource *src = ImgDecode(p, n, &iw, &ih);
    if (!src) return NULL;
    g_shImg[g_shImgn].p = p;
    g_shImg[g_shImgn].n = n;
    g_shImg[g_shImgn].src = src;
    g_shImg[g_shImgn].w = iw;
    g_shImg[g_shImgn].h = ih;
    g_shImgn++;
    if (w) *w = iw;
    if (h) *h = ih;
    return src;
}


static void ShColName(int c, wchar_t *out)
{
    if (c < 26) { out[0] = (wchar_t)(L'A' + c); out[1] = 0; }
    else { out[0] = (wchar_t)(L'A' + c / 26 - 1); out[1] = (wchar_t)(L'A' + c % 26); out[2] = 0; }
}

static int ShTextW(HDC dc, const wchar_t *t, int n)
{
    SIZE sz;
    if (n <= 0) return 0;
    HGDIOBJ o = SelectObject(dc, g_fontDoc);
    SetBkMode(dc, TRANSPARENT);
    GetTextExtentPoint32W(dc, t, n, &sz);
    SelectObject(dc, o);
    return sz.cx;
}

/* 让当前格完整落在可视区里 */
static void ShEnsureVisible(void)
{
    RECT rc;
    if (!g_main) return;
    GetClientRect(g_main, &rc);
    int vw = ShBodyR(rc.right) - ShBodyL();
    int vh = ShBodyB(rc.bottom) - ShBodyT();
    if (vw < 40) vw = 40;
    if (vh < 40) vh = 40;

    int ux = 0;
    for (int i = 0; i < g_sheet.cc && i < QREF_MAXCOL; i++) ux += ShColW(i);
    int w = ShColW(g_sheet.cc);
    if (ux - g_sheetScrollX < 0) g_sheetScrollX = ux;
    else if (ux - g_sheetScrollX + w > vw) g_sheetScrollX = ux + w - vw;

    int uy = ShRowTop(g_sheet.cr), uh = QRefRowH(&g_sheet, g_sheet.cr);
    if (uy - g_sheetScroll < 0) g_sheetScroll = uy;
    else if (uy - g_sheetScroll + uh > vh) g_sheetScroll = uy + uh - vh;

    if (g_sheetScroll < 0) g_sheetScroll = 0;
    if (g_sheetScrollX < 0) g_sheetScrollX = 0;
}

/* 2.4：单格：底、字、格内图片 */
static void ShCellDraw(HDC dc, int r, int c, int x, int y, int w, int rh)
{
    int cur = (r == g_sheet.cr && c == g_sheet.cc);
    FillBox(dc, x, y, w, rh, cur ? C_WASH : C_WHITE);
    int rv = QRefCellRev(&g_sheet, r, c);
    if (rv == 1) FillBox(dc, x, y, w, rh, RGB(233, 247, 236));
    else if (rv == 2) FillBox(dc, x, y, w, rh, RGB(252, 240, 239));
    if (QRefCmtAt(&g_sheet, r, c) >= 0)
    {
        /* 3.2：有批注的格子右上角一个小红三角 */
        POINT p3[3];
        p3[0].x = x + w - 7; p3[0].y = y + 1;
        p3[1].x = x + w - 1; p3[1].y = y + 1;
        p3[2].x = x + w - 1; p3[2].y = y + 7;
        HBRUSH br = CreateSolidBrush(RGB(219, 64, 56));
        if (br)
        {
            HPEN pn = CreatePen(PS_SOLID, 1, RGB(219, 64, 56));
            HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pn);
            Polygon(dc, p3, 3);
            SelectObject(dc, ob); SelectObject(dc, op);
            DeleteObject(br); DeleteObject(pn);
        }
    }
    wchar_t dbuf[256];
    const wchar_t *t = QRefDisp(&g_sheet, r, c, dbuf, 256);
    if (t[0])
    {
        int tw = 0;
        int s2 = SaveDC(dc);
        IntersectClipRect(dc, x + 1, y, x + w - 1, y + rh);
        DrawLabel(dc, g_fontDoc, rv == 2 ? RGB(152, 148, 144) : C_INK, t, x + 5, y, w - 8, rh,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (rv == 2)
        {
            RECT rcT;
            SetRect(&rcT, x + 4, y, x + w - 6, y + rh);
            tw = DrawTextW(dc, t, -1, &rcT, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_CALCRECT);
            if (tw > w - 10) tw = w - 10;
            HPEN pn = CreatePen(PS_SOLID, 1, RGB(176, 60, 60));
            HGDIOBJ op = SelectObject(dc, pn);
            MoveToEx(dc, x + 5, y + rh / 2, NULL);
            LineTo(dc, x + 5 + tw, y + rh / 2);
            SelectObject(dc, op);
            DeleteObject(pn);
        }
        RestoreDC(dc, s2);
    }
    int il = 0;
    const unsigned char *ib = QRefCellImagePtr(&g_sheet, r, c, &il);
    if (ib && il > 0)
    {
        int iw = 0, ih = 0;
        IWICBitmapSource *src = ShImgGet(ib, il, &iw, &ih);
        int pad = 3;
        int aw = w - pad * 2, ah = rh - pad * 2;
        if (src && aw > 2 && ah > 2 && iw > 0 && ih > 0)
        {
            double sc = (double)aw / iw, sy = (double)ah / ih;
            if (sy < sc) sc = sy;
            int dw = (int)(iw * sc), dh = (int)(ih * sc);
            if (dw < 1) dw = 1;
            if (dh < 1) dh = 1;
            int s3 = SaveDC(dc);
            IntersectClipRect(dc, x + 1, y + 1, x + w - 1, y + rh - 1);
            ImgBlit(dc, x + (w - dw) / 2, y + (rh - dh) / 2, dw, dh, src, iw, ih);
            RestoreDC(dc, s3);
        }
    }
}

/* 2.4：合并区盖掉里面的线，把左上格的字按整块画 */
static void ShMergePaintWin(HDC dc)
{
    int n = QRefMergeCount(&g_sheet);
    for (int k = 0; k < n; k++)
    {
        QRefMerge *m = &g_sheet.mg[k];
        if (m->r2 <= m->r1 && m->c2 <= m->c1) continue;
        if (m->r1 >= g_sheet.rows || m->c2 >= g_sheet.cols) continue;
        int hid = 0;
        for (int r = m->r1; r <= m->r2 && r < g_sheet.rows; r++)
            if (QRefRowHidden(&g_sheet, r)) { hid = 1; break; }
        if (hid) continue;
        int x0 = ShColX(m->c1), x1 = ShColX(m->c2) + ShColW(m->c2);
        int y0 = ShRowY(m->r1);
        int y1 = ShRowY(m->r2) + QRefRowH(&g_sheet, m->r2);
        if (x1 < x0 + 4 || y1 < y0 + 4) continue;
        FillBox(dc, x0, y0, x1 - x0, y1 - y0, C_WHITE);
        wchar_t dbuf[256];
        const wchar_t *t = QRefDisp(&g_sheet, m->r1, m->c1, dbuf, 256);
        if (t[0])
            DrawLabel(dc, g_fontDoc, C_INK, t, x0 + 5, y0, x1 - x0 - 8, y1 - y0,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT box = { x0, y0, x1, y1 };
        Frame(dc, box, RGB(228, 223, 211));
    }
}

static void DrawSheet(HDC dc, int width, int bottom)
{
    int bl = ShBodyL(), bt = ShBodyT(), br = ShBodyR(width), bb = ShBodyB(bottom);

    FillBox(dc, 0, TOP_H, width, bottom - STATUS_H - TOP_H, RGB(240, 237, 229));
    if (br - bl < 20 || bb - bt < 20) return;

    int fzr = QRefFrzR(&g_sheet);
    int fzc = QRefFrzC(&g_sheet);
    if (fzr > g_sheet.rows) fzr = g_sheet.rows;
    if (fzc > g_sheet.cols) fzc = g_sheet.cols;
    int fx = bl + ShFrzW(), fy = bt + ShFrzH();
    if (fx > br) fx = br;
    if (fy > bb) fy = bb;

    /* 冻结区与滚动区分成四个象限，各自裁好再画，免得滚动内容盖到冻结带上 */
    for (int rb = 0; rb < 2; rb++)
    {
        for (int cb = 0; cb < 2; cb++)
        {
            int r0 = rb ? fzr : 0, r1 = rb ? g_sheet.rows : fzr;
            int c0 = cb ? fzc : 0, c1 = cb ? g_sheet.cols : fzc;
            if (r0 >= r1 || c0 >= c1) continue;
            int l = cb ? fx : bl, t = rb ? fy : bt;
            int rr = cb ? br : fx, b2 = rb ? bb : fy;
            if (rr <= l || b2 <= t) continue;
            int sv = SaveDC(dc);
            IntersectClipRect(dc, l, t, rr, b2);

            for (int r = r0; r < r1; r++)
            {
                if (QRefRowHidden(&g_sheet, r)) continue;
                int y = ShRowY(r), rh = QRefRowH(&g_sheet, r);
                if (y > b2) break;
                if (y + rh < t) continue;
                for (int c = c0; c < c1; c++)
                {
                    int x = ShColX(c), w = ShColW(c);
                    if (x > rr) break;
                    if (x + w < l) continue;
                    ShCellDraw(dc, r, c, x, y, w, rh);
                }
            }
            for (int r = r0; r < r1; r++)
            {
                if (QRefRowHidden(&g_sheet, r)) continue;
                int y = ShRowY(r) + QRefRowH(&g_sheet, r);
                if (y >= t && y <= b2) FillBox(dc, l, y, rr - l, 1, RGB(228, 223, 211));
            }
            for (int c = c0; c <= c1; c++)
            {
                int x = ShColX(c);
                if (x >= l && x <= rr) FillBox(dc, x, t, 1, b2 - t, RGB(228, 223, 211));
            }
            RestoreDC(dc, sv);
        }
    }

    {
        int sv = SaveDC(dc);
        IntersectClipRect(dc, bl, bt, br, bb);
        ShMergePaintWin(dc);
        RestoreDC(dc, sv);
    }

    if (fzr > 0 && fy < bb) FillBox(dc, bl, fy - 1, br - bl, 2, RGB(120, 130, 150));
    if (fzc > 0 && fx < br) FillBox(dc, fx - 1, bt, 2, bb - bt, RGB(120, 130, 150));

    /* 当前格 + 光标 */
    if (!QRefRowHidden(&g_sheet, g_sheet.cr))
    {
        int cx = ShColX(g_sheet.cc), cy = ShRowY(g_sheet.cr), cH = QRefRowH(&g_sheet, g_sheet.cr);
        if (cx >= bl - 2 && cx < br && cy >= bt - 2 && cy < bb)
        {
            RECT r = { cx, cy, cx + ShColW(g_sheet.cc), cy + cH };
            Frame(dc, r, C_BLUE);
            if (GetFocus() == g_main && g_caretOn)
            {
                wchar_t db2[256];
                int px = ShTextW(dc, QRefDisp(&g_sheet, g_sheet.cr, g_sheet.cc, db2, 256), g_sheet.ce);
                FillBox(dc, cx + 5 + px, cy + 4, 1, cH - 8, C_BLUE);
            }
        }
    }

    /* 列标 / 行号 */
    int hv = SaveDC(dc);
    IntersectClipRect(dc, SH_PAD, TOP_H + SH_PAD, width - SH_PAD, bottom - STATUS_H - SH_PAD);
    FillBox(dc, SH_PAD, TOP_H + SH_PAD, width - 2 * SH_PAD, SH_HDRH, RGB(247, 244, 236));
    FillBox(dc, SH_PAD, TOP_H + SH_PAD, SH_HDRW, bottom - STATUS_H - TOP_H - 2 * SH_PAD, RGB(247, 244, 236));

    for (int c = 0; c < g_sheet.cols; c++)
    {
        int x = ShColX(c), w = ShColW(c);
        if (x + w < bl || x > br) continue;
        int cur = (c == g_sheet.cc);
        if (cur) FillBox(dc, x, TOP_H + SH_PAD, w, SH_HDRH, C_WASH);
        wchar_t nm[4];
        ShColName(c, nm);
        DrawLabel(dc, g_fontTiny, cur ? C_BLUE : C_INK2, nm,
                  x, TOP_H + SH_PAD, w, SH_HDRH,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        FillBox(dc, x, TOP_H + SH_PAD, 1, SH_HDRH, RGB(228, 223, 211));
    }
    for (int r = 0; r < g_sheet.rows; r++)
    {
        if (QRefRowHidden(&g_sheet, r)) continue;
        int y = ShRowY(r), rh = QRefRowH(&g_sheet, r);
        if (y + rh < bt || y > bb) continue;
        int cur = (r == g_sheet.cr);
        if (cur) FillBox(dc, SH_PAD, y, SH_HDRW, rh, C_WASH);
        wchar_t nm[12];
        wsprintfW(nm, L"%d", r + 1);
        DrawLabel(dc, g_fontTiny, cur ? C_BLUE : C_INK2, nm,
                  SH_PAD, y, SH_HDRW - 8, rh,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        FillBox(dc, SH_PAD, y, SH_HDRW, 1, RGB(228, 223, 211));
    }

    /* 左上角 Q */
    FillBox(dc, SH_PAD, TOP_H + SH_PAD, SH_HDRW, SH_HDRH, C_BLUE);
    DrawLabel(dc, g_fontTiny, C_WHITE, L"Q", SH_PAD, TOP_H + SH_PAD, SH_HDRW, SH_HDRH,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    RestoreDC(dc, hv);

    /* 外框 */
    RECT box = { SH_PAD, TOP_H + SH_PAD, width - SH_PAD, bottom - STATUS_H - SH_PAD };
    Frame(dc, box, C_LINE);
}/* 鼠标落在哪个格子；返回 1 = 命中，并把格内光标算到最近的字符位 */
static BOOL ShHit(int mx, int my, int *rr, int *cc)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int bl = ShBodyL(), bt = ShBodyT(), br = ShBodyR(rc.right), bb = ShBodyB(rc.bottom);
    if (mx < bl || my < bt || mx >= br || my >= bb) return 0;

    int fzr = QRefFrzR(&g_sheet);
    int r = -1;
    if (my < bt + ShFrzH())
    {
        int yacc = bt;
        for (int i = 0; i < fzr && i < g_sheet.rows; i++)
        {
            int rh = QRefRowH(&g_sheet, i);
            if (my >= yacc && my < yacc + rh) { r = i; break; }
            yacc += rh;
        }
    }
    if (r < 0)
    {
        int yacc = bt + ShFrzH() - g_sheetScroll;
        for (int i = fzr; i < g_sheet.rows; i++)
        {
            if (QRefRowHidden(&g_sheet, i)) continue;
            int rh = QRefRowH(&g_sheet, i);
            if (my >= yacc && my < yacc + rh) { r = i; break; }
            yacc += rh;
        }
    }
    if (r < 0 || r >= g_sheet.rows) return 0;

    int acc = 0, c = -1;
    for (int i = 0; i < g_sheet.cols; i++)
    {
        int x = ShColX(i), w = ShColW(i);
        if (mx >= x && mx < x + w) { c = i; acc = x; break; }
    }
    if (c < 0) return 0;

    HDC dc = GetDC(g_main);
    const wchar_t *t = QRefCell(&g_sheet, r, c);
    int len = QRefCellLen(&g_sheet, r, c);
    int best = 0, bestd = 1 << 30;
    for (int k = 0; k <= len; k++)
    {
        int px = ShTextW(dc, t, k);
        int d = abs((mx - acc) - (px + 5));
        if (d < bestd) { bestd = d; best = k; }
    }
    ReleaseDC(g_main, dc);

    *rr = r;
    *cc = c;
    g_sheet.ce = best;
    return 1;
}

/* 点列标字母：只选这一列（排序 / 筛选都作用在当前列） */
static BOOL ShHitCol(int mx, int my, int *cc)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int bt = ShBodyT();
    if (my < bt - SH_HDRH || my >= bt) return 0;
    if (mx < ShBodyL() || mx >= ShBodyR(rc.right)) return 0;
    for (int i = 0; i < g_sheet.cols; i++)
    {
        int x = ShColX(i), w = ShColW(i);
        if (mx >= x && mx < x + w) { *cc = i; return 1; }
    }
    return 0;
}
/* ---------- 2.4：表格图表（柱状 / 折线） ---------- */

static int g_chartOn = 0, g_chartKind = 0;

static int ChartNumW(const wchar_t *t, double *out)
{
    if (!t || !t[0]) return 0;
    wchar_t *e = NULL;
    double d = wcstod(t, &e);
    if (e == t) return 0;
    while (*e == L' ' || *e == L'\t') e++;
    if (*e) return 0;
    *out = d;
    return 1;
}

static int ChartCollect(double *vs, const wchar_t **ls)
{
    int n = 0;
    for (int r = 1; r < g_sheet.rows && n < 200; r++)
    {
        if (QRefRowHidden(&g_sheet, r)) continue;
        double d = 0;
        if (!ChartNumW(QRefCell(&g_sheet, r, 1), &d)) continue;
        const wchar_t *t = QRefCell(&g_sheet, r, 0);
        vs[n] = d;
        ls[n] = t ? t : L"";
        n++;
    }
    return n;
}

static void ChartBoxWin(int width, int bottom, int *x, int *y, int *w, int *h)
{
    *w = 780; *h = 470;
    int areaH = bottom - STATUS_H - TOP_H;
    *x = (width - *w) / 2;
    *y = TOP_H + (areaH - *h) / 2;
    if (*x < 10) *x = 10;
    if (*y < TOP_H + 6) *y = TOP_H + 6;
}

static void ChartPaintWin(HDC dc, int x, int y, int w, int h, int kind)
{
    double vs[200];
    const wchar_t *ls[200];
    int n = ChartCollect(vs, ls);

    int px = x + 70, py = y + 54, pw = w - 104, ph = h - 142;
    if (pw < 120 || ph < 90) return;

    if (n == 0)
    {
        DrawLabel(dc, g_fontDoc, C_INK2, L"A 列放标签、B 列放数字，才有图可画",
                  x + 24, y + h / 2 - 12, w - 48, 24, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    double mx = 0, mn = 0;
    for (int i = 0; i < n; i++)
    {
        if (vs[i] > mx) mx = vs[i];
        if (vs[i] < mn) mn = vs[i];
    }
    if (mx == mn) mx = mn + 1;
    double span = mx - mn;
    double zeroY = py + ph - (0.0 - mn) / span * ph;

    wchar_t tk[32];
    for (int g = 0; g <= 4; g++)
    {
        double v = mn + span * g / 4.0;
        int gy = (int)(py + ph - (v - mn) / span * ph);
        FillBox(dc, px, gy, pw, 1, RGB(219, 223, 230));
        if (span < 10) wsprintfW(tk, L"%.1f", v);
        else wsprintfW(tk, L"%d", (int)v);
        DrawLabel(dc, g_fontTiny, C_INK2, tk, x + 8, gy - 8, 56, 16,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }

    double bw = (double)pw / n;
    if (kind == 0)
    {
        for (int i = 0; i < n; i++)
        {
            int bx = (int)(px + bw * i + bw * 0.22);
            int bwd = (int)(bw * 0.56);
            if (bwd < 2) bwd = 2;
            double top = py + ph - (vs[i] - mn) / span * ph;
            double bot = zeroY;
            int yy = (int)(top < bot ? top : bot);
            int hh = (int)(top < bot ? bot - top : top - bot);
            if (hh < 1) hh = 1;
            FillBox(dc, bx, yy, bwd, hh, RGB(41, 98, 184));
        }
    }
    else
    {
        POINT pt[200];
        for (int i = 0; i < n; i++)
        {
            pt[i].x = (int)(px + bw * i + bw * 0.5);
            pt[i].y = (int)(py + ph - (vs[i] - mn) / span * ph);
        }
        HPEN pen = CreatePen(PS_SOLID, 2, RGB(41, 98, 184));
        HGDIOBJ op = SelectObject(dc, pen);
        Polyline(dc, pt, n);
        SelectObject(dc, op);
        DeleteObject(pen);
        for (int i = 0; i < n; i++)
            FillBox(dc, pt[i].x - 3, pt[i].y - 3, 6, 6, RGB(41, 98, 184));
    }

    FillBox(dc, px, (int)zeroY, pw, 1, RGB(120, 128, 142));

    int stepL = n > 14 ? (n + 9) / 10 : 1;
    for (int i = 0; i < n; i++)
    {
        if (i % stepL) continue;
        wchar_t buf[12];
        int ln = 0;
        const wchar_t *t = ls[i];
        while (t[ln] && ln < 8) { buf[ln] = t[ln]; ln++; }
        if (t[ln]) { buf[ln] = L'.'; buf[ln + 1] = L'.'; buf[ln + 2] = 0; }
        else buf[ln] = 0;
        int cxp = (int)(px + bw * i + bw * 0.5);
        DrawLabel(dc, g_fontTiny, C_INK2, buf, cxp - 46, (int)(py + ph + 6), 92, 18,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

static void ChartButtons(int width, int bottom, int *bx, int *by)
{
    int x, y, w, h;
    ChartBoxWin(width, bottom, &x, &y, &w, &h);
    *bx = x + 20;
    *by = y + h - 40;
}

static void ChartPanelWin(HDC dc, int width, int bottom)
{
    int x, y, w, h;
    ChartBoxWin(width, bottom, &x, &y, &w, &h);

    FillBox(dc, 0, TOP_H, width, bottom - STATUS_H - TOP_H, RGB(212, 215, 221));
    FillBox(dc, x, y, w, h, C_WHITE);
    RECT box = { x, y, x + w, y + h };
    Frame(dc, box, RGB(140, 146, 158));

    DrawLabel(dc, g_fontUI, C_INK, g_chartKind ? L"折线图" : L"柱状图",
              x + 20, y + 12, 300, 22, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    DrawLabel(dc, g_fontTiny, C_INK2, L"A 列当标签、B 列当数字，表头那行跳过；筛选掉的行不画进去",
              x + 20, y + 34, w - 40, 18, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    ChartPaintWin(dc, x + 6, y + 56, w - 12, h - 116, g_chartKind);

    static const wchar_t *bn[4] = { L"柱状图", L"折线图", L"存 PNG", L"关闭" };
    int bx, by;
    ChartButtons(width, bottom, &bx, &by);
    for (int i = 0; i < 4; i++)
    {
        int on = (i == 0 && g_chartKind == 0) || (i == 1 && g_chartKind == 1);
        COLORREF fg = ((on && i < 2) || i == 2) ? C_WHITE : C_INK;
        COLORREF bg = on ? C_BLUE : (i == 2 ? RGB(41, 98, 184) : (i == 3 ? RGB(236, 238, 242) : RGB(226, 230, 237)));
        FillBox(dc, bx + i * 102, by, 92, 26, bg);
        DrawLabel(dc, g_fontTiny, fg, bn[i], bx + i * 102, by, 92, 26,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

static void ChartExportPngWin(void)
{
    int W = 1400, H = 800;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HDC mem = CreateCompatibleDC(NULL);
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(mem); return; }
    HGDIOBJ ob = SelectObject(mem, bmp);

    FillBox(mem, 0, 0, W, H, RGB(255, 255, 255));
    DrawLabel(mem, g_fontUI, C_INK, g_chartKind ? L"折线图" : L"柱状图",
              40, 26, 400, 26, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    ChartPaintWin(mem, 20, 60, W - 40, H - 100, g_chartKind);
    SelectObject(mem, ob);

    wchar_t path[MAX_PATH];
    if (g_sheetFile[0])
    {
        wcscpy_s(path, MAX_PATH, g_sheetFile);
        wchar_t *dot = wcsrchr(path, L'.');
        wchar_t *bs = wcsrchr(path, L'\\');
        if (dot && (!bs || dot > bs)) *dot = 0;
        lstrcatW(path, L"-图表.png");
    }
    else
    {
        wcscpy_s(path, MAX_PATH, L"图表");
        lstrcatW(path, L".png");
    }

    unsigned char *rgba = (unsigned char *)malloc((size_t)W * H * 4);
    if (rgba)
    {
        unsigned char *s = (unsigned char *)bits;
        for (int i = 0; i < W * H; i++)
        {
            rgba[i * 4 + 0] = s[i * 4 + 2];
            rgba[i * 4 + 1] = s[i * 4 + 1];
            rgba[i * 4 + 2] = s[i * 4 + 0];
            rgba[i * 4 + 3] = 255;
        }
        unsigned char *out = NULL;
        int outN = 0;
        if (PngEncodeRGBA(rgba, W, H, &out, &outN) && out)
        {
            HANDLE hf = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            if (hf != INVALID_HANDLE_VALUE)
            {
                DWORD wr = 0;
                WriteFile(hf, out, outN, &wr, NULL);
                CloseHandle(hf);
                wchar_t msg[MAX_PATH + 60];
                wcscpy_s(msg, MAX_PATH + 60, L"图已存成 ");
                lstrcatW(msg, path);
                MessageBoxW(g_main, msg, L"导出 PNG", MB_ICONINFORMATION);
            }
            free(out);
        }
        free(rgba);
    }
    DeleteObject(bmp);
    DeleteDC(mem);
}

static BOOL ChartClick(int mx, int my)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int bx, by;
    ChartButtons(rc.right, rc.bottom, &bx, &by);
    for (int i = 0; i < 4; i++)
    {
        if (mx >= bx + i * 102 && mx < bx + i * 102 + 92 && my >= by && my < by + 26)
        {
            if (i == 0) g_chartKind = 0;
            else if (i == 1) g_chartKind = 1;
            else if (i == 2) ChartExportPngWin();
            else g_chartOn = 0;
            return 1;
        }
    }
    g_chartOn = 0;
    return 1;
}
static void ShAfterEdit(void)
{
    QRefRecalc(&g_sheet);          /* 1.2：编辑后重算公式 */
    if (g_sheet.ce > QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc))
        g_sheet.ce = QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc);
    ShImgClear();                 /* 格子内容动了，缓存的解码图作废 */
    ShEnsureVisible();
    InvalidateRect(g_main, NULL, FALSE);
}

static void ShInsertImageFile(const wchar_t *path)
{
    int n = 0;
    unsigned char *raw = SlReadFileBytes(path, &n);
    if (!raw)
    {
        MessageBoxW(g_main, L"这张图片读不进来（文件太大或格式不支持）。",
                    L"Quiddre Officer", MB_ICONWARNING);
        return;
    }
    if (!QRefSetCellImage(&g_sheet, g_sheet.cr, g_sheet.cc, raw, n))
    {
        MessageBoxW(g_main, L"这一格放不下这张图片。", L"Quiddre Officer", MB_ICONWARNING);
        free(raw);
        return;
    }
    /* 行自动长高：按列宽等比算，图片整张能看见 */
    int iw = 0, ih = 0;
    IWICBitmapSource *src = ImgDecode(raw, n, &iw, &ih);
    if (src) src->lpVtbl->Release(src);
    if (iw > 0 && ih > 0)
    {
        int aw = ShColW(g_sheet.cc) - 8;
        if (aw < 40) aw = 40;
        int want = (int)((double)aw * ih / iw) + 8;
        if (want > 600) want = 600;
        QRefSetRowH(&g_sheet, g_sheet.cr, want);
    }
    free(raw);
    ShAfterEdit();
}

static void ShMove(int dr, int dc)
{
    int r = g_sheet.cr + dr, c = g_sheet.cc + dc;
    if (r < 0) r = 0;
    if (r >= g_sheet.rows) r = g_sheet.rows - 1;
    if (c < 0) c = 0;
    if (c >= g_sheet.cols) c = g_sheet.cols - 1;
    if (r != g_sheet.cr)
    {
        g_sheet.cr = r;
        if (g_sheet.ce > QRefCellLen(&g_sheet, r, c)) g_sheet.ce = QRefCellLen(&g_sheet, r, c);
    }
    if (c != g_sheet.cc)
    {
        g_sheet.cc = c;
        if (g_sheet.ce > QRefCellLen(&g_sheet, r, c)) g_sheet.ce = QRefCellLen(&g_sheet, r, c);
    }
    g_caretOn = 1;
    ShAfterEdit();
}

static void ShJump(BOOL back)
{
    int idx = g_sheet.cr * g_sheet.cols + g_sheet.cc + (back ? -1 : 1);
    if (idx < 0) idx = 0;
    if (idx >= g_sheet.rows * g_sheet.cols) idx = g_sheet.rows * g_sheet.cols - 1;
    g_sheet.cr = idx / g_sheet.cols;
    g_sheet.cc = idx % g_sheet.cols;
    g_sheet.ce = 0;
    ShAfterEdit();
}

static void ShCopy(BOOL cut)
{
    const wchar_t *t = QRefCell(&g_sheet, g_sheet.cr, g_sheet.cc);
    int n = QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc);
    if (!OpenClipboard(g_main)) return;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, ((size_t)n + 1) * sizeof(wchar_t));
    if (h)
    {
        wchar_t *p = (wchar_t *)GlobalLock(h);
        if (p) { memcpy(p, t, (size_t)n * sizeof(wchar_t)); p[n] = 0; GlobalUnlock(h); }
        SetClipboardData(CF_UNICODETEXT, h);
    }
    CloseClipboard();
    if (cut)
    {
        QRefSetCell(&g_sheet, g_sheet.cr, g_sheet.cc, L"");
        g_sheet.ce = 0;
        ShAfterEdit();
    }
}

/* 粘一坨：按换行/制表切块，从当前格铺开 */
static void ShPaste(void)
{
    if (!OpenClipboard(g_main)) return;
    HGLOBAL h = GetClipboardData(CF_UNICODETEXT);
    if (!h) { CloseClipboard(); return; }
    const wchar_t *src = (const wchar_t *)GlobalLock(h);
    if (!src) { CloseClipboard(); return; }

    int r = g_sheet.cr, c0 = g_sheet.cc;
    int c = c0;
    const wchar_t *p = src;
    while (*p)
    {
        while (*p == L'\r' || *p == L'\n')
        {
            if (*p == L'\r' && p[1] == L'\n') p++;
            p++;
            r++;
            c = c0;
        }
        if (!*p) break;
        const wchar_t *e = p;
        while (*e && *e != L'\t' && *e != L'\r' && *e != L'\n') e++;

        while (r >= g_sheet.rows) { if (QRefAddRow(&g_sheet, g_sheet.rows - 1) < 0) break; }
        while (c >= g_sheet.cols) { if (QRefAddCol(&g_sheet, g_sheet.cols - 1) < 0) break; }

        if (r < g_sheet.rows && c < g_sheet.cols)
        {
            wchar_t *tmp = (wchar_t *)malloc(((size_t)(e - p) + 1) * sizeof(wchar_t));
            if (tmp)
            {
                memcpy(tmp, p, (size_t)(e - p) * sizeof(wchar_t));
                tmp[e - p] = 0;
                QRefSetCell(&g_sheet, r, c, tmp);
                free(tmp);
            }
        }
        if (*e == L'\t') { c++; p = e + 1; }
        else p = e;
    }
    GlobalUnlock(h);
    CloseClipboard();
    g_sheet.dirty = 1;
    ShAfterEdit();
}

/* 3.3：修订开时，动过的格子打「新增」标记 */
static void ShTouch(void)
{
    if (!QRefTrack(&g_sheet)) return;
    if (QRefCellRev(&g_sheet, g_sheet.cr, g_sheet.cc) == 2) return;
    QRefRevMark(&g_sheet, g_sheet.cr, g_sheet.cc, 1);
}

static void ShChar(wchar_t ch)
{
    wchar_t s[2] = { ch, 0 };
    QRefInsert(&g_sheet, g_sheet.cr, g_sheet.cc, g_sheet.ce, s, 1);
    g_sheet.ce++;
    ShTouch();
    g_caretOn = 1;
    ShAfterEdit();
}

static void ShBackspace(void)
{
    if (g_sheet.ce > 0)
    {
        QRefErase(&g_sheet, g_sheet.cr, g_sheet.cc, g_sheet.ce - 1, 1);
        g_sheet.ce--;
        ShTouch();
        ShAfterEdit();
    }
    else if (g_sheet.cc > 0 || g_sheet.cr > 0)
    {
        ShJump(TRUE);
        g_sheet.ce = QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc);
        ShAfterEdit();
    }
}

static void ShDelete(void)
{
    if (g_sheet.ce < QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc))
    {
        QRefErase(&g_sheet, g_sheet.cr, g_sheet.cc, g_sheet.ce, 1);
        ShTouch();
        ShAfterEdit();
    }
}

static void PaintMain(void)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(g_main, &ps);
    RECT rc;
    GetClientRect(g_main, &rc);

    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ ob = SelectObject(mem, bmp);

    FillBox(mem, 0, 0, rc.right, rc.bottom, C_PAPER);

    if (g_pageTab == 1 || g_pageTab == 2)
    {
        if (g_pageTab == 1)
        {
            DrawSheet(mem, rc.right, rc.bottom);
            if (g_chartOn) ChartPanelWin(mem, rc.right, rc.bottom);
        }
        else DrawSlides(mem, rc.right, rc.bottom);
        PaintTitle(mem, rc.right);
        PaintTabs(mem, rc.right);
        PaintRibbon(mem, rc.right);
        PaintStatus(mem, rc.right, rc.bottom);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(g_main, &ps);
        return;
    }

    /* 桌面区：只画两栏之间的画布 */
    for (int i = 0; i < g_lay.n; i++)
    {
        RECT pr;
        PageRect(i, &pr);
        if (pr.bottom < TOP_H || pr.top > rc.bottom - STATUS_H) continue;
        FillBox(mem, pr.left + 3, pr.top + 4, pr.right - pr.left, pr.bottom - pr.top, RGB(228, 223, 211));
        DrawPageTo(mem, i, pr);
        if (i + 1 < g_lay.n)
        {
            wchar_t gap[32];
            wsprintfW(gap, L"第 %d 页", i + 2);
            DrawLabel(mem, g_fontTiny, C_INK3, L"·",
                      pr.left, pr.bottom + 4, pr.right - pr.left, PAGE_GAP - 6,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            (void)gap;
        }
    }

    DrawCaret(mem);

    PaintLeftBar(mem, TOP_H, rc.bottom - STATUS_H);
    PaintRightBar(mem, TOP_H, rc.bottom - STATUS_H, rc.right);
    PaintTitle(mem, rc.right);
    PaintTabs(mem, rc.right);
    PaintRibbon(mem, rc.right);
    PaintStatus(mem, rc.right, rc.bottom);

    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);

    SelectObject(mem, ob);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(g_main, &ps);
}

/* ---------- 文件 ---------- */

static int g_pickIdx = 1;

static BOOL PickPath(BOOL save, const wchar_t *filter, const wchar_t *defExt, wchar_t *out)
{
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = out;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = defExt;
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    {
        BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
        g_pickIdx = ok ? (int)ofn.nFilterIndex : 1;
        return ok;
    }
}

/* 2.9.5：另存为对话框里文件名不带后缀时，按「当前选中的过滤器」补后缀，
   而不是一律补第一个过滤器的默认后缀——否则选了「WPS 表格」却存成 .qref。 */
static BOOL PathHasExt(const wchar_t *p)
{
    const wchar_t *b = p;
    int i;
    for (i = 0; p[i]; i++)
        if (p[i] == L'\\' || p[i] == L'/' || p[i] == L':') b = p + i + 1;
    for (i = 0; b[i]; i++)
        if (b[i] == L'.') return TRUE;
    return FALSE;
}

static void ApplyPickExt(wchar_t *path, const wchar_t *filter, int idx)
{
    if (!path[0] || !filter || idx < 1 || PathHasExt(path)) return;
    const wchar_t *p = filter;
    for (int k = 1; k < idx && *p; k++)      /* 跳到第 idx 组：标签 \0 通配 \0 */
    {
        while (*p) p++;
        p++;
        while (*p) p++;
        p++;
    }
    while (*p) p++;                            /* 跳过本组标签 */
    p++;                                       /* 跨过标签与通配之间的 \0 */
    if (!*p) return;                           /* 过滤器到头 */
    const wchar_t *dot = NULL, *s;
    for (s = p; *s && *s != L';'; s++)
        if (*s == L'.') dot = s;
    if (!dot || dot + 1 >= s) return;          /* *.* 之类不补 */
    int n = (int)(s - dot);
    if (n < 2 || n > 15) return;
    wchar_t ext[16];
    for (int i = 0; i < n; i++) ext[i] = dot[i];
    ext[n] = 0;
    int L = lstrlenW(path);
    if (L + n >= MAX_PATH) return;
    lstrcpynW(path + L, ext, n + 1);
}

/* 2.9.5：三个「另存为」对话框的过滤器，抽出来做成常量，自检时复用同一份 */
static const wchar_t *FILTER_DOC_SAVE =
    L"Quiddre 文档 (*.qrof)\0*.qrof\0"
    L"WPS 文字 (*.wps;*.wpt)\0*.wps;*.wpt\0"
    L"Word 文档 (*.docx)\0*.docx\0"
    L"ODF 文档 (*.odt)\0*.odt\0EPUB 电子书 (*.epub)\0*.epub\0"
    L"RTF 文档 (*.rtf)\0*.rtf\0"
    L"OFD 版式文件 (*.ofd)\0*.ofd\0"
    L"UOF 流式文档 (*.uof;*.uot;*.uof3;*.uot3)\0*.uof;*.uot;*.uof3;*.uot3\0"
    L"HTML 网页 (*.html)\0*.html\0"
    L"纯文本 (*.txt)\0*.txt\0";
static const wchar_t *FILTER_SHEET_SAVE =
    L"Qref 表格 (*.qref)\0*.qref\0"
    L"WPS 表格 (*.et;*.ett)\0*.et;*.ett\0"
    L"Excel 工作簿 (*.xlsx)\0*.xlsx\0";
static const wchar_t *FILTER_DECK_SAVE =
    L"QRSL 幻灯片 (*.qrsl)\0*.qrsl\0"
    L"WPS 演示 (*.dps;*.dpt)\0*.dps;*.dpt\0"
    L"PowerPoint (*.pptx)\0*.pptx\0";

static BOOL EndsEx(const wchar_t *s, const wchar_t *suf)
{
    int ls = lstrlenW(s), lf = lstrlenW(suf);
    if (lf > ls) return FALSE;
    return lstrcmpiW(s + ls - lf, suf) == 0;
}

static BOOL EndsWithI(const wchar_t *s, const wchar_t *suffix)
{
    /* WPS Office 从 2005 年起，.wps / .et / .dps 与 doc / xls / ppt 是同一套
       二进制（模板 .wpt / .ett / .dpt 同理），扩展名当别名处理即可。 */
    if (EndsEx(s, suffix)) return TRUE;
    if (!lstrcmpiW(suffix, L".doc")) return EndsEx(s, L".wps") || EndsEx(s, L".wpt");
    if (!lstrcmpiW(suffix, L".xls")) return EndsEx(s, L".et")  || EndsEx(s, L".ett");
    if (!lstrcmpiW(suffix, L".ppt")) return EndsEx(s, L".dps") || EndsEx(s, L".dpt");
    return FALSE;
}

static void SetTitle(void)
{
    const wchar_t *f = (g_pageTab == 1) ? g_sheetFile : (g_pageTab == 2 ? g_deckFile : g_file);
    if (!f[0]) { SetWindowTextW(g_main, APP_NAME L" - 未命名"); return; }

    /* 标题只放文件名，完整路径留在状态栏 */
    const wchar_t *base = f;
    for (const wchar_t *p = f; *p; p++)
        if (*p == L'\\' || *p == L'/') base = p + 1;

    wchar_t buf[300];
    wsprintfW(buf, L"%s - %s", base, APP_NAME);
    SetWindowTextW(g_main, buf);
}

/* ---------- Qref 表格：模式切换与文件 ---------- */

static void SheetMode(int on)
{
    ShImgClear();
    if (on)
    {
        if (!g_sheetInited) { QRefInit(&g_sheet); g_sheetInited = 1; }
        g_pageTab = 1;
        if (!TabEnabled(g_activeTab)) g_activeTab = TAB_TBL;
        ShowScrollBar(g_main, SB_VERT, FALSE);
    }
    else
    {
        g_pageTab = 0;
        g_activeTab = TAB_HOME;
        ShowScrollBar(g_main, SB_VERT, TRUE);
        Relayout();
    }
    LayoutRibbon();
    SetTitle();
    InvalidateRect(g_main, NULL, TRUE);
}

static void SheetNew(void)
{
    SheetMode(1);
    WpsForgetSheet();   /* 2.9.5：新建表格，别再沿用上一份 .et 的容器 */
    QRefReset(&g_sheet, 24, 8);
    g_sheetFile[0] = 0;
    g_sheetScroll = 0;
    g_sheetScrollX = 0;
    SetTitle();
    InvalidateRect(g_main, NULL, TRUE);
}

static void SheetOpen(void)
{
    wchar_t path[MAX_PATH] = L"";
    if (!PickPath(FALSE, L"Qref 表格 (*.qref)\0*.qref\0Excel 工作簿 (*.xlsx;*.xls;*.xlsb)\0*.xlsx;*.xls;*.xlsb\0所有文件\0*.*\0",
                  L"qref", path)) return;

    if (OFKind(path) == OO_XLSX)
    {
        QRef tmp;
        QRefInit(&tmp);
        if (!OFSheetOpen(&tmp, path))
        {
            QRefFree(&tmp);
            MessageBoxW(g_main, L"这个 .xlsx 读不出来。\n\n只能读第一个工作表，2000 行 × 32 列以内。",
                        APP_NAME, MB_ICONWARNING);
            return;
        }
        if (g_sheetInited) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInited = 1;
        lstrcpynW(g_sheetFile, path, MAX_PATH);
        g_sheetScroll = 0;
        g_sheetScrollX = 0;
        SheetMode(1);
        if (OOXlsxWasShared())
            MessageBoxW(g_main, L"这份原来是 Excel 共享工作簿。\n\n本软件按普通工作簿读写，重存后共享关系和「合并工作簿」的修订会断开。要保留共享，请在 Excel 里重新开启共享工作簿。",
                        APP_NAME, MB_ICONINFORMATION);
        if (OOXlsxWasThreaded())
            MessageBoxW(g_main, L"这份用的是 Excel 365 的线程批注。\n\n本软件把每条（含回复）都按普通批注摊平显示，回复关系会丢；重存成 .xlsx 后也不再是线程批注。",
                        APP_NAME, MB_ICONINFORMATION);
        return;
    }

    QRef tmp;
    QRefInit(&tmp);
    if (!QRefLoad(&tmp, path))
    {
        QRefFree(&tmp);
        MessageBoxW(g_main, L"这个 .qref 读不出来。\n\n只认 QREF 格式；文件坏了或不是 Qref 存的都会这样。",
                    APP_NAME, MB_ICONWARNING);
        return;
    }
    if (g_sheetInited) QRefFree(&g_sheet);
    g_sheet = tmp;
    g_sheetInited = 1;
    lstrcpynW(g_sheetFile, path, MAX_PATH);
    g_sheetScroll = 0;
    g_sheetScrollX = 0;
    SheetMode(1);
}

/* 3.7：目标格式装不下修订 / 一格多条批注时，存完把话说清 */
static BOOL ReviewAtRisk(void)
{
    if (QRefRevCount(&g_sheet) > 0) return TRUE;
    int ncm = g_sheet.ncmt > 512 ? 512 : g_sheet.ncmt;
    for (int i = 0; i < ncm; i++)
        if (QRefCmtCountAt(&g_sheet, g_sheet.cmts[i].r, g_sheet.cmts[i].c) > 1) return TRUE;
    return FALSE;
}

static void SheetSave(void)
{
    wchar_t path[MAX_PATH];
    const wchar_t *defExt = L"qref";
    if (g_sheetFile[0])
    {
        lstrcpynW(path, g_sheetFile, MAX_PATH);
        if (EndsWithI(g_sheetFile, L".xlsx")) defExt = L"xlsx";
    }
    else
    {
        if (!PickPath(TRUE, FILTER_SHEET_SAVE, L"", path)) return;
        ApplyPickExt(path, FILTER_SHEET_SAVE, g_pickIdx);   /* 2.9.5：后缀跟着选中的过滤器走 */
    }

    if (IsImportOnly(path))
    {
        MessageBoxW(g_main, L"这个格式是只读导入（StarOffice 1.x / Lotus 1-2-3）。改完请用「另存为」存成 .xlsx / .qref。",
                    APP_NAME, MB_ICONWARNING);
        return;
    }
    if (EndsEx(path, L".et") || EndsEx(path, L".ett"))   /* 2.9：WPS 表格存回原容器 */
    {
        BakUpW(path);
        if (!WpsSheetSave(&g_sheet, path))
        {
            MessageBoxW(g_main, L"写不回 .et：要么文件被 WPS 占着，要么里面是 WPS 私有二进制包（只读）。改完请「另存为」.xlsx 或 .qref。", APP_NAME, MB_ICONWARNING);
            return;
        }
        lstrcpynW(g_sheetFile, path, MAX_PATH);
        g_sheet.dirty = 0;
        SetTitle();
        InvalidateRect(g_main, NULL, TRUE);
        if (ReviewAtRisk())
            MessageBoxW(g_main, L"已存回 .et（容器不变）。WPS 的二进制容器放不下修订和一格多条批注，只保住了内容；要留住审阅信息请存 .xlsx / .ods / .qref。", APP_NAME, MB_ICONINFORMATION);
        return;
    }
    if (EndsWithI(path, L".xls") || EndsWithI(path, L".xlt") || EndsWithI(path, L".xlsb"))
    {
        BakUpW(path);
        BOOL sok = (EndsWithI(path, L".xls") || EndsWithI(path, L".xlt")) ? (XlsWrite(&g_sheet, path) ? TRUE : FALSE)
                                             : (XlsbWrite(&g_sheet, path) ? TRUE : FALSE);
        if (!sok) { MessageBoxW(g_main, L"写回原格式失败，看看文件是不是被 Excel 占着。", APP_NAME, MB_ICONERROR); return; }
        lstrcpynW(g_sheetFile, path, MAX_PATH);
        g_sheet.dirty = 0;
        SetTitle();
        InvalidateRect(g_main, NULL, TRUE);
        if (ReviewAtRisk())
            MessageBoxW(g_main, EndsWithI(path, L".xlsb")
                ? L"已存回 .xlsb。这个格式放不下修订和一格多条批注，只保住了内容；要留住审阅信息请存 .xlsx / .ods / .qref。"
                : L"已存回 .xls。这个老格式放不下修订和一格多条批注，只保住了内容；要留住审阅信息请存 .xlsx / .ods / .qref。",
                APP_NAME, MB_ICONINFORMATION);
        return;
    }
    if (!OFSheetSave(&g_sheet, path))
    {
        MessageBoxW(g_main, L"无法写入文件。", APP_NAME, MB_ICONERROR);
        return;
    }
    lstrcpynW(g_sheetFile, path, MAX_PATH);
    g_sheet.dirty = 0;
    SetTitle();
    InvalidateRect(g_main, NULL, TRUE);
}

static void DoExportXlsx(void)
{
    wchar_t path[MAX_PATH] = L"未命名.xlsx";
    if (!PickPath(TRUE, L"Excel 工作簿 (*.xlsx;*.xls;*.xlsb)\0*.xlsx;*.xls;*.xlsb\0", L"xlsx", path)) return;
    if (!OFSheetSave(&g_sheet, path))
        MessageBoxW(g_main, L"写 .xlsx 失败，看看是不是被 Excel / WPS 占着。", APP_NAME, MB_ICONERROR);
}

static void SheetExportTxt(void)
{
    wchar_t path[MAX_PATH] = L"未命名.txt";
    if (!PickPath(TRUE, L"制表符文本 (*.txt)\0*.txt\0", L"txt", path)) return;
    if (!QRefTxtSave(&g_sheet, path))
        MessageBoxW(g_main, L"无法写入文件。", APP_NAME, MB_ICONERROR);
}

/* QRSL 幻灯片视图与文件层（QSl 模型之外的全部窗口逻辑） */
#include "slwin.h"

/* QRDM 图表视图（2.4：思维导图 / 流程图，独立窗口） */
#include "diawin.h"

/* 把当前幻灯片刻录成 .pptx */
static void DoExportPptx(void)
{
    wchar_t path[MAX_PATH] = L"未命名.pptx";
    if (!PickPath(TRUE, L"PowerPoint (*.pptx;*.ppt)\0*.pptx;*.ppt\0", L"pptx", path)) return;
    if (!OFDeckSave(&g_deck, path))
        MessageBoxW(g_main, L"写 .pptx 失败，看看是不是被 PowerPoint 占着。", APP_NAME, MB_ICONERROR);
}

static void DoNew(void)
{
    if (g_pageTab == 1) { SheetNew(); return; }
    if (g_pageTab == 2) { SlideNew(); return; }
    ImgCacheClear();
    QDocClear(&g_doc);
    WpsForgetDoc();   /* 2.9.5：新建文档，另存为 .wpt/.wps 时按 Word 97 写，不沿用上一份的壳 */
    while (g_nundo > 0) { QDoc *d = g_undo[--g_nundo]; QDocFree(d); free(d); }
    g_file[0] = 0;
    g_zoomUI = 1.0;
    SetTitle();
    Relayout();
    g_scroll = 0;
    UpdateScrollbar();
    InvalidateRect(g_main, NULL, FALSE);
}

/* 2.2：表格侧新后缀（SYLK / DIF / dBASE / StarOffice Calc / Lotus） */
static BOOL IsSheet22(const wchar_t *p)
{
    return EndsWithI(p, L".slk") || EndsWithI(p, L".dif") || EndsWithI(p, L".dbf") ||
           EndsWithI(p, L".sxc") || EndsWithI(p, L".wk1") || EndsWithI(p, L".wk3") ||
           EndsWithI(p, L".123");
}

/* 2.2：只读导入的格式，存回去要拦住，不然会把自家格式写进别人的容器 */
static BOOL IsImportOnly(const wchar_t *p)
{
    return EndsWithI(p, L".sxw") || EndsWithI(p, L".sxc") || EndsWithI(p, L".sxi") ||
           EndsWithI(p, L".wk1") || EndsWithI(p, L".wk3") || EndsWithI(p, L".123");
}

static BOOL LoadAny(const wchar_t *path);

static void DoOpen(void)
{
    if (g_pageTab == 1) { SheetOpen(); return; }
    if (g_pageTab == 2) { SlideOpen(); return; }

    wchar_t path[MAX_PATH] = L"";
    const wchar_t *filter = L"Quiddre 文档 (*.qrof)\0*.qrof\0Qref 表格 (*.qref)\0*.qref\0"
                            L"QRSL 幻灯片 (*.qrsl)\0*.qrsl\0"
                            L"QRDM 图表 (*.qrdm)\0*.qrdm\0"
                            L"Word 文档 (*.docx;*.doc)\0*.docx;*.doc\0"
                            L"Excel 工作簿 (*.xlsx;*.xls;*.xlsb)\0*.xlsx;*.xls;*.xlsb\0"
                            L"PowerPoint (*.pptx;*.ppt)\0*.pptx;*.ppt\0"
                            L"Markdown (*.md)\0*.md;*.markdown\0"
                            L"CSV / TSV (*.csv;*.tsv)\0*.csv;*.tsv\0"
                            L"RTF 文档 (*.rtf)\0*.rtf\0PDF 文档 (*.pdf)\0*.pdf\0"
                            L"OFD 版式文件 (*.ofd)\0*.ofd\0"
                            L"HTML 网页 (*.html;*.htm)\0*.html;*.htm\0"
                            L"JSON 表格 (*.json)\0*.json\0"
                            L"纯文本 (*.txt)\0*.txt\0"
                            L"播放列表 (*.wpl)\0*.wpl\0"
                            L"ODF 文档 (*.odt;*.ods;*.odp)\0*.odt;*.ods;*.odp\0"
                            L"flat ODF (*.fodt;*.fods;*.fodp)\0*.fodt;*.fods;*.fodp\0"
                            L"单文件网页 (*.mht;*.mhtml)\0*.mht;*.mhtml\0"
                            L"Office 2003 XML (*.xml)\0*.xml\0"
                            L"EPUB 电子书 (*.epub)\0*.epub\0"
                            L"老写字板 (*.wri;*.prc)\0*.wri;*.prc\0"
                            L"UOF 流式文档 (*.uof;*.uot;*.uof3;*.uot3)\0*.uof;*.uot;*.uof3;*.uot3\0"
                            L"所有文件 (*.*)\0*.*\0";
    if (!PickPath(FALSE, filter, L"qrof", path)) return;
    if (!LoadAny(path))
        MessageBoxW(g_main, L"这个文件打不开。QROF / QREF / QRSL / DOCX / XLSX / PPTX / ODT / ODS / ODP / UOF / EPUB / WRI / PRC / MD / CSV / TSV / RTF / PDF / HTML / JSON / TXT 可以，老 .doc / .xls / .ppt / .xlsb 已支持（只读导入）。",
                    APP_NAME, MB_ICONWARNING);
}

/* 文件组那个「打开 DOCX」按钮：直接只挑 docx */
static void DoOpenDocx(void)
{
    wchar_t path[MAX_PATH] = L"";
    if (!PickPath(FALSE, L"Word 文档 (*.docx;*.doc)\0*.docx;*.doc\0所有文件 (*.*)\0*.*\0", L"docx", path)) return;
    if (!LoadAny(path))
        MessageBoxW(g_main, L"这个 .docx 打不开：要么文件坏了，要么里面用了我们还没解析的部件。",
                    APP_NAME, MB_ICONWARNING);
}

/* 存回原格式之前先留一份 .bak */
static void BakUpW(const wchar_t *path)
{
    wchar_t bak[MAX_PATH + 8];
    lstrcpynW(bak, path, MAX_PATH);
    wcscat_s(bak, MAX_PATH + 8, L".bak");
    CopyFileW(path, bak, FALSE);
}

static void DoSave(void)
{
    if (g_pageTab == 1) { SheetSave(); return; }
    if (g_pageTab == 2) { SlideSave(); return; }
    if (g_file[0] && IsImportOnly(g_file))
    {
        MessageBoxW(g_main, L"这个格式是只读导入（StarOffice 1.x / Lotus 1-2-3）。改完请用「另存为」存成 .docx / .qrof。",
                    APP_NAME, MB_ICONWARNING);
        return;
    }

    wchar_t path[MAX_PATH];
    lstrcpynW(path, g_file, MAX_PATH);
    if (!g_file[0])
    {
        if (!PickPath(TRUE, FILTER_DOC_SAVE, L"", path)) return;
        ApplyPickExt(path, FILTER_DOC_SAVE, g_pickIdx);   /* 2.9.5：后缀跟着选中的过滤器走 */
    }
    if (g_file[0]) BakUpW(path);
    BOOL wok;
    if (EndsEx(path, L".wps") || EndsEx(path, L".wpt")) wok = WpsDocSave(&g_doc, path) ? TRUE : FALSE;   /* 2.9：WPS 文字，容器不变 */
    else if (EndsWithI(path, L".doc") || EndsWithI(path, L".dot")) wok = DocWrite(&g_doc, path) ? TRUE : FALSE;   /* 2.2：模板容器同 .doc */
    else if (EndsWithI(path, L".wri")) wok = WriSave(&g_doc, path) ? TRUE : FALSE;
    else if (EndsWithI(path, L".prc") || EndsWithI(path, L".pdb")) wok = PrcSave(&g_doc, path) ? TRUE : FALSE;
    else if (EndsWithI(path, L".pdf")) wok = ExportPdfFile(path) ? TRUE : FALSE;
    else if (EndsWithI(path, L".ofd")) wok = OfdSave(&g_doc, path) ? TRUE : FALSE;
    else wok = OFDocSave(&g_doc, path) ? TRUE : FALSE;
    if (!wok)
    {
        if (EndsEx(path, L".wps") || EndsEx(path, L".wpt"))
            MessageBoxW(g_main, L"这个 .wps/.wpt 里是 WPS 私有二进制包，只读；改完请用「另存为」存成 .docx 或 .qrof。",
                        APP_NAME, MB_ICONWARNING);
        else
            MessageBoxW(g_main, L"无法写入文件。", APP_NAME, MB_ICONERROR);
        return;
    }
    lstrcpynW(g_file, path, MAX_PATH);
    SetTitle();
}

static void DoExportDocx(void)
{
    wchar_t path[MAX_PATH] = L"未命名.docx";
    if (!PickPath(TRUE, L"Word 文档 (*.docx;*.doc)\0*.docx;*.doc\0", L"docx", path)) return;
    if (!OFDocSave(&g_doc, path))
        MessageBoxW(g_main, L"写 .docx 失败，看看是不是被 Office / WPS 占着。", APP_NAME, MB_ICONERROR);
}

static void DoExportQrof(void)
{
    wchar_t path[MAX_PATH] = L"未命名.qrof";
    if (!PickPath(TRUE, L"Quiddre 文档 (*.qrof)\0*.qrof\0", L"qrof", path)) return;
    if (!QrofSave(&g_doc, path)) MessageBoxW(g_main, L"无法写入文件。", APP_NAME, MB_ICONERROR);
}

static void DoExportTxt(void)
{
    wchar_t path[MAX_PATH] = L"未命名.txt";
    if (!PickPath(TRUE, L"纯文本 UTF-8 (*.txt)\0*.txt\0纯文本 GBK (*.txt)\0*.txt\0", L"txt", path)) return;
    if (!TxtSaveEnc(&g_doc, path, g_pickIdx == 2 ? TXT_GBK : TXT_UTF8))
        MessageBoxW(g_main, L"无法写入文件。", APP_NAME, MB_ICONERROR);
}

/* ---------- RTF 桥 ---------- */

static BOOL ImportRtf(const wchar_t *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    SetWindowTextW(g_rtf, L"");
    StreamCtx ctx = { h };
    EDITSTREAM es;
    ZeroMemory(&es, sizeof(es));
    es.dwCookie = (DWORD_PTR)&ctx;
    es.pfnCallback = InStream;
    SendMessageW(g_rtf, EM_STREAMIN, SF_RTF, (LPARAM)&es);
    CloseHandle(h);

    int len = GetWindowTextLengthW(g_rtf);
    if (len <= 0) return FALSE;
    wchar_t *txt = (wchar_t *)malloc((size_t)(len + 1) * sizeof(wchar_t));
    GetWindowTextW(g_rtf, txt, len + 1);

    QDocClear(&g_doc);

    int i = 0, parIdx = 0;
    while (1)
    {
        int j = i;
        while (j < len && txt[j] != L'\r') j++;

        if (parIdx > 0) QDocSplitPara(&g_doc);

        /* 段落属性 */
        CHARRANGE cr;
        cr.cpMin = i;
        cr.cpMax = j;
        SendMessageW(g_rtf, EM_EXSETSEL, 0, (LPARAM)&cr);
        PARAFORMAT2 pf;
        ZeroMemory(&pf, sizeof(pf));
        pf.cbSize = sizeof(pf);
        SendMessageW(g_rtf, EM_GETPARAFORMAT, 0, (LPARAM)&pf);

        int align = 0;
        if (pf.wAlignment == PFA_CENTER) align = 1;
        else if (pf.wAlignment == PFA_RIGHT) align = 2;
        int line = pf.bLineSpacingRule;
        if (line > 2) line = 0;
        int indent = pf.dxOffset > 0 ? 1 : 0;

        int startPos = g_doc.pos;
        int k = i;
        while (k < j)
        {
            CHARRANGE c1;
            c1.cpMin = k;
            c1.cpMax = k + 1;
            SendMessageW(g_rtf, EM_EXSETSEL, 0, (LPARAM)&c1);
            CHARFORMAT2W cf;
            ZeroMemory(&cf, sizeof(cf));
            cf.cbSize = sizeof(cf);
            SendMessageW(g_rtf, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);

            int size = cf.yHeight / 20;
            if (size < 6 || size > 72) size = 12;
            int bold = (cf.dwEffects & CFE_BOLD) ? 1 : 0;
            int under = (cf.dwEffects & CFE_UNDERLINE) ? 1 : 0;

            int e = k + 1;
            while (e < j)
            {
                CHARRANGE c2;
                c2.cpMin = e;
                c2.cpMax = e + 1;
                SendMessageW(g_rtf, EM_EXSETSEL, 0, (LPARAM)&c2);
                CHARFORMAT2W cf2;
                ZeroMemory(&cf2, sizeof(cf2));
                cf2.cbSize = sizeof(cf2);
                SendMessageW(g_rtf, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf2);
                int s2 = cf2.yHeight / 20;
                if (s2 < 6 || s2 > 72) s2 = 12;
                if (s2 != size) break;
                if (((cf2.dwEffects & CFE_BOLD) ? 1 : 0) != bold) break;
                if (((cf2.dwEffects & CFE_UNDERLINE) ? 1 : 0) != under) break;
                e++;
            }
            QDocInsert(&g_doc, txt + k, e - k, size, bold, under);
            k = e;
        }
        int endPos = g_doc.pos;
        QDocSetParaAttr(&g_doc, startPos, endPos, 0, align);
        QDocSetParaAttr(&g_doc, startPos, endPos, 1, line);
        QDocSetParaAttr(&g_doc, startPos, endPos, 2, indent);

        parIdx++;
        if (j >= len) break;
        i = j + 1;
    }

    free(txt);
    g_doc.pos = g_doc.anchor = 0;
    QDocSyncCaretFmt(&g_doc);
    g_fontIdx = 1; g_lineIdx = 0; g_indent = 0;
    return TRUE;
}

static BOOL ExportRtf(const wchar_t *path)
{
    SetWindowTextW(g_rtf, L"");

    for (int i = 0; i < g_doc.npar; i++)
    {
        const QPara *p = &g_doc.paras[i];
        int start = GetWindowTextLengthW(g_rtf);

        for (int j = 0; j < p->nrun; j++)
        {
            const QRun *r = &p->runs[j];
            if (r->kind != 0) continue;          /* 图片不随 RTF 走 */
            if (r->len <= 0) continue;
            int cp = GetWindowTextLengthW(g_rtf);
            CHARRANGE cr;
            cr.cpMin = cp;
            cr.cpMax = cp;
            SendMessageW(g_rtf, EM_EXSETSEL, 0, (LPARAM)&cr);

            CHARFORMAT2W cf;
            ZeroMemory(&cf, sizeof(cf));
            cf.cbSize = sizeof(cf);
            cf.dwMask = CFM_SIZE | CFM_BOLD | CFM_UNDERLINE | CFM_FACE | CFM_CHARSET;
            cf.yHeight = r->size * 20;
            cf.dwEffects = (r->bold ? CFE_BOLD : 0) | (r->under ? CFE_UNDERLINE : 0);
            cf.bCharSet = GB2312_CHARSET;
            lstrcpynW(cf.szFaceName, L"宋体", LF_FACESIZE);
            SendMessageW(g_rtf, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);

            wchar_t *tmp = (wchar_t *)malloc((size_t)(r->len + 1) * sizeof(wchar_t));
            memcpy(tmp, r->text, (size_t)r->len * sizeof(wchar_t));
            for (int k = 0; k < r->len; k++) if (tmp[k] == QCELL_CH) tmp[k] = L'\t';
            tmp[r->len] = 0;
            SendMessageW(g_rtf, EM_REPLACESEL, FALSE, (LPARAM)tmp);
            free(tmp);
        }

        CHARRANGE cr;
        cr.cpMin = start;
        cr.cpMax = GetWindowTextLengthW(g_rtf);
        SendMessageW(g_rtf, EM_EXSETSEL, 0, (LPARAM)&cr);

        PARAFORMAT2 pf;
        ZeroMemory(&pf, sizeof(pf));
        pf.cbSize = sizeof(pf);
        pf.dwMask = PFM_ALIGNMENT | PFM_LINESPACING | PFM_OFFSET;
        pf.wAlignment = (WORD)(p->align == 1 ? PFA_CENTER : (p->align == 2 ? PFA_RIGHT : PFA_LEFT));
        pf.bLineSpacingRule = (BYTE)p->line;
        pf.dxOffset = p->indent ? 480 : 0;
        SendMessageW(g_rtf, EM_SETPARAFORMAT, 0, (LPARAM)&pf);

        if (i + 1 < g_doc.npar)
        {
            int cp = GetWindowTextLengthW(g_rtf);
            CHARRANGE ce;
            ce.cpMin = cp;
            ce.cpMax = cp;
            SendMessageW(g_rtf, EM_EXSETSEL, 0, (LPARAM)&ce);
            SendMessageW(g_rtf, EM_REPLACESEL, FALSE, (LPARAM)L"\r");
        }
    }

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    StreamCtx ctx = { h };
    EDITSTREAM es;
    ZeroMemory(&es, sizeof(es));
    es.dwCookie = (DWORD_PTR)&ctx;
    es.pfnCallback = OutStream;
    SendMessageW(g_rtf, EM_STREAMOUT, SF_RTF, (LPARAM)&es);
    CloseHandle(h);
    return TRUE;
}

static void DoExportRtf(void)
{
    wchar_t path[MAX_PATH] = L"未命名.rtf";
    if (!PickPath(TRUE, L"RTF 文档 (*.rtf)\0*.rtf\0", L"rtf", path)) return;
    if (!RtfSave(&g_doc, path)) MessageBoxW(g_main, L"无法写入文件。", APP_NAME, MB_ICONERROR);
}

/* 1.0：一个后缀组里任一个算命中。OOXML 的变体（docm/dotx/xlsm/pptm…）与正体同构。 */
static BOOL ExtIn6(const wchar_t *path, const wchar_t *a, const wchar_t *b,
                   const wchar_t *c, const wchar_t *d, const wchar_t *e, const wchar_t *f)
{
    if (a && EndsWithI(path, a)) return TRUE;
    if (b && EndsWithI(path, b)) return TRUE;
    if (c && EndsWithI(path, c)) return TRUE;
    if (d && EndsWithI(path, d)) return TRUE;
    if (e && EndsWithI(path, e)) return TRUE;
    if (f && EndsWithI(path, f)) return TRUE;
    return FALSE;
}

/* 1.3：把扩展名换掉，老二进制只读导入后保存不碰原文件 */
static void ReplaceExt(const wchar_t *src, const wchar_t *newext, wchar_t *out)
{
    lstrcpynW(out, src, MAX_PATH);
    wchar_t *dot = wcsrchr(out, L'.');
    wchar_t *bar = wcsrchr(out, L'\\');
    if (dot && (!bar || dot > bar)) *dot = 0;
    lstrcatW(out, newext);
}

static BOOL LoadAny(const wchar_t *path)
{
    BOOL ok;
    wchar_t sp[MAX_PATH];
    lstrcpynW(sp, path, MAX_PATH);

    /* 2.9.5：每开一份文件先清掉 WPS 容器记忆，只有真认出 WPS 壳时才重新记住 */
    WpsForgetDoc();
    WpsForgetSheet();
    WpsForgetDeck();

    /* 2.4：QRDM 图表（思维导图 / 流程图）交给图表窗口 */
    if (EndsWithI(path, L".qrdm"))
        return DiaOpenPath(path);

    /* 2.5：FreeMind .mm / OPML / draw.io 只读导进图表窗口 */
    if (EndsWithI(path, L".mm") || EndsWithI(path, L".opml") || EndsWithI(path, L".drawio"))
        return DiaOpenPath(path);

    /* 1.4：Excel 二进制工作簿（.xlsb / BIFF12）只读导入 */
    if (EndsWithI(path, L".xlsb"))
    {
        QRef tmp;
        QRefInit(&tmp);
        if (!XlsbLoadPath(&tmp, path)) { QRefFree(&tmp); return FALSE; }
        if (g_sheetInited) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInited = 1;
        lstrcpynW(g_sheetFile, path, MAX_PATH);
        g_sheetScroll = 0;
        g_sheetScrollX = 0;
        SheetMode(1);
        SetTitle();
        return TRUE;
    }

    /* 2.9：WPS 表格（.et / .ett），先认容器再进对应解析器 */
    if (EndsEx(path, L".et") || EndsEx(path, L".ett"))
    {
        QRef tmp;
        QRefInit(&tmp);
        if (!WpsSheetLoad(&tmp, path)) { QRefFree(&tmp); return FALSE; }
        if (g_sheetInited) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInited = 1;
        lstrcpynW(g_sheetFile, path, MAX_PATH);
        g_sheetScroll = 0;
        g_sheetScrollX = 0;
        SheetMode(1);
        SetTitle();
        return TRUE;
    }

    /* 1.3：Excel 97-2003（.xls）只读导入 */
    if (EndsWithI(path, L".xls") || EndsWithI(path, L".xlt"))   /* 2.2：Excel 97-2003 模板 */
    {
        QRef tmp;
        QRefInit(&tmp);
        if (!OldBinLoadXls(&tmp, path)) { QRefFree(&tmp); return FALSE; }
        if (g_sheetInited) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInited = 1;
        lstrcpynW(g_sheetFile, path, MAX_PATH);
        g_sheetScroll = 0;
        g_sheetScrollX = 0;
        SheetMode(1);
        SetTitle();
        return TRUE;
    }

    /* 2.9：WPS 演示（.dps / .dpt） */
    if (EndsEx(path, L".dps") || EndsEx(path, L".dpt"))
    {
        QSl tmp;
        QSlInit(&tmp);
        if (!WpsDeckLoad(&tmp, path)) { QSlFree(&tmp); return FALSE; }
        if (g_deckInit) QSlFree(&g_deck);
        g_deck = tmp;
        g_deckInit = 1;
        lstrcpynW(g_deckFile, path, MAX_PATH);
        g_deck.cur = 0;
        g_deck.cb = 0;
        g_deck.care = 0;
        SlideMode(1);
        SetTitle();
        return TRUE;
    }

    /* 1.3：PowerPoint 97-2003（.ppt）只读导入 */
    if (EndsWithI(path, L".ppt") || EndsWithI(path, L".pot"))   /* 2.2：PowerPoint 97-2003 模板 */
    {
        QSl tmp;
        QSlInit(&tmp);
        if (!OldBinLoadPpt(&tmp, path)) { QSlFree(&tmp); return FALSE; }
        if (g_deckInit) QSlFree(&g_deck);
        g_deck = tmp;
        g_deckInit = 1;
        lstrcpynW(g_deckFile, path, MAX_PATH);
        g_deck.cur = 0;
        g_deck.cb = 0;
        g_deck.care = 0;
        SlideMode(1);
        SetTitle();
        return TRUE;
    }

    if (EndsWithI(path, L".qrsl"))
    {
        QSl tmp;
        QSlInit(&tmp);
        if (!QSlLoad(&tmp, path)) { QSlFree(&tmp); return FALSE; }
        if (g_deckInit) QSlFree(&g_deck);
        g_deck = tmp;
        g_deckInit = 1;
        lstrcpynW(g_deckFile, path, MAX_PATH);
        g_deck.cur = 0;
        g_deck.cb = 0;
        g_deck.care = 0;
        SlideMode(1);
        SetTitle();
        return TRUE;
    }

    if (EndsWithI(path, L".qref"))
    {
        QRef tmp;
        QRefInit(&tmp);
        if (!QRefLoad(&tmp, path)) { QRefFree(&tmp); return FALSE; }
        if (g_sheetInited) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInited = 1;
        lstrcpynW(g_sheetFile, path, MAX_PATH);
        g_sheetScroll = 0;
        g_sheetScrollX = 0;
        SheetMode(1);
        return TRUE;
    }

    if (EndsWithI(path, L".json"))
    {
        QRef tmp;
        QRefInit(&tmp);
        if (!JsonLoadSheet(&tmp, path)) { QRefFree(&tmp); return FALSE; }
        if (g_sheetInited) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInited = 1;
        lstrcpynW(g_sheetFile, path, MAX_PATH);
        g_sheetScroll = 0;
        g_sheetScrollX = 0;
        SheetMode(1);
        return TRUE;
    }

    if (EndsWithI(path, L".csv") || EndsWithI(path, L".tsv"))
    {
        QRef tmp;
        QRefInit(&tmp);
        if (!QCsvLoad(&tmp, path, QCsvSepFor(path))) { QRefFree(&tmp); return FALSE; }
        if (g_sheetInited) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInited = 1;
        lstrcpynW(g_sheetFile, path, MAX_PATH);
        g_sheetScroll = 0;
        g_sheetScrollX = 0;
        SheetMode(1);
        return TRUE;
    }

    if (ExtIn6(path, L".xlsx", L".xlsm", L".xltx", L".xltm", L".ods", L".fods") ||
        EndsWithI(path, L".xlam") || IsSheet22(path) ||
        (EndsWithI(path, L".xml") && XmlProbe(path) == 2))
    {
        QRef tmp;
        QRefInit(&tmp);
        if (!OFSheetOpen(&tmp, path)) { QRefFree(&tmp); return FALSE; }
        int sharedWb = OOXlsxWasShared();
        int threadedWb = OOXlsxWasThreaded();
        if (g_sheetInited) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInited = 1;
        lstrcpynW(g_sheetFile, path, MAX_PATH);
        g_sheetScroll = 0;
        g_sheetScrollX = 0;
        SheetMode(1);
        if (sharedWb && EndsWithI(path, L".xlsx"))
            MessageBoxW(g_main, L"这份原来是 Excel 共享工作簿。\n\n本软件按普通工作簿读写，重存后共享关系和「合并工作簿」的修订会断开。要保留共享，请在 Excel 里重新开启共享工作簿。",
                        APP_NAME, MB_ICONINFORMATION);
        if (threadedWb)
            MessageBoxW(g_main, L"这份用的是 Excel 365 的线程批注。\n\n本软件把每条（含回复）都按普通批注摊平显示，回复关系会丢；重存成 .xlsx 后也不再是线程批注。",
                        APP_NAME, MB_ICONINFORMATION);
        return TRUE;
    }

    if (ExtIn6(path, L".pptx", L".pptm", L".potx", L".potm", L".ppsx", L".ppsm") ||
        ExtIn6(path, L".ppam", L".sldx", L".sldm", NULL, NULL, NULL) ||
        EndsWithI(path, L".odp") || EndsWithI(path, L".fodp") ||
        EndsWithI(path, L".sxi"))   /* 2.2：StarOffice Impress */
    {
        QSl tmp;
        QSlInit(&tmp);
        if (!OFDeckOpen(&tmp, path)) { QSlFree(&tmp); return FALSE; }
        if (g_deckInit) QSlFree(&g_deck);
        g_deck = tmp;
        g_deckInit = 1;
        lstrcpynW(g_deckFile, path, MAX_PATH);
        g_deck.cur = 0;
        g_deck.cb = 0;
        g_deck.care = 0;
        SlideMode(1);
        SetTitle();
        return TRUE;
    }

    /* 打开新文件不压撤销栈：否则一按 Ctrl+Z 就把文档撤成空白 */
    if (EndsWithI(path, L".rtf"))
    {
        QDocClear(&g_doc);
        ok = RtfLoad(&g_doc, path) ? TRUE : FALSE;
        if (!ok) ok = ImportRtf(path);          /* 新解析器失败时退回旧的 RichEdit 通道 */
    }
    else if (EndsEx(path, L".wps") || EndsEx(path, L".wpt"))   /* 2.9：WPS 文字，按容器认 */
    { QDocClear(&g_doc); ok = WpsDocLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (EndsWithI(path, L".doc") || EndsWithI(path, L".dot"))
    {
        QDocClear(&g_doc);
        ok = OldBinLoadDoc(&g_doc, path) ? TRUE : FALSE;   /* 2.2：.dot 模板同 .doc */
    }
    else if (EndsWithI(path, L".pdf")) { QDocClear(&g_doc); ok = PdfLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (EndsWithI(path, L".html") || EndsWithI(path, L".htm") || EndsWithI(path, L".xhtml")) { QDocClear(&g_doc); ok = HtmlLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (EndsWithI(path, L".eml"))                                     /* 2.7：MIME 完善版，认不出退回首版 */
    {
        QDocClear(&g_doc);
        ok = EmlLoad2(&g_doc, path) ? TRUE : FALSE;
        if (!ok) ok = EmlLoad(&g_doc, path) ? TRUE : FALSE;
    }
    else if (EndsWithI(path, L".msg")) { QDocClear(&g_doc); ok = MsgLoad(&g_doc, path) ? TRUE : FALSE; }     /* 2.7：Outlook 只读 */
    else if (EndsWithI(path, L".ics")) { QDocClear(&g_doc); ok = IcsLoad(&g_doc, path) ? TRUE : FALSE; }     /* 2.7：日历 */
    else if (EndsWithI(path, L".vcf") || EndsWithI(path, L".vcard")) { QDocClear(&g_doc); ok = VcfLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (EndsWithI(path, L".uof") || EndsWithI(path, L".uot") || EndsWithI(path, L".uof3") ||
             EndsWithI(path, L".uot3") || EndsWithI(path, L".uott3") ||
             EndsWithI(path, L".uos") || EndsWithI(path, L".uos3") ||
             EndsWithI(path, L".uop") || EndsWithI(path, L".uop3"))         /* 2.8：国产 UOF */
    { QDocClear(&g_doc); ok = UofLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (EndsWithI(path, L".xps") || EndsWithI(path, L".oxps")) { QDocClear(&g_doc); ok = XpsLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (EndsWithI(path, L".sxw")) { QDocClear(&g_doc); ok = SxwLoad(&g_doc, path) ? TRUE : FALSE; }   /* 2.2：StarOffice 1.x */
    else if (EndsWithI(path, L".txt") || EndsWithI(path, L".text")) { QDocClear(&g_doc); ok = TxtLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (EndsWithI(path, L".wpl")) { QDocClear(&g_doc); ok = WplLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (EndsWithI(path, L".ofd")) { QDocClear(&g_doc); ok = OfdLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (ExtIn6(path, L".docx", L".docm", L".dotx", L".dotm", NULL, NULL) ||
             ExtIn6(path, L".odt", L".epub", NULL, NULL, NULL, NULL) ||
             ExtIn6(path, L".fodt", L".mht", L".mhtml", L".ott", NULL, NULL))
    { QDocClear(&g_doc); ok = OFDocOpen(&g_doc, path) ? TRUE : FALSE; }
    /* 2.0：.xml 看内容才知道是 Word 2003 还是 Excel 2003 */
    else if (EndsWithI(path, L".xml") && XmlProbe(path) == 1)
    { QDocClear(&g_doc); ok = OFDocOpen(&g_doc, path) ? TRUE : FALSE; }
    /* 1.5：.wri / .prc / .pdb 走 legacy 通道，才能写回原格式 */
    else if (EndsWithI(path, L".wri")) { QDocClear(&g_doc); ok = WriLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (EndsWithI(path, L".prc") || EndsWithI(path, L".pdb"))
    { QDocClear(&g_doc); ok = PrcLoad(&g_doc, path) ? TRUE : FALSE; }
    else if (EndsWithI(path, L".md") || EndsWithI(path, L".markdown") ||
             EndsWithI(path, L".mdown") || EndsWithI(path, L".mkd"))
    {
        QDocClear(&g_doc);
        ok = MdLoad(&g_doc, path) ? TRUE : FALSE;
    }
    else                                 ok = QrofLoad(&g_doc, path);

    if (ok)
    {
        if (g_pageTab != 0) { g_pageTab = 0; ShowScrollBar(g_main, SB_VERT, TRUE); LayoutRibbon(); }
        ClearUndo();
        ImgCacheClear();
        lstrcpynW(g_file, sp, MAX_PATH);
        SetTitle();
        QDocSyncCaretFmt(&g_doc);
        Relayout();
        g_scroll = 0;
        UpdateScrollbar();
        InvalidateRect(g_main, NULL, FALSE);
    }
    return ok;
}

/* ---------- 编辑 ---------- */

/* 开发自检（F12）：把版面状态写到 exe 同目录 layout-dump.txt */
static void DumpLayout(void)
{
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(NULL, path, MAX_PATH);
    wchar_t *s = wcsrchr(path, L'\\');
    if (s) wcscpy(s + 1, L"layout-dump.txt");

    char buf[512];
    int n = _snprintf(buf, sizeof(buf) - 1,
                      "pages=%d lines0=%d scale=%.3f scroll=%d viewH=%d pos=%d total=%d\n",
                      g_lay.n, g_lay.n ? g_lay.pages[0].n : -1, g_scale, g_scroll,
                      ViewH(), g_doc.pos, QDocTotal(&g_doc));
    if (n > 0)
    {
        for (int i = 0; i < g_lay.n && i < 8; i++)
        {
            QPage *pg = &g_lay.pages[i];
            n += _snprintf(buf + n, sizeof(buf) - 1 - n, "  page%d lines=%d y0=%d ylast=%d h=%d\n",
                           i + 1, pg->n, pg->n ? pg->lines[0].y : -1,
                           pg->n ? pg->lines[pg->n - 1].y : -1,
                           pg->n ? pg->lines[pg->n - 1].h : -1);
        }
    }
    if (n < 0) n = 0;

    HANDLE hf = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (hf != INVALID_HANDLE_VALUE)
    {
        DWORD w = 0;
        WriteFile(hf, buf, (DWORD)n, &w, NULL);
        CloseHandle(hf);
    }
}

static void AfterEdit(void)
{
    /* 这里不做 QDocSyncCaretFmt：否则每插一个字就把输入态刷回光标处字体，
       会变成"加粗之后接着打字只有第一个字是粗的"。 */
    if (g_imgn > 0) ImgCacheClear();   /* run 指针可能失效，缓存整体作废 */
    Relayout();
    ScrollToCaret();
    InvalidateRect(g_main, NULL, FALSE);
    g_caretOn = 1;
    SetTimer(g_main, ID_TIMER, 530, NULL);
}

/* 表格内 Tab / Shift+Tab 换格：末格 Tab 先试下一行，没有下一行就补一行 */
static void TableCellJump(BOOL back)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return;
    if (!g_doc.paras[par].inTable) return;

    int tbl = QDocTableOf(&g_doc, par);
    int nc  = QDocCellCount(&g_doc.paras[par]);
    int cell = 0, s = 0, e = 0;
    QDocCellAt(&g_doc.paras[par], off, &cell);

    if (!back)
    {
        if (cell < nc - 1)
        {
            QDocCellSpan(&g_doc.paras[par], cell + 1, &s, &e);
            g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, par, s);
        }
        else if (par + 1 < g_doc.npar && g_doc.paras[par + 1].inTable && g_doc.paras[par + 1].tbl == tbl)
        {
            g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, par + 1, 0);
        }
        else
        {
            UndoPush();
            int nr = QDocTableAddRow(&g_doc, par);
            if (nr >= 0) g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, nr, 0);
        }
    }
    else
    {
        if (cell > 0)
        {
            QDocCellSpan(&g_doc.paras[par], cell - 1, &s, &e);
            g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, par, s);
        }
        else if (par > 0 && g_doc.paras[par - 1].inTable && g_doc.paras[par - 1].tbl == tbl)
        {
            int pn = QDocCellCount(&g_doc.paras[par - 1]) - 1;
            QDocCellSpan(&g_doc.paras[par - 1], pn, &s, &e);
            g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, par - 1, s);
        }
    }

    QDocSyncCaretFmt(&g_doc);
    AfterEdit();
}

static void InsertText(const wchar_t *s, int n)
{
    if (n <= 0) return;
    UndoPush();
    QDocInsert(&g_doc, s, n, g_doc.curSize, g_doc.curBold, g_doc.curUnder);
    AfterEdit();
}

/* 取绝对偏移处的字符，越界返回 0 */
static wchar_t CharAtPos(int pos)
{
    int par, off;
    QDocLocate(&g_doc, pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return 0;
    QPara *p = &g_doc.paras[par];
    if (off < 0 || off >= p->len) return 0;
    int acc = 0;
    for (int r = 0; r < p->nrun; r++)
    {
        if (off < acc + p->runs[r].len) return p->runs[r].text[off - acc];
        acc += p->runs[r].len;
    }
    return 0;
}

/* 表格里退格到格首/表首就停手：格线不能删，行也不能并 */
static BOOL TableStopBack(void)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return FALSE;
    if (!g_doc.paras[par].inTable) return FALSE;
    return (off == 0 || CharAtPos(g_doc.pos - 1) == QCELL_CH) ? TRUE : FALSE;
}

/* 表格里向前删到格末/行末也停手 */
static BOOL TableStopFwd(void)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return FALSE;
    QPara *p = &g_doc.paras[par];
    if (!p->inTable) return FALSE;
    if (off >= p->len) return TRUE;
    return (off == p->len - 1 || CharAtPos(g_doc.pos) == QCELL_CH) ? TRUE : FALSE;
}

static void Backspace(void)
{
    if (g_doc.pos != g_doc.anchor) { UndoPush(); QDocDeleteSel(&g_doc); AfterEdit(); return; }
    if (g_doc.pos <= 0) return;
    if (TableStopBack()) return;
    UndoPush();
    QDocDeleteRange(&g_doc, g_doc.pos - 1, g_doc.pos);
    AfterEdit();
}

static void DeleteForward(void)
{
    if (g_doc.pos != g_doc.anchor) { UndoPush(); QDocDeleteSel(&g_doc); AfterEdit(); return; }
    int total = QDocTotal(&g_doc);
    if (g_doc.pos >= total) return;
    if (TableStopFwd()) return;
    UndoPush();
    QDocDeleteRange(&g_doc, g_doc.pos, g_doc.pos + 1);
    AfterEdit();
}

static void MoveCaret(int delta, BOOL extend)
{
    int total = QDocTotal(&g_doc);
    int p = g_doc.pos + delta;
    if (p < 0) p = 0;
    if (p > total) p = total;

    if (!extend && g_doc.pos != g_doc.anchor)
    {
        /* 有选区且不按 Shift：折叠到推进方向的那一端 */
        if (delta < 0) p = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
        else           p = g_doc.pos > g_doc.anchor ? g_doc.pos : g_doc.anchor;
        g_doc.anchor = p;
    }
    else if (!extend) g_doc.anchor = p;

    g_doc.pos = p;
    QDocSyncCaretFmt(&g_doc);
    ScrollToCaret();
    InvalidateRect(g_main, NULL, FALSE);
    g_caretOn = 1;
}

static void MoveVertical(int dir, BOOL extend)
{
    int page, x, y, h;
    if (!LayoutCaretRect(&g_lay, &g_doc, g_doc.pos, &page, &x, &y, &h)) return;

    int ty = (dir < 0) ? y - h : y + h;
    int tpage = page;
    if (ty < 0)
    {
        if (page == 0) return;
        tpage = page - 1;
        ty = DocCHt() - 2;
    }
    else if (ty >= DocCHt())
    {
        if (page + 1 >= g_lay.n) return;
        tpage = page + 1;
        ty = 1;
    }

    int pos = LayoutHitTest(&g_lay, &g_doc, tpage, x, ty);
    g_doc.pos = pos;
    if (!extend) g_doc.anchor = pos;
    ScrollToCaret();
    InvalidateRect(g_main, NULL, FALSE);
    g_caretOn = 1;
}

static void HomeEnd(BOOL end, BOOL docLevel, BOOL extend)
{
    int pos;
    if (docLevel)
    {
        pos = end ? QDocTotal(&g_doc) : 0;
    }
    else
    {
        int par, off;
        QDocLocate(&g_doc, g_doc.pos, &par, &off);
        QPara *p = &g_doc.paras[par];
        if (p->inTable)
        {
            /* 表格里 Home/End 先归到本格首尾，再按一次才到整行首尾 */
            int cell = 0, s = 0, e = 0;
            QDocCellAt(p, off, &cell);
            QDocCellSpan(p, cell, &s, &e);
            if (!end) off = (off > s) ? s : 0;
            else      off = (off < e) ? e : p->len;
            pos = QDocOffset(&g_doc, par, off);
        }
        else
            pos = end ? QDocOffset(&g_doc, par, QDocParaLen(&g_doc, par))
                      : QDocOffset(&g_doc, par, 0);
    }
    g_doc.pos = pos;
    if (!extend) g_doc.anchor = pos;
    QDocSyncCaretFmt(&g_doc);
    ScrollToCaret();
    InvalidateRect(g_main, NULL, FALSE);
}

static void SelectAll(void)
{
    g_doc.anchor = 0;
    g_doc.pos = QDocTotal(&g_doc);
    InvalidateRect(g_main, NULL, FALSE);
}

static void CopySel(BOOL cut)
{
    if (g_doc.pos == g_doc.anchor) return;
    int a = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
    int b = g_doc.pos < g_doc.anchor ? g_doc.anchor : g_doc.pos;

    wchar_t *buf = (wchar_t *)malloc((size_t)(b - a + 2) * sizeof(wchar_t));
    int n = 0;
    for (int i = a; i < b; i++)
    {
        int par, off;
        QDocLocate(&g_doc, i, &par, &off);
        QPara *p = &g_doc.paras[par];
        if (off >= p->len) { buf[n++] = L'\r'; continue; }
        int acc = 0;
        for (int r = 0; r < p->nrun; r++)
        {
            if (off < acc + p->runs[r].len)
            {
                wchar_t c = p->runs[r].text[off - acc];
                buf[n++] = (c == QCELL_CH) ? L'\t' : c;
                break;
            }
            acc += p->runs[r].len;
        }
    }
    buf[n] = 0;

    if (OpenClipboard(g_main))
    {
        EmptyClipboard();
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (size_t)(n + 1) * sizeof(wchar_t));
        if (g)
        {
            wchar_t *p = (wchar_t *)GlobalLock(g);
            memcpy(p, buf, (size_t)(n + 1) * sizeof(wchar_t));
            GlobalUnlock(g);
            SetClipboardData(CF_UNICODETEXT, g);
        }
        CloseClipboard();
    }
    free(buf);

    if (cut) { UndoPush(); QDocDeleteSel(&g_doc); AfterEdit(); }
}

static void Paste(void)
{
    if (!OpenClipboard(g_main)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h)
    {
        wchar_t *t = (wchar_t *)GlobalLock(h);
        if (t)
        {
            UndoPush();
            int n = lstrlenW(t);
            int start = 0;
            for (int i = 0; i <= n; i++)
            {
                if (i == n || t[i] == L'\r' || t[i] == L'\n')
                {
                    if (i > start)
                        QDocInsert(&g_doc, t + start, i - start, g_doc.curSize, g_doc.curBold, g_doc.curUnder);
                    if (i < n) QDocSplitPara(&g_doc);
                    if (i < n && t[i] == L'\r' && i + 1 < n && t[i + 1] == L'\n') i++;
                    start = i + 1;
                }
            }
            GlobalUnlock(h);
            AfterEdit();
        }
    }
    CloseClipboard();
}

/* ---------- Ribbon 命中 ---------- */

static void ApplyParaSel(int what, int val)
{
    int a = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
    int b = g_doc.pos < g_doc.anchor ? g_doc.anchor : g_doc.pos;
    UndoPush();
    QDocSetParaAttr(&g_doc, a, b, what, val);
    AfterEdit();
}

static void CurrentRunRange(int pos, int *s, int *e)
{
    int par, off;
    QDocLocate(&g_doc, pos, &par, &off);
    QPara *p = &g_doc.paras[par];
    *s = QDocOffset(&g_doc, par, 0);
    *e = QDocOffset(&g_doc, par, p->len);
    int acc = 0;
    for (int i = 0; i < p->nrun; i++)
    {
        int a = acc, b = acc + p->runs[i].len;
        if ((off >= a && off < b) || (i == p->nrun - 1 && off >= a))
        {
            *s = QDocOffset(&g_doc, par, a);
            *e = QDocOffset(&g_doc, par, b);
            return;
        }
        acc = b;
    }
}

static void ApplyCharSel(int what, int val)
{
    int a = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
    int b = g_doc.pos < g_doc.anchor ? g_doc.anchor : g_doc.pos;
    UndoPush();
    if (a == b)
    {
        int st, en;
        CurrentRunRange(a, &st, &en);
        if (en > st) QDocSetCharAttr(&g_doc, st, en, what, val);
        QDocSetCharAttr(&g_doc, a, a, what, val);
    }
    else QDocSetCharAttr(&g_doc, a, b, what, val);
    AfterEdit();
    /* AfterEdit 会按光标处字体回写 cur*，这里再落一次，保证后续输入沿用刚选的格式 */
    QDocSetCharAttr(&g_doc, g_doc.pos, g_doc.pos, what, val);
}

/* ---------- 单行输入框（页眉/页脚） ---------- */

static wchar_t g_pv[256];
static int     g_pOk = 0;
static HWND    g_pEdit = NULL;

static LRESULT CALLBACK PromptProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m)
    {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK)
        {
            GetWindowTextW(g_pEdit, g_pv, 255);
            g_pOk = 1;
            DestroyWindow(h);
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) { DestroyWindow(h); return 0; }
        break;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static BOOL PromptText(const wchar_t *title, const wchar_t *label,
                       const wchar_t *initv, wchar_t *out, int cap)
{
    static int reg = 0;
    if (!reg)
    {
        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PromptProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"QPromptBox";
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        RegisterClassExW(&wc);
        reg = 1;
    }

    RECT orc;
    GetWindowRect(g_main, &orc);
    int W = 470, H = 176;
    int x = (orc.left + orc.right - W) / 2;
    int y = (orc.top + orc.bottom - H) / 2;

    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"QPromptBox", title,
                               WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, W, H,
                               g_main, NULL, GetModuleHandleW(NULL), NULL);
    if (!dlg) return FALSE;

    HFONT ui = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    HWND lab = CreateWindowExW(0, L"STATIC", label, WS_CHILD | WS_VISIBLE | SS_LEFT,
                               16, 14, W - 32, 20, dlg, NULL, NULL, NULL);
    g_pEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", initv,
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                              16, 40, W - 32, 26, dlg, (HMENU)100, NULL, NULL);
    HWND bok = CreateWindowExW(0, L"BUTTON", L"确定",
                               WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                               W - 196, 92, 84, 28, dlg, (HMENU)IDOK, NULL, NULL);
    HWND bca = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE,
                               W - 106, 92, 84, 28, dlg, (HMENU)IDCANCEL, NULL, NULL);

    SendMessageW(lab, WM_SETFONT, (WPARAM)ui, TRUE);
    SendMessageW(g_pEdit, WM_SETFONT, (WPARAM)ui, TRUE);
    SendMessageW(bok, WM_SETFONT, (WPARAM)ui, TRUE);
    SendMessageW(bca, WM_SETFONT, (WPARAM)ui, TRUE);

    g_pOk = 0;
    EnableWindow(g_main, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(g_pEdit);
    SendMessageW(g_pEdit, EM_SETSEL, 0, -1);

    MSG msg;
    while (IsWindow(dlg) && GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        if (!IsDialogMessageW(dlg, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(g_main, TRUE);
    SetForegroundWindow(g_main);

    if (!g_pOk) return FALSE;
    lstrcpynW(out, g_pv, cap);
    return TRUE;
}

/* ---------- 插图 ---------- */

/* PNM 没有现成解码器：自己解开，再转成 PNG 字节，后面的插图流程照旧。
   返回 1 成功，*png 为 malloc 缓冲（调用方 free）。 */
static unsigned char *ReadAllW(const wchar_t *path, int *len)
{
    FILE *f = _wfopen(path, L"rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 256L * 1024 * 1024) { fclose(f); return NULL; }
    unsigned char *b = (unsigned char *)malloc((size_t)sz);
    if (!b) { fclose(f); return NULL; }
    size_t got = fread(b, 1, (size_t)sz, f);
    fclose(f);
    if ((long)got != sz) { free(b); return NULL; }
    *len = (int)sz;
    return b;
}

static int PnmToPngBytes(const wchar_t *path, unsigned char **png, int *pn, int *w, int *h)
{
    int n = 0;
    unsigned char *b = ReadAllW(path, &n);
    if (!b) return 0;
    unsigned char *rgba = NULL;
    int W = 0, H = 0;
    int ok = PnmDecode(b, n, &rgba, &W, &H);
    free(b);
    if (!ok) return 0;

    unsigned char *out = NULL;
    int outn = 0;
    ok = PngEncodeRGBA(rgba, W, H, &out, &outn);
    free(rgba);
    if (!ok) return 0;

    *png = out;
    *pn = outn;
    *w = W;
    *h = H;
    return 1;
}

static void DoInsertImage(void)
{
    wchar_t path[MAX_PATH] = L"";
    const wchar_t *filter = L"图片 (*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.pnm;*.pbm;*.pgm;*.ppm)\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.pnm;*.pbm;*.pgm;*.ppm\0"
                            L"所有文件 (*.*)\0*.*\0";
    if (!PickPath(FALSE, filter, L"png", path)) return;

    int w = 0, h = 0;
    unsigned char *png = NULL;
    int pn = 0;

    if (ExtIn6(path, L".pnm", L".pbm", L".pgm", L".ppm", NULL, NULL))
    {
        if (!PnmToPngBytes(path, &png, &pn, &w, &h))
        {
            MessageBoxW(g_main, L"这个 PNM 读不出来：文件头坏了，或者像素数据不完整。",
                        APP_NAME, MB_ICONWARNING);
            return;
        }
    }
    else if (!QDocImgProbe(path, &w, &h))
    {
        MessageBoxW(g_main, L"读不出这张图的尺寸，目前只支持 PNG / JPEG / BMP / GIF / PNM。",
                    APP_NAME, MB_ICONWARNING);
        return;
    }

    double s = 1.0;
    if (w > DocCW()) s = (double)DocCW() / w;
    if (h * s > DocCHt() / 2) s = (double)(DocCHt() / 2) / h;
    int nw = (int)(w * s), nh = (int)(h * s);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;

    UndoPush();
    int ok = png ? QDocInsertImageBytes(&g_doc, png, pn, nw, nh)
                 : QDocInsertImage(&g_doc, path, nw, nh);
    free(png);
    if (!ok)
    {
        MessageBoxW(g_main, L"这张图读进内存失败。", APP_NAME, MB_ICONERROR);
        return;
    }
    ImgCacheClear();
    AfterEdit();
}

static void DoHeader(void)
{
    wchar_t buf[256];
    lstrcpynW(buf, g_doc.header, 256);
    if (!PromptText(L"页眉", L"页眉文字（{P} 当前页，{N} 总页数，清空即取消页眉）",
                    buf, buf, 256)) return;
    UndoPush();
    lstrcpynW(g_doc.header, buf, 256);
    AfterEdit();
}

static void DoFooter(void)
{
    wchar_t buf[256];
    lstrcpynW(buf, g_doc.footer, 256);
    if (!PromptText(L"页脚", L"页脚文字（{P} 当前页，{N} 总页数，清空即取消页脚）",
                    buf, buf, 256)) return;
    UndoPush();
    lstrcpynW(g_doc.footer, buf, 256);
    AfterEdit();
}

/* ---------- 表格 ---------- */

static void DoInsertTable(void)
{
    wchar_t buf[64] = L"3x3";
    if (!PromptText(L"插入表格", L"行数 × 列数，例如 3x4（列最多 16）", buf, buf, 64)) return;

    wchar_t *s = buf;
    int rows = (int)wcstol(s, &s, 10);
    while (*s && (*s < L'0' || *s > L'9')) s++;
    int cols = (int)wcstol(s, NULL, 10);

    if (rows < 1 || cols < 1)
    {
        MessageBoxW(g_main, L"格式是「行 x 列」，例如 3x4。", APP_NAME, MB_ICONWARNING);
        return;
    }
    if (rows > 64) rows = 64;
    if (cols > QTBL_MAXCOL) cols = QTBL_MAXCOL;

    UndoPush();
    if (QDocInsertTable(&g_doc, rows, cols) < 0)
    {
        MessageBoxW(g_main, L"表格建不出来。", APP_NAME, MB_ICONERROR);
        return;
    }
    QDocSyncCaretFmt(&g_doc);
    AfterEdit();
}


/* ---------- 0.9.0 新增：页面、列表、段距、查找替换、表格工具、输出 ---------- */

static void ClearUndo(void)
{
    while (g_nundo > 0) { QDoc *d = g_undo[--g_nundo]; QDocFree(d); free(d); }
    while (g_nredo > 0) { QDoc *d = g_redo[--g_nredo]; QDocFree(d); free(d); }
}

/* 重做：把撤销出去的那一版再拿回来，当前版回填撤销栈 */
static void RedoPop(void)
{
    if (g_nredo == 0) return;
    QDoc *d = g_redo[--g_nredo];
    ImgCacheClear();
    if (g_nundo < 64) g_undo[g_nundo++] = QDocClone(&g_doc);
    QDocCopy(&g_doc, d);
    QDocFree(d);
    free(d);
    QDocSyncCaretFmt(&g_doc);
    Relayout();
    InvalidateRect(g_main, NULL, FALSE);
}

static void DoPageSetup(void)
{
    wchar_t buf[128];
    wsprintfW(buf, L"%s %d %d %d %d",
              (g_doc.pw == 816) ? L"Letter" : L"A4",
              g_doc.mt, g_doc.mr, g_doc.mb, g_doc.ml);

    if (!PromptText(L"页面设置", L"纸型 上 右 下 左（纸型写 A4 或 Letter，边距单位 1/96 英寸）",
                    buf, buf, 128)) return;

    wchar_t paper[32] = L"";
    int a = 96, b = 96, c = 96, d = 96;
    int n = swscanf(buf, L"%31s %d %d %d %d", paper, &a, &b, &c, &d);
    if (n < 5)
    {
        MessageBoxW(g_main, L"格式是：A4 96 96 96 96（上 右 下 左）。", APP_NAME, MB_ICONWARNING);
        return;
    }

    int isLetter = (lstrcmpiW(paper, L"Letter") == 0 || lstrcmpiW(paper, L"letter") == 0);
    UndoPush();
    QDocPageSetup(&g_doc, isLetter ? 1 : 0, d, a, b, c);
    Relayout();
    InvalidateRect(g_main, NULL, FALSE);
}

/* 项目符号 / 编号：光标所在段落，按同一种就取消 */
static void ApplyList(int kind)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return;

    int cur = g_doc.paras[par].list;
    UndoPush();
    QDocSetList(&g_doc, g_doc.pos, g_doc.pos, cur == kind ? 0 : kind);
    AfterEdit();
}

/* ---------- 3.1：段落样式与目录 ---------- */
static void DoSty(int sty)
{
    int par = 0, off = 0;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return;
    if (g_doc.paras[par].inTable)
    {
        MessageBoxW(g_main, L"表格里的行不能套标题样式，先把光标点到正文段落。",
                    APP_NAME, MB_ICONWARNING);
        return;
    }
    UndoPush();
    QDocApplyStyOne(&g_doc, par, sty);
    AfterEdit();
}

static void DoTocInsert(void)
{
    Relayout();
    UndoPush();
    int n = QDocInsertToc(&g_doc, 3, &g_lay);
    if (n < 0)
    {
        UndoPop();
        MessageBoxW(g_main, L"插入目录失败：请先给几段正文套上“标题 1/2/3”，"
                            L"链接式目录才有条目可抓。", APP_NAME, MB_ICONWARNING);
        return;
    }
    AfterEdit();
    if (n == 0)
        MessageBoxW(g_main, L"目录已插入，但当前没有标题段落，条目是空的。"
                            L"给章节标题套上“标题 1/2/3”后点“更新目录”。",
                    APP_NAME, MB_ICONINFORMATION);
}

static void DoTocUpdate(void)
{
    if (!QDocHasToc(&g_doc))
    {
        MessageBoxW(g_main, L"这篇还没有目录。先到“插入”选项卡点“插入目录”。",
                    APP_NAME, MB_ICONINFORMATION);
        return;
    }
    Relayout();
    UndoPush();
    int n = QDocTocUpdate(&g_doc, &g_lay);
    if (n < 0)
    {
        UndoPop();
        MessageBoxW(g_main, L"更新目录失败。", APP_NAME, MB_ICONWARNING);
        return;
    }
    AfterEdit();
}

/* ---------------- 3.2：批注与修订 ---------------- */

static void DoCmtAdd(void)
{
    if (g_pageTab == 1)
    {
        wchar_t wb[512];
        wb[0] = 0;
        if (!PromptText(L"格子批注", L"批注内容（挂在当前这一格）", wb, wb, 512)) return;
        if (!wb[0]) return;
        QRefCmtAdd(&g_sheet, g_sheet.cr, g_sheet.cc, L"我", wb);
        g_sheet.dirty = 1;
        InvalidateRect(g_main, NULL, FALSE);
        return;
    }
    int par = 0, off = 0;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return;

    wchar_t buf[512];
    buf[0] = 0;
    if (!PromptText(L"插入批注", L"批注内容（挂在这一段；有选区就标在选区上）", buf, buf, 512)) return;
    if (!buf[0]) return;

    int a = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
    int b = g_doc.pos < g_doc.anchor ? g_doc.anchor : g_doc.pos;
    int pa = 0, oa = 0, pb = 0, ob = 0;
    QDocLocate(&g_doc, a, &pa, &oa);
    QDocLocate(&g_doc, b, &pb, &ob);
    int len = (pa == pb && ob > oa) ? ob - oa : 0;

    UndoPush();
    int idx = QDocCmtAdd(&g_doc, par, off, len, L"我", buf);
    if (idx < 0) { UndoPop(); return; }
    AfterEdit();
}

static void DoCmtList(void)
{
    if (g_pageTab == 1)
    {
        if (g_sheet.ncmt <= 0)
        {
            MessageBoxW(g_main, L"这张表还没有格子批注。选中格子后在「审阅」页点「插入批注」。",
                        APP_NAME, MB_ICONINFORMATION);
            return;
        }
        int cap = 64;
        for (int i = 0; i < g_sheet.ncmt; i++)
            cap += (int)wcslen(g_sheet.cmts[i].text) + 80;
        wchar_t *b2 = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)cap);
        if (!b2) return;
        int kk = 0;
        for (int i = 0; i < g_sheet.ncmt && kk < cap - 8; i++)
        {
            const QRefCmt *c2 = &g_sheet.cmts[i];
            int nt = QRefCmtCountAt(&g_sheet, c2->r, c2->c);
            int kth = 1;
            for (int q = QRefCmtAt(&g_sheet, c2->r, c2->c); q >= 0 && q < i; q++)
                if (g_sheet.cmts[q].r == c2->r && g_sheet.cmts[q].c == c2->c) kth++;
            wchar_t cn[8];
            int cv = c2->c + 1, cn2 = 0;
            while (cv > 0) { int m2 = (cv - 1) % 26; cn[cn2++] = (wchar_t)(L'A' + m2); cv = (cv - 1) / 26; }
            wchar_t cr[8];
            for (int q2 = 0; q2 < cn2; q2++) cr[q2] = cn[cn2 - 1 - q2];
            cr[cn2] = 0;
            if (nt > 1)
                kk += wsprintfW(b2 + kk, L"%d. %s%d · %s（第%d/%d条）：%s%s\r\n", i + 1, cr, c2->r + 1,
                                c2->author, kth, nt, c2->text, c2->solved ? L"（已处理）" : L"");
            else
                kk += wsprintfW(b2 + kk, L"%d. %s%d · %s：%s%s\r\n", i + 1, cr, c2->r + 1,
                                c2->author, c2->text, c2->solved ? L"（已处理）" : L"");
        }
        MessageBoxW(g_main, b2, L"格子批注", MB_ICONINFORMATION);
        free(b2);
        return;
    }
    if (g_doc.ncmt <= 0)
    {
        MessageBoxW(g_main, L"这一篇还没有批注。先在「审阅」页点「插入批注」。",
                    APP_NAME, MB_ICONINFORMATION);
        return;
    }
    int cap = 64;
    for (int i = 0; i < g_doc.ncmt; i++) cap += (int)wcslen(g_doc.cmts[i].text) + 80;
    wchar_t *buf = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)cap);
    if (!buf) return;
    int k = 0;
    for (int i = 0; i < g_doc.ncmt && k < cap - 8; i++)
    {
        const QCmt *c = &g_doc.cmts[i];
        k += wsprintfW(buf + k, L"%d. 第 %d 段 · %s：%s%s\r\n",
                       i + 1, c->par + 1, c->author, c->text,
                       c->solved ? L"（已处理）" : L"");
    }
    MessageBoxW(g_main, buf, L"批注列表", MB_ICONINFORMATION);
    free(buf);
}

static void DoCmtDel(void)
{
    if (g_pageTab == 1)
    {
        int si = QRefCmtAt(&g_sheet, g_sheet.cr, g_sheet.cc);
        if (si < 0)
        {
            MessageBoxW(g_main, L"当前这一格没有批注。", APP_NAME, MB_ICONINFORMATION);
            return;
        }
        int nt = QRefCmtCountAt(&g_sheet, g_sheet.cr, g_sheet.cc);
        QRefCmtDelLast(&g_sheet, g_sheet.cr, g_sheet.cc);
        g_sheet.dirty = 1;
        if (nt > 1)
        {
            wchar_t m[96];
            swprintf(m, 96, L"删掉这一格最后一条批注，还剩 %d 条。", nt - 1);
            MessageBoxW(g_main, m, APP_NAME, MB_ICONINFORMATION);
        }
        InvalidateRect(g_main, NULL, FALSE);
        return;
    }
    int par = 0, off = 0;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    int idx = QDocCmtAt(&g_doc, par, off);
    if (idx < 0)
    {
        MessageBoxW(g_main, L"光标这一段没有批注。先把光标放到有底色的文字里。",
                    APP_NAME, MB_ICONINFORMATION);
        return;
    }
    UndoPush();
    QDocCmtDel(&g_doc, idx);
    AfterEdit();
}

static void DoTrack(void)
{
    if (g_pageTab == 1)
    {
        QRefSetTrack(&g_sheet, QRefTrack(&g_sheet) ? 0 : 1);
        swprintf(g_trackLabel, 24, L"修订：%s", QRefTrack(&g_sheet) ? L"开" : L"关");
        InvalidateRect(g_main, NULL, FALSE);
        return;
    }
    g_doc.track = g_doc.track ? 0 : 1;
    swprintf(g_trackLabel, 24, L"修订：%s", g_doc.track ? L"开" : L"关");
    Relayout();
    InvalidateRect(g_main, NULL, FALSE);
}

static void DoRevApply(int accept)
{
    if (g_pageTab == 1)
    {
        if (QRefRevCount(&g_sheet) <= 0)
        {
            MessageBoxW(g_main, L"这张表现在没有待处理的修订。打开「修订：开」再改格子才会记。",
                        APP_NAME, MB_ICONINFORMATION);
            return;
        }
        int n = accept ? QRefRevAcceptAll(&g_sheet) : QRefRevRejectAll(&g_sheet);
        g_sheet.dirty = 1;
        InvalidateRect(g_main, NULL, FALSE);
        wchar_t m[96];
        swprintf(m, 96, accept ? L"已接受 %d 个格子的修订。" : L"已拒绝 %d 个格子的修订。", n);
        MessageBoxW(g_main, m, APP_NAME, MB_ICONINFORMATION);
        return;
    }
    if (QDocRevCount(&g_doc) <= 0)
    {
        MessageBoxW(g_main, L"现在没有待处理的修订。", APP_NAME, MB_ICONINFORMATION);
        return;
    }
    UndoPush();
    int n = accept ? QDocAcceptAll(&g_doc) : QDocRejectAll(&g_doc);
    swprintf(g_trackLabel, 24, L"修订：%s", g_doc.track ? L"开" : L"关");
    AfterEdit();
    (void)n;
}

static void DoSpacing(void)
{
    int par = 0, off = 0;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return;

    wchar_t buf[64];
    wsprintfW(buf, L"%d %d", g_doc.paras[par].sb, g_doc.paras[par].sa);
    if (!PromptText(L"段前段后", L"段前 段后（磅，0–72），例如 6 12", buf, buf, 64)) return;

    int sb = 0, sa = 0;
    if (swscanf(buf, L"%d %d", &sb, &sa) < 2)
    {
        MessageBoxW(g_main, L"要两个数字：段前 段后，例如 6 12。", APP_NAME, MB_ICONWARNING);
        return;
    }
    UndoPush();
    QDocSetSpacing(&g_doc, g_doc.pos, g_doc.pos, sb, sa);
    AfterEdit();
}

/* 查找：g_findStr 为空时问一次，之后「查找」就是找下一处 */
static wchar_t g_findStr[128] = L"";
static int     g_findLen = 0;

/* 从扁平偏移 from 开始找，命中区间写回 h0/h1 */
static BOOL FindFrom(int from, int *h0, int *h1)
{
    if (g_findLen <= 0) return FALSE;

    int par, off;
    QDocLocate(&g_doc, from, &par, &off);

    for (int p = par; p < g_doc.npar; p++)
    {
        const QPara *pp = &g_doc.paras[p];
        if (pp->len <= 0) continue;

        wchar_t *t = (wchar_t *)malloc((size_t)(pp->len + 1) * sizeof(wchar_t));
        if (!t) return FALSE;
        int o = 0;
        for (int r = 0; r < pp->nrun; r++)
            for (int k = 0; k < pp->runs[r].len; k++)
            {
                wchar_t c = pp->runs[r].text[k];
                if (c == QCELL_CH) c = L' ';      /* 表格分隔符按空格比 */
                t[o++] = c;
            }
        t[o] = 0;

        int st = (p == par) ? off : 0;
        BOOL hit = FALSE;
        for (int k = st; k + g_findLen <= o; k++)
        {
            if (wcsncmp(t + k, g_findStr, (size_t)g_findLen) == 0)
            {
                *h0 = QDocOffset(&g_doc, p, k);
                *h1 = *h0 + g_findLen;
                hit = TRUE;
                break;
            }
        }
        free(t);
        if (hit) return TRUE;
    }
    return FALSE;
}

static void DoFind(void)
{
    if (g_findLen == 0)
    {
        wchar_t buf[128] = L"";
        if (!PromptText(L"查找", L"要找的文字", buf, buf, 128)) return;
        lstrcpynW(g_findStr, buf, 128);
        g_findLen = lstrlenW(g_findStr);
        if (g_findLen == 0) return;
    }

    int h0 = 0, h1 = 0;
    int from = (g_doc.pos == g_doc.anchor) ? g_doc.pos : (g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor);
    if (!FindFrom(from, &h0, &h1) && !FindFrom(0, &h0, &h1))
    {
        MessageBoxW(g_main, L"没找到这三个字。换个词，或点「替换」重新输入。",
                    APP_NAME, MB_ICONINFORMATION);
        return;
    }

    g_doc.anchor = h0;
    g_doc.pos = h1;
    ScrollToCaret();
    InvalidateRect(g_main, NULL, FALSE);
}

static void DoReplace(void)
{
    wchar_t f[128], r[128];
    lstrcpynW(f, g_findStr, 128);
    r[0] = 0;

    if (!PromptText(L"替换 1/2", L"要找的文字", f, f, 128)) return;
    if (!PromptText(L"替换 2/2", L"换成什么（留空 = 删掉）", r, r, 128)) return;

    lstrcpynW(g_findStr, f, 128);
    g_findLen = lstrlenW(g_findStr);
    if (g_findLen == 0) return;

    int h0 = 0, h1 = 0;
    if (!FindFrom(g_doc.pos, &h0, &h1) && !FindFrom(0, &h0, &h1))
    {
        MessageBoxW(g_main, L"没找到，没替换。", APP_NAME, MB_ICONINFORMATION);
        return;
    }

    int rl = lstrlenW(r);
    UndoPush();
    g_doc.pos = h0;
    g_doc.anchor = h1;
    QDocDeleteSel(&g_doc);
    g_doc.pos = g_doc.anchor = h0;
    if (rl > 0) QDocInsert(&g_doc, r, rl, g_doc.curSize, g_doc.curBold, g_doc.curUnder);
    QDocSyncCaretFmt(&g_doc);
    AfterEdit();
}

/* 光标所在表格格：返回段落号，cell 写回格号；不在表里返回 -1 */
static int CurCell(int *cell)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return -1;
    if (!g_doc.paras[par].inTable) return -1;
    QDocCellAt(&g_doc.paras[par], off, cell);
    return par;
}

static void DoMerge(int right)
{
    int cell = 0;
    int par = CurCell(&cell);
    if (par < 0)
    {
        MessageBoxW(g_main, L"先把光标放进表格的一格里。", APP_NAME, MB_ICONINFORMATION);
        return;
    }

    const QPara *p = &g_doc.paras[par];
    int cs = p->cspan[cell] ? p->cspan[cell] : 1;
    int cr = p->crspan[cell] ? p->crspan[cell] : 1;
    if (right) cs++; else cr++;

    UndoPush();
    if (QDocTableMerge(&g_doc, par, cell, cs, cr) < 0)
        MessageBoxW(g_main, L"这两格并不了（到边界了，或中间被别的合并格占着）。",
                    APP_NAME, MB_ICONWARNING);
    AfterEdit();
}

static void DoBorder(void)
{
    int cell = 0;
    int par = CurCell(&cell);
    if (par < 0)
    {
        MessageBoxW(g_main, L"先把光标放进表格的一格里。", APP_NAME, MB_ICONINFORMATION);
        return;
    }

    int on = ((g_doc.paras[par].cborder[cell] & 15) == 15) ? 0 : 1;
    UndoPush();
    QDocTableBorder(&g_doc, par, cell, 15, on);
    AfterEdit();
}

static void DoTableHeader(void)
{
    int cell = 0;
    int par = CurCell(&cell);
    if (par < 0)
    {
        MessageBoxW(g_main, L"先把光标放进表格的一格里。", APP_NAME, MB_ICONINFORMATION);
        return;
    }

    int ti = QDocTableOf(&g_doc, par);
    if (ti < 0) return;
    int on = g_doc.tbls[ti].hdr ? 0 : 1;

    UndoPush();
    QDocTableHeader(&g_doc, par, on);
    AfterEdit();
}

/* ---------- 3.0：表格 / 幻灯片的打印直出 ----------
   文档走 PrintPages（按版心映射）；表格和幻灯片在 3.0 之前按「打印」是打不出东西的，
   因为 g_lay 只有文档的排版结果。这里各给一份自己分页的绘制，逻辑页坐标按纸张方向
   取 A4（纵向 794 × 1123、横向 1123 × 794 @96dpi），再等比映射到整张可打印区域，
   字仍然是矢量。 */

#define PR_A4W 794
#define PR_A4H 1123
#define PR_MG 42

/* 定逻辑页尺寸并建立映射：窗口坐标 = 逻辑页，视口坐标 = 整张可打印区 */
static void PrSetupPage(HDC dc, int *pw, int *ph)
{
    int land = (GetDeviceCaps(dc, DC_ORIENTATION) == DMORIENT_LANDSCAPE);
    *pw = land ? PR_A4H : PR_A4W;
    *ph = land ? PR_A4W : PR_A4H;
    SetMapMode(dc, MM_ANISOTROPIC);
    SetWindowExtEx(dc, *pw, *ph, NULL);
    SetViewportExtEx(dc, GetDeviceCaps(dc, HORZRES), GetDeviceCaps(dc, VERTRES), NULL);
    SetViewportOrgEx(dc, 0, 0, NULL);
}

static int g_prDbgPages = 0;   /* --printpdf 自检用：算出多少页 */

static BOOL PrStartDoc(HDC dc, const wchar_t *name, const wchar_t *out)
{
    DOCINFOW di;
    ZeroMemory(&di, sizeof(di));
    di.cbSize = sizeof(di);
    di.lpszDocName = name;
    di.lpszOutput = out;
    return StartDocW(dc, &di) > 0;
}

/* 表格：先按可用宽度切列组，再按可用高度切行组，逐个组合出一页 */
static BOOL PrintSheetPages(HDC dc, const wchar_t *out)
{
    const int HDRW = 34, HDRH = 18, FOOT = 16;
    int PGW = 0, PGH = 0;
    PrSetupPage(dc, &PGW, &PGH);
    int uw = PGW - PR_MG * 2 - HDRW;
    int uh = PGH - PR_MG * 2 - HDRH - FOOT;

    static int cFrom[64], cTo[64];
    static int rIdx[4096];
    int ncg = 0, nvis = 0;

    for (int c = 0; c < g_sheet.cols && ncg < 64;)
    {
        int c0 = c, w = 0;
        while (c < g_sheet.cols && w + ShColW(c) <= uw) w += ShColW(c), c++;
        if (c == c0) c++;                       /* 单列就超宽，也得占一列 */
        cFrom[ncg] = c0;
        cTo[ncg] = c;
        ncg++;
    }

    for (int r = 0; r < g_sheet.rows && nvis < 4096; r++)
        if (!QRefRowHidden(&g_sheet, r)) rIdx[nvis++] = r;

    /* 行分组：按可见行的实际高度累加 */
    static int rgFrom[512], rgTo[512];
    int nrg = 0;
    {
        int i = 0;
        while (i < nvis && nrg < 512)
        {
            int i0 = i, h = 0;
            while (i < nvis && h + QRefRowH(&g_sheet, rIdx[i]) <= uh)
                h += QRefRowH(&g_sheet, rIdx[i]), i++;
            if (i == i0) i++;
            rgFrom[nrg] = i0;
            rgTo[nrg] = i;
            nrg++;
        }
    }
    if (ncg < 1 || nrg < 1) return FALSE;

    if (!PrStartDoc(dc, L"Quiddre Officer 表格", out)) return FALSE;

    int pageNo = 0, pages = ncg * nrg;
    g_prDbgPages = pages;
    for (int g = 0; g < nrg; g++)
    {
        for (int cg = 0; cg < ncg; cg++)
        {
            if (StartPage(dc) <= 0) { EndDoc(dc); return FALSE; }
            pageNo++;

            FillBox(dc, 0, 0, PGW, PGH, RGB(255, 255, 255));

            int x0 = PR_MG + HDRW, y0 = PR_MG + HDRH;
            int y = y0;

            /* 列标 + 行号：浅灰，只在页首一列 / 页左一列 */
            for (int c = cFrom[cg]; c < cTo[cg]; c++)
            {
                int w = ShColW(c);
                wchar_t nm[8];
                ShColName(c, nm);
                int xx = x0;
                for (int k = cFrom[cg]; k < c; k++) xx += ShColW(k);
                FillBox(dc, xx, PR_MG, w, HDRH, RGB(240, 237, 229));
                DrawLabel(dc, g_fontTiny, RGB(110, 110, 105), nm, xx, PR_MG, w, HDRH,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            for (int i = rgFrom[g]; i < rgTo[g]; i++)
            {
                int r = rIdx[i];
                int rh = QRefRowH(&g_sheet, r);
                wchar_t nm[16];
                wsprintfW(nm, L"%d", r + 1);
                FillBox(dc, PR_MG, y, HDRW, rh, RGB(240, 237, 229));
                DrawLabel(dc, g_fontTiny, RGB(110, 110, 105), nm, PR_MG, y, HDRW - 6, rh,
                          DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

                int x = x0;
                for (int c = cFrom[cg]; c < cTo[cg]; c++)
                {
                    int w = ShColW(c);
                    wchar_t db[256];
                    const wchar_t *t = QRefDisp(&g_sheet, r, c, db, 256);
                    if (t[0])
                    {
                        int num = (t[0] >= L'0' && t[0] <= L'9') || t[0] == L'-' ||
                                  t[0] == L'+' || t[0] == L'.';
                        int sv = SaveDC(dc);
                        IntersectClipRect(dc, x + 1, y, x + w - 1, y + rh);
                        DrawLabel(dc, g_fontDoc, RGB(30, 30, 30), t, x + 5, y, w - 8, rh,
                                  (num ? DT_RIGHT : DT_LEFT) | DT_VCENTER | DT_SINGLELINE);
                        RestoreDC(dc, sv);
                    }
                    FillBox(dc, x, y, 1, rh, RGB(210, 206, 198));
                    x += w;
                }
                x = x0;
                for (int c = cFrom[cg]; c < cTo[cg]; c++) x += ShColW(c);
                FillBox(dc, x0, y, x - x0, 1, RGB(210, 206, 198));
                y += rh;
            }
            FillBox(dc, x0, y, PGW - PR_MG - x0, 1, RGB(210, 206, 198));

            wchar_t ft[128];
            wsprintfW(ft, L"%s    第 %d / %d 页", g_sheetFile[0] ? g_sheetFile : L"未命名.qref",
                      pageNo, pages);
            DrawLabel(dc, g_fontTiny, RGB(120, 120, 115), ft, PR_MG, PGH - PR_MG - FOOT,
                      PGW - PR_MG * 2, FOOT, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

            EndPage(dc);
        }
    }
    return EndDoc(dc) > 0;
}

/* 幻灯片：一页幻灯片出一页纸，按长边缩放进版心，矢量绘制 */
static BOOL PrintSlidePages(HDC dc, const wchar_t *out)
{
    if (!g_deckInit || g_deck.np < 1) return FALSE;

    int PGW = 0, PGH = 0;
    PrSetupPage(dc, &PGW, &PGH);

    int cw = PGW - PR_MG * 2, ch = PGH - PR_MG * 2;
    double sc = (double)cw / g_deck.w;
    double sy = (double)ch / g_deck.h;
    if (sy < sc) sc = sy;

    if (!PrStartDoc(dc, L"Quiddre Officer 幻灯片", out)) return FALSE;

    int pw = (int)(g_deck.w * sc), ph = (int)(g_deck.h * sc);
    int ox = (PGW - pw) / 2, oy = (PGH - ph) / 2;
    int pad = (int)(10 * sc), pad2 = (int)(8 * sc);

    for (int i = 0; i < g_deck.np; i++)
    {
        if (StartPage(dc) <= 0) { EndDoc(dc); return FALSE; }
        FillBox(dc, 0, 0, PGW, PGH, RGB(255, 255, 255));
        FillBox(dc, ox, oy, pw, ph, RGB(255, 255, 255));

        const QSlPage *pg = &g_deck.p[i];
        for (int k = 0; k < pg->nb; k++)
        {
            const QSlBox *b = &pg->b[k];
            int bx = ox + (int)(b->x * sc), by = oy + (int)(b->y * sc);
            int bw = (int)(b->w * sc), bh = (int)(b->h * sc);
            if (bw < 1) bw = 1;
            if (bh < 1) bh = 1;

            if (b->kind == 1)
            {
                SlDrawPic(dc, b, bx, by, bw, bh);
                continue;
            }
            if (b->kind >= 2 && b->kind <= 6) SlDrawShapeW(dc, bx, by, bw, bh, b->kind, b->fill, b->ln);
            if (b->len < 1) continue;

            int px = (int)SlFpx(b->pt) > 0 ? (int)(SlFpx(b->pt) * sc / (g_slScale > 0 ? g_slScale : 1)) : 6;
            if (px < 6) px = 6;
            int lh = (int)(px * 1.32);
            HFONT hf = SlFont(px, b->bold);
            int nl = QSlLineCount(b->t, b->len);
            int sv = SaveDC(dc);
            IntersectClipRect(dc, bx, by, bx + bw, by + bh);
            for (int ln = 0; ln < nl; ln++)
            {
                int s = 0, e = 0;
                QSlLineRange(b->t, b->len, ln, &s, &e);
                if (e <= s) continue;
                wchar_t tmp[1024];
                int m = e - s;
                if (m > 1000) m = 1000;
                memcpy(tmp, b->t + s, (size_t)m * sizeof(wchar_t));
                tmp[m] = 0;
                UINT fl = DT_TOP | DT_SINGLELINE | DT_NOPREFIX;
                fl |= (b->align == 1) ? DT_CENTER : (b->align == 2) ? DT_RIGHT : DT_LEFT;
                DrawLabel(dc, hf, RGB(20, 20, 20), tmp, bx + pad, by + pad2 + ln * lh,
                          bw - pad * 2, lh + (px * 3) / 5, fl);
            }
            RestoreDC(dc, sv);
        }

        wchar_t ft[96];
        wsprintfW(ft, L"%s    第 %d / %d 页", g_deckFile[0] ? g_deckFile : L"未命名.qrsl",
                  i + 1, g_deck.np);
        DrawLabel(dc, g_fontTiny, RGB(120, 120, 115), ft, PR_MG, PGH - PR_MG - 16,
                  PGW - PR_MG * 2, 16, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

        EndPage(dc);
    }
    return EndDoc(dc) > 0;
}

/* 打印与导出 PDF：同一份正文按页面坐标映射到打印机 DC，出来是矢量字 */
static BOOL PrintPages(HDC dc)
{
    int PW = DocPW(), PH = DocPH();

    DOCINFOW di;
    ZeroMemory(&di, sizeof(di));
    di.cbSize = sizeof(di);
    di.lpszDocName = L"Quiddre Officer 文档";

    if (StartDocW(dc, &di) <= 0) return FALSE;

    for (int i = 0; i < g_lay.n; i++)
    {
        if (StartPage(dc) <= 0) break;

        SetMapMode(dc, MM_ANISOTROPIC);
        SetWindowExtEx(dc, PW, PH, NULL);
        SetViewportExtEx(dc, GetDeviceCaps(dc, HORZRES), GetDeviceCaps(dc, VERTRES), NULL);
        SetViewportOrgEx(dc, 0, 0, NULL);

        DrawPageContent(dc, i, 0);
        EndPage(dc);
    }

    EndDoc(dc);
    return TRUE;
}

/* 走系统的「Microsoft Print to PDF」虚拟打印机：文字是矢量、可选可搜 */
static BOOL ExportPdfFile(const wchar_t *path)
{
    HDC dc = CreateDCW(L"WINSPOOL", L"Microsoft Print to PDF", NULL, NULL);
    if (!dc) return FALSE;

    /* 3.0：表格、幻灯片也能出 PDF —— 直接走各自的打印绘制 */
    if (g_pageTab == 1 || g_pageTab == 2)
    {
        BOOL ok2 = (g_pageTab == 1) ? PrintSheetPages(dc, path) : PrintSlidePages(dc, path);
        DeleteDC(dc);
        return ok2;
    }

    DOCINFOW di;
    ZeroMemory(&di, sizeof(di));
    di.cbSize = sizeof(di);
    di.lpszDocName = L"Quiddre Officer 文档";
    di.lpszOutput = path;

    int ok = 0;
    if (StartDocW(dc, &di) > 0)
    {
        int PW = DocPW(), PH = DocPH();
        for (int i = 0; i < g_lay.n; i++)
        {
            if (StartPage(dc) <= 0) break;
            SetMapMode(dc, MM_ANISOTROPIC);
            SetWindowExtEx(dc, PW, PH, NULL);
            SetViewportExtEx(dc, GetDeviceCaps(dc, HORZRES), GetDeviceCaps(dc, VERTRES), NULL);
            SetViewportOrgEx(dc, 0, 0, NULL);
            DrawPageContent(dc, i, 0);
            EndPage(dc);
        }
        ok = (EndDoc(dc) > 0);
    }
    DeleteDC(dc);
    return ok ? TRUE : FALSE;
}

static void DoExportPdf(void)
{
    wchar_t path[MAX_PATH] = L"未命名.pdf";
    if (!PickPath(TRUE, L"PDF 文件 (*.pdf)\0*.pdf\0", L"pdf", path)) return;

    if (!ExportPdfFile(path))
        MessageBoxW(g_main, L"PDF 没写出来。可能是这台机器上没有「Microsoft Print to PDF」"
                            L"虚拟打印机，或者目标目录没有写权限。", APP_NAME, MB_ICONERROR);
}

static void DoPrint(void)
{
    PRINTDLGW pd;
    ZeroMemory(&pd, sizeof(pd));
    pd.lStructSize = sizeof(pd);
    pd.hwndOwner = g_main;
    pd.Flags = PD_RETURNDC | PD_NOSELECTION | PD_NOPAGENUMS;

    if (!PrintDlgW(&pd)) return;
    if (!pd.hDC) return;

    BOOL ok = (g_pageTab == 1) ? PrintSheetPages(pd.hDC, NULL)
             : (g_pageTab == 2) ? PrintSlidePages(pd.hDC, NULL)
             : PrintPages(pd.hDC);
    if (!ok)
        MessageBoxW(g_main, L"打印没发出去，检查打印机是不是离线。", APP_NAME, MB_ICONERROR);

    DeleteDC(pd.hDC);
}

/* 鼠标落在某格右竖线上：判定是哪张表的哪条列边界（左边那列） */
static BOOL ColEdgeAt(int page, int lx, int ly, int *tbl, int *col)
{
    for (int i = 0; i < g_lay.nfrag; i++)
    {
        const QTableFrag *f = &g_lay.frags[i];
        if (f->page != page) continue;

        int ti = QDocTableOf(&g_doc, f->par);
        if (ti < 0) continue;
        const QTable *t = &g_doc.tbls[ti];
        const QPara *pp = &g_doc.paras[f->par];

        int c = 0;
        for (int b = 0; b < f->nbox && b < QTBL_MAXCOL; b++)
        {
            int cs = pp->cspan[b] ? pp->cspan[b] : 1;
            int rcol = c + cs - 1;
            const QCellBox *bx = &f->box[b];

            if (ly >= bx->y && ly < bx->y + bx->h &&
                lx >= bx->x + bx->w - 4 && lx <= bx->x + bx->w + 4 &&
                rcol + 1 < t->cols)
            {
                *tbl = ti;
                *col = rcol;
                return TRUE;
            }
            c += cs;
        }
    }
    return FALSE;
}

/* 拖动：只挪相邻两列，总宽不变（跟 Word 一个规矩） */
static void DragColTo(int lx)
{
    if (g_dragTbl < 0 || g_dragCol < 0) return;
    QTable *t = &g_doc.tbls[g_dragTbl];
    if (g_dragCol + 1 >= t->cols) return;

    int dx = lx - g_dragX0;
    int w0 = g_dragW0 + dx;
    if (w0 < 30) w0 = 30;
    if (w0 > g_dragTot - 30) w0 = g_dragTot - 30;

    t->colw[g_dragCol] = w0;
    t->colw[g_dragCol + 1] = g_dragTot - w0;

    Relayout();
    InvalidateRect(g_main, NULL, FALSE);
}

static void DoItem(int id)
{
    {
        switch (id)
        {
        case ID_NEW:    DoNew(); break;
        case ID_DIA_NEW:  DiaOpenPath(NULL); break;
        case ID_DIA_OPEN: DiaOpenDlg(); break;
        case ID_OPEN:   DoOpen(); break;
        case ID_SAVE:   DoSave(); break;
        case ID_TXT:    DoExportTxt(); break;
        case ID_EXP_QROF: DoExportQrof(); break;
        case ID_EXP_RTF:  DoExportRtf(); break;
        case ID_BOLD:
        {
            int s, b, u;
            QDocCharFmtAt(&g_doc, g_doc.pos, &s, &b, &u);
            ApplyCharSel(1, b ? 0 : 1);
            break;
        }
        case ID_UNDER:
        {
            int s, b, u;
            QDocCharFmtAt(&g_doc, g_doc.pos, &s, &b, &u);
            ApplyCharSel(2, u ? 0 : 1);
            break;
        }
        case ID_ITAL:
        {
            int s, b, u, it, v, fc; unsigned int co;
            QDocCharFmtEx(&g_doc, g_doc.pos, &s, &b, &u, &it, &v, &fc, &co);
            ApplyCharSel(3, it ? 0 : 1);
            break;
        }
        case ID_SUP:
        {
            int s, b, u, it, v, fc; unsigned int co;
            QDocCharFmtEx(&g_doc, g_doc.pos, &s, &b, &u, &it, &v, &fc, &co);
            ApplyCharSel(4, v == 1 ? 0 : 1);
            break;
        }
        case ID_SUB:
        {
            int s, b, u, it, v, fc; unsigned int co;
            QDocCharFmtEx(&g_doc, g_doc.pos, &s, &b, &u, &it, &v, &fc, &co);
            ApplyCharSel(4, v == -1 ? 0 : -1);
            break;
        }
        case ID_COLOR:
        {
            static const unsigned int PAL[5] = { 0x000000, 0xC00000, 0x0000C0, 0x007A33, 0xB8860B };
            int s, b, u, it, v, fc; unsigned int co;
            QDocCharFmtEx(&g_doc, g_doc.pos, &s, &b, &u, &it, &v, &fc, &co);
            int idx = 0;
            for (int k = 0; k < 5; k++) if (PAL[k] == co) { idx = (k + 1) % 5; break; }
            ApplyCharSel(6, (int)PAL[idx]);
            break;
        }
        case ID_FACE:
        {
            int s, b, u, it, v, fc; unsigned int co;
            QDocCharFmtEx(&g_doc, g_doc.pos, &s, &b, &u, &it, &v, &fc, &co);
            ApplyCharSel(5, (fc + 1) % 8);
            break;
        }
        case ID_SHEETADD:
            int n = QRefSheetCount(&g_sheet);
            wchar_t nm[32];
            wsprintfW(nm, L"工作表%d", n + 1);
            QRefSheetAdd(&g_sheet, nm);
            ShAfterEdit();
            break;
        case ID_SHEETNEXT:
        {
            int n = QRefSheetCount(&g_sheet);
            if (n > 1) QRefSheetSelect(&g_sheet, (QRefSheetCur(&g_sheet) + 1) % n);
            ShAfterEdit();
            break;
        }
        case ID_NUMFMT:
        {
            QRefCellT *cp = QRefCellP(&g_sheet, g_sheet.cr, g_sheet.cc);
            if (cp) QRefSetFmt(&g_sheet, g_sheet.cr, g_sheet.cc, (cp->fmt + 1) % 6);
            ShAfterEdit();
            break;
        }
        case ID_SIZE:
        {
            int s, b, u;
            QDocCharFmtAt(&g_doc, g_doc.pos, &s, &b, &u);
            int next = s;
            for (int k = 0; k < 5; k++) if (FONT_PT[k] > s) { next = FONT_PT[k]; break; }
            if (next == s) next = FONT_PT[0];
            ApplyCharSel(0, next);
            break;
        }
        case ID_LINE:
            g_lineIdx = (g_lineIdx + 1) % 3;
            ApplyParaSel(1, g_lineIdx);
            break;
        case ID_INDENT:
            g_indent = !g_indent;
            ApplyParaSel(2, g_indent);
            break;
        case ID_LEFT:   ApplyParaSel(0, 0); g_activeTab = TAB_HOME; break;
        case ID_CENTER: ApplyParaSel(0, 1); break;
        case ID_RIGHT:  ApplyParaSel(0, 2); break;
        case ID_ZOOM_IN:  g_zoomUI *= 1.15; if (g_zoomUI > 2.5) g_zoomUI = 2.5; Relayout(); InvalidateRect(g_main, NULL, FALSE); break;
        case ID_ZOOM_OUT: g_zoomUI /= 1.15; if (g_zoomUI < 0.3) g_zoomUI = 0.3; Relayout(); InvalidateRect(g_main, NULL, FALSE); break;
        case ID_ZOOM_100: g_zoomUI = 1.0; Relayout(); InvalidateRect(g_main, NULL, FALSE); break;
        case ID_IMG:      DoInsertImage(); break;
        case ID_TBL:      DoInsertTable(); break;
        case ID_HDR:      DoHeader(); break;
        case ID_FTR:      DoFooter(); break;
        case ID_PAGE:     DoPageSetup(); break;
        case ID_PDF:      DoExportPdf(); break;
        case ID_PRINT:    DoPrint(); break;
        case ID_LIST:     ApplyList(1); break;
        case ID_NUM:      ApplyList(2); break;
        case ID_SPACE:    DoSpacing(); break;
        case ID_STY_B:    DoSty(QSTY_BODY); break;
        case ID_STY_H1:   DoSty(QSTY_H1); break;
        case ID_STY_H2:   DoSty(QSTY_H2); break;
        case ID_STY_H3:   DoSty(QSTY_H3); break;
        case ID_TOC_INS:  DoTocInsert(); break;
        case ID_TOC_UPD:  DoTocUpdate(); break;
        case ID_CMT_ADD:  DoCmtAdd(); break;
        case ID_CMT_LST:  DoCmtList(); break;
        case ID_CMT_DEL:  DoCmtDel(); break;
        case ID_TRACK:    DoTrack(); break;
        case ID_REV_ACC:  DoRevApply(1); break;
        case ID_REV_REJ:  DoRevApply(0); break;
        case ID_FIND:     DoFind(); break;
        case ID_REPL:     DoReplace(); break;
        case ID_COPY:     CopySel(FALSE); break;
        case ID_CUT:      CopySel(TRUE); break;
        case ID_PASTE:    Paste(); break;
        case ID_MRGR:     DoMerge(1); break;
        case ID_MRGD:     DoMerge(0); break;
        case ID_BORD:     DoBorder(); break;
        case ID_TBHR:     DoTableHeader(); break;
        case ID_DOCX:     DoOpenDocx(); break;
        case ID_EXP_DOCX: DoExportDocx(); break;
        case ID_EXP_XLSX: DoExportXlsx(); break;
        case ID_EXP_PPTX: DoExportPptx(); break;
        case ID_SAVEDOC:
            MessageBoxW(g_main,
                L"现在直接写 .docx 了。\n\n"
                L"打开 .docx 改完按保存，就回写到原文件，同时留一份同名 .bak。\n"
                L"要另存就点「导出 DOCX」。",
                L"Quiddre Officer", MB_OK | MB_ICONINFORMATION);
            break;
        case ID_PAPER_A4:
        case ID_PAPER_LT:
            g_paper = (id == ID_PAPER_LT) ? 1 : 0;
            QDocPageSetup(&g_doc, g_paper, g_doc.ml, g_doc.mt, g_doc.mr, g_doc.mb);
            Relayout();
            break;
        case ID_MRG_C:
        case ID_MRG_W:
        case ID_MRG_N:
            g_mrgIdx = (id == ID_MRG_C) ? 0 : (id == ID_MRG_W ? 1 : 2);
            QDocPageSetup(&g_doc, g_paper, MRG_VAL[g_mrgIdx][0], MRG_VAL[g_mrgIdx][1],
                          MRG_VAL[g_mrgIdx][2], MRG_VAL[g_mrgIdx][3]);
            Relayout();
            break;
        case ID_PAGE_SETUP:
            DoPageSetup();
            g_paper = (g_doc.pw == 816) ? 1 : 0;
            Relayout();
            break;
        case ID_SIZE_UP:
        case ID_SIZE_DN:
        {
            int s, b, u;
            QDocCharFmtAt(&g_doc, g_doc.pos, &s, &b, &u);
            int next = s;
            if (id == ID_SIZE_UP)
            {
                for (int k = 0; k < 5; k++) if (FONT_PT[k] > s) { next = FONT_PT[k]; break; }
            }
            else
            {
                for (int k = 4; k >= 0; k--) if (FONT_PT[k] < s) { next = FONT_PT[k]; break; }
            }
            if (next != s) ApplyCharSel(0, next);
            break;
        }
        case ID_LIST_OFF: ApplyList(0); break;
        case ID_UNDO:
            UndoPop(); AfterEdit(); break;
        case ID_REDO:
            RedoPop(); break;
        case ID_BORD_ON:
        case ID_BORD_OFF:
        case ID_BORD_T:
        case ID_BORD_R:
        case ID_BORD_B:
        case ID_BORD_L:
        {
            int cell = 0;
            int tb = CurCell(&cell);
            if (tb < 0) { MessageBoxW(g_main, L"请先把光标放进表格里。", L"表格边框", MB_OK | MB_ICONINFORMATION); break; }
            int par = 0, off = 0;
            QDocLocate(&g_doc, g_doc.pos, &par, &off);
            int mask = g_doc.paras[par].cborder[cell];
            int bit = (id == ID_BORD_T) ? 1 : (id == ID_BORD_R ? 2 : (id == ID_BORD_B ? 4 : 8));
            UndoPush();
            if (id == ID_BORD_ON)       QDocTableBorder(&g_doc, par, cell, 15, 1);
            else if (id == ID_BORD_OFF) QDocTableBorder(&g_doc, par, cell, 15, 0);
            else                        QDocTableBorder(&g_doc, par, cell, bit, (mask & bit) ? 0 : 1);
            AfterEdit();
            break;
        }
        case ID_QREF:
            SheetMode(1);
            break;
        case ID_SH_NEW:  SheetNew(); break;
        case ID_SH_BACK: SheetMode(0); break;
        case ID_SH_TXT:  SheetExportTxt(); break;
        case ID_SH_ADDR:
            if (g_pageTab == 1)
            {
                int r = QRefAddRow(&g_sheet, g_sheet.cr);
                if (r >= 0) { g_sheet.cr = r; g_sheet.ce = 0; ShEnsureVisible(); }
            }
            break;
        case ID_SH_ADDC:
            if (g_pageTab == 1)
            {
                int c = QRefAddCol(&g_sheet, g_sheet.cc);
                if (c >= 0) { g_sheet.cc = c; g_sheet.ce = 0; ShEnsureVisible(); }
            }
            break;
        case ID_SH_DELR: if (g_pageTab == 1) QRefDelRow(&g_sheet, g_sheet.cr); break;
        case ID_SH_DELC: if (g_pageTab == 1) QRefDelCol(&g_sheet, g_sheet.cc); break;
        case ID_SH_CLR:  if (g_pageTab == 1) QRefClearAll(&g_sheet); break;
        case ID_SH_SORTA:
        case ID_SH_SORTD:
            if (g_pageTab == 1)
            {
                if (g_sheet.rows < 2)
                {
                    MessageBoxW(g_main, L"至少要两行才有得排", L"排序", MB_ICONINFORMATION);
                    break;
                }
                if (QRefFrzR(&g_sheet) < 1) QRefSetFreeze(&g_sheet, 1, QRefFrzC(&g_sheet));
                QRefSortRows(&g_sheet, g_sheet.cc, id == ID_SH_SORTA ? 1 : 0);
                QRefFilter(&g_sheet, g_sheet.cc, NULL);      /* 排完把筛选清掉，免得看着像丢了行 */
                g_sheetScroll = 0;
                g_sheetScrollX = 0;
                ShAfterEdit();
            }
            break;
        case ID_SH_FILTER:
            if (g_pageTab == 1)
            {
                wchar_t fbuf[128];
                fbuf[0] = 0;
                if (!PromptText(L"筛选这一列", L"输入关键字，只留包含它的行；留空回车就是取消筛选",
                                fbuf, fbuf, 128)) break;
                QRefFilter(&g_sheet, g_sheet.cc, fbuf[0] ? fbuf : NULL);
                g_sheetScroll = 0;
                g_sheetScrollX = 0;
                ShAfterEdit();
            }
            break;
        case ID_SH_FREEZE:
            if (g_pageTab == 1)
            {
                if (QRefFrzR(&g_sheet) > 0 || QRefFrzC(&g_sheet) > 0) QRefSetFreeze(&g_sheet, 0, 0);
                else QRefSetFreeze(&g_sheet, 1, 1);
                g_sheetScroll = 0;
                g_sheetScrollX = 0;
                ShAfterEdit();
            }
            break;
        case ID_SH_CHART:
            if (g_pageTab == 1) { g_chartOn = 1; InvalidateRect(g_main, NULL, FALSE); }
            break;
        case ID_SH_MRGR:
            if (g_pageTab == 1)
            {
                if (g_sheet.cc + 1 < g_sheet.cols)
                {
                    QRefAddMerge(&g_sheet, g_sheet.cr, g_sheet.cc, g_sheet.cr, g_sheet.cc + 1);
                    ShAfterEdit();
                }
                else MessageBoxW(g_main, L"右边没格子了", L"合并", MB_ICONINFORMATION);
            }
            break;
        case ID_SH_MRGD:
            if (g_pageTab == 1)
            {
                if (g_sheet.cr + 1 < g_sheet.rows)
                {
                    QRefAddMerge(&g_sheet, g_sheet.cr, g_sheet.cc, g_sheet.cr + 1, g_sheet.cc);
                    ShAfterEdit();
                }
                else MessageBoxW(g_main, L"下面没格子了", L"合并", MB_ICONINFORMATION);
            }
            break;
        case ID_SH_UNMGR:
            if (g_pageTab == 1)
            {
                QRefDelMerge(&g_sheet, g_sheet.cr, g_sheet.cc);
                ShAfterEdit();
            }
            break;
        case ID_SL_NEW:  SlideNew(); break;
        case ID_SL_BACK: SlideMode(0); break;
        case ID_SL_ADD:
            if (g_pageTab == 2)
            {
                int np = QSlAddPage(&g_deck, g_deck.cur);
                if (np >= 0) { g_deck.cur = np; g_deck.cb = 0; g_deck.care = 0; g_deck.dirty = 1; }
            }
            break;
        case ID_SL_DEL:
            if (g_pageTab == 2 && QSlDelPage(&g_deck, g_deck.cur))
            {
                if (g_deck.cur >= g_deck.np) g_deck.cur = g_deck.np - 1;
                if (g_deck.cur < 0) g_deck.cur = 0;
                g_deck.cb = 0; g_deck.care = 0; g_deck.dirty = 1;
            }
            break;
        case ID_SL_UP: if (g_pageTab == 2) QSlMovePage(&g_deck, g_deck.cur, -1); break;
        case ID_SL_DN: if (g_pageTab == 2) QSlMovePage(&g_deck, g_deck.cur, 1); break;
        case ID_SL_BOX:
            if (g_pageTab == 2)
            {
                int nb = QSlAddBox(&g_deck, g_deck.cur);
                if (nb >= 0) { g_deck.cb = nb; g_deck.care = 0; g_deck.dirty = 1; SlEnsure(); }
            }
            break;
        case ID_SL_COLOR:
            if (QSlCycleColor(&g_deck, g_deck.cur, g_deck.cb)) { g_deck.dirty = 1; SlEnsure(); }
            break;
        case ID_SL_RECT:
        case ID_SL_ARROW:
        case ID_SL_ELLIPSE:
            if (g_pageTab == 2)
            {
                int nb = QSlAddBox(&g_deck, g_deck.cur);
                if (nb >= 0)
                {
                    QSlBox *bx = &g_deck.p[g_deck.cur].b[nb];
                    int cmd = id;
                    if (cmd == ID_SL_RECT) bx->kind = 2;
                    else if (cmd == ID_SL_ARROW) bx->kind = 5;
                    else bx->kind = 4;
                    if (bx->kind == 5) { bx->w = 220; bx->h = 70; }
                    else { bx->w = 180; bx->h = 120; }
                    g_deck.cb = nb; g_deck.care = 0; g_deck.dirty = 1; SlEnsure();
                }
            }
            break;
        case ID_SL_DELBOX:
            if (g_pageTab == 2 && QSlDelBox(&g_deck, g_deck.cur, g_deck.cb))
            {
                int nb = g_deck.p[g_deck.cur].nb;
                if (g_deck.cb >= nb) g_deck.cb = nb - 1;
                if (g_deck.cb < 0) g_deck.cb = 0;
                g_deck.care = 0; g_deck.dirty = 1;
            }
            break;
        case ID_SL_SZUP:
        case ID_SL_SZDN:
            if (g_pageTab == 2)
            {
                QSlBox *b = &g_deck.p[g_deck.cur].b[g_deck.cb];
                b->pt += (id == ID_SL_SZUP) ? 2 : -2;
                if (b->pt < 6) b->pt = 6;
                if (b->pt > 120) b->pt = 120;
                g_deck.dirty = 1;
            }
            break;
        case ID_SL_BOLD:
            if (g_pageTab == 2)
            {
                QSlBox *b = &g_deck.p[g_deck.cur].b[g_deck.cb];
                b->bold = b->bold ? 0 : 1;
                g_deck.dirty = 1;
            }
            break;
        case ID_SL_AL:
        case ID_SL_AC:
        case ID_SL_AR:
            if (g_pageTab == 2)
            {
                QSlBox *b = &g_deck.p[g_deck.cur].b[g_deck.cb];
                if (b->kind == 1) break;
                b->align = (id == ID_SL_AC) ? 1 : (id == ID_SL_AR) ? 2 : 0;
                g_deck.dirty = 1;
            }
            break;
        case ID_SL_IMG:    if (g_pageTab == 2) SlInsertImage(); break;
        case ID_SL_DELIMG: if (g_pageTab == 2) SlDelImage(); break;
        case ID_SL_FIT:    if (g_pageTab == 2) SlFitImage(); break;
        case ID_SL_IMGBIG: if (g_pageTab == 2) SlScaleImage(1); break;
        case ID_SL_IMGSML: if (g_pageTab == 2) SlScaleImage(0); break;
        case ID_SH_IMG:
        {
            if (g_pageTab != 1) break;
            wchar_t path[MAX_PATH];
            if (!PickPath(FALSE,
                          L"图片 (*.png;*.jpg;*.jpeg;*.bmp;*.gif)\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0所有文件\0*.*\0",
                          L"png", path))
                break;
            ShInsertImageFile(path);
            break;
        }
        case ID_SH_DELIMG:
            if (g_pageTab == 1)
            {
                if (!QRefCellImage(&g_sheet, g_sheet.cr, g_sheet.cc, NULL))
                    MessageBoxW(g_main, L"当前这一格里没有图片。", L"Quiddre Officer",
                                MB_ICONINFORMATION);
                else
                {
                    QRefClearCellImage(&g_sheet, g_sheet.cr, g_sheet.cc);
                    QRefSetRowH(&g_sheet, g_sheet.cr, QREF_ROWH);   /* 行高缩回默认 */
                    ShAfterEdit();
                }
            }
            break;
        case ID_ABOUT:
        {
            wchar_t about[640];
            wsprintfW(about, L"%s %s\n\n" COPYRIGHT_LINE1 L"\n" COPYRIGHT_LINE2
                      L"\n\n自研排版内核第一层：行盒断行、段落流、A4 分页",
                      APP_NAME, APP_VER);
            MessageBoxW(g_main, about, L"关于 Quiddre Officer", MB_OK | MB_ICONINFORMATION);
            break;
        }
        default: break;
        }
        InvalidateRect(g_main, NULL, FALSE);
    }
}

static void HitItem(int x, int y)
{
    for (int i = 0; i < g_itemCount; i++)
    {
        RibbonItem *it = &g_items[i];
        if (it->tab != g_activeTab) continue;
        if (x < it->x || x >= it->x + it->w || y < it->y || y >= it->y + it->h) continue;
        DoItem(it->id);
        return;
    }
}

static int HitTab(int x, int y)
{
    if (y < TITLE_H || y >= TITLE_H + TABS_H) return -1;
    for (int i = 0; i < TAB_COUNT; i++)
    {
        if (!TabEnabled(i)) continue;
        if (x >= g_tabRects[i].left && x < g_tabRects[i].right) return i;
    }
    return -1;
}

/* 标题栏：-1 无 0 最小化 1 最大化 2 关闭 3 文档 4 Qref */
static int HitTitle(int x, int y)
{
    if (y >= TITLE_H) return -1;
    for (int i = 0; i < 3; i++)
        if (x >= g_winRects[i].left && x < g_winRects[i].right) return i;
    for (int i = 0; i < 3; i++)
        if (x >= g_swRects[i].left && x < g_swRects[i].right &&
            y >= g_swRects[i].top && y < g_swRects[i].bottom) return 3 + i;
    return -1;
}

static int HitThumb(int x, int y)
{
    if (x >= LEFT_W) return -1;
    for (int i = 0; i < g_thumbCount; i++)
        if (x >= g_thumbRects[i].left - 4 && x < g_thumbRects[i].right + 4 &&
            y >= g_thumbRects[i].top - 4 && y < g_thumbRects[i].bottom + 18) return i;
    return -1;
}

static int HitRight(int x, int y)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    if (x < rc.right - RIGHT_W) return -1;
    for (int i = 0; i < g_rbN; i++)
        if (x >= g_rbRects[i].left && x < g_rbRects[i].right &&
            y >= g_rbRects[i].top && y < g_rbRects[i].bottom) return g_rbIds[i];
    return -1;
}

/* ---------- 鼠标定位 ---------- */

static BOOL HitPage(int mx, int my, int *page, int *lx, int *ly)
{
    for (int i = 0; i < g_lay.n; i++)
    {
        RECT pr;
        PageRect(i, &pr);
        if (mx < pr.left || mx >= pr.right || my < pr.top || my >= pr.bottom) continue;
        *page = i;
        *lx = (int)((mx - pr.left) / g_scale);
        *ly = (int)((my - pr.top) / g_scale);
        return TRUE;
    }
    return FALSE;
}

/* ---------- 窗口 ---------- */

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HDC screen = GetDC(hwnd);
        int dpi = GetDeviceCaps(screen, LOGPIXELSY);
        ReleaseDC(hwnd, screen);
        g_fontUI = CreateFontW(-MulDiv(9, dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                               DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH, L"微软雅黑");
        g_fontSmall = CreateFontW(-MulDiv(8, dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                                  DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH, L"微软雅黑");
        g_fontRib = CreateFontW(-MulDiv(9, dpi, 96), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0,
                                DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH, L"微软雅黑");
        g_fontTiny = CreateFontW(-MulDiv(8, dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                                 DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH, L"微软雅黑");
        g_fontDoc = CreateFontW(-MulDiv(10, dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                                DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH, L"宋体");

        LoadLibraryW(L"Msftedit.dll");
        g_rtf = CreateWindowExW(0, MSFTEDIT_CLASS, L"",
                                WS_POPUP, 0, 0, 100, 100,
                                hwnd, NULL, GetModuleHandleW(NULL), NULL);
        if (!g_rtf) return -1;

        QDocInit(&g_doc);
        QRefInit(&g_sheet);
        g_sheetInited = 1;
        LayoutRibbon();
        Relayout();
        SetTimer(hwnd, ID_TIMER, 530, NULL);
        return 0;
    }
    case WM_SIZE:
        LayoutRibbon();
        Relayout();
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;
    case WM_COMMAND:
        if (HIWORD(wp) == 0)
        {
            if (LOWORD(wp) == 1099) { DumpLayout(); return 0; }
            DoItem(LOWORD(wp));
        }
        return 0;
    case WM_PAINT:
        PaintMain();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
        g_caretOn = !g_caretOn;
        if (++g_autoTick >= 113) { g_autoTick = 0; AutosaveTick(); }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_VSCROLL:
    {
        if (g_pageTab == 1) return 0;
        SCROLLINFO si;
        ZeroMemory(&si, sizeof(si));
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL | SIF_TRACKPOS;
        GetScrollInfo(hwnd, SB_VERT, &si);
        int old = si.nPos;
        switch (LOWORD(wp))
        {
        case SB_LINEUP:   si.nPos -= 24; break;
        case SB_LINEDOWN: si.nPos += 24; break;
        case SB_PAGEUP:   si.nPos -= ViewH(); break;
        case SB_PAGEDOWN: si.nPos += ViewH(); break;
        case SB_THUMBTRACK:    si.nPos = si.nTrackPos; break;
        case SB_THUMBPOSITION: si.nPos = HIWORD(wp);   break;
        default: return 0;
        }
        if (si.nPos > si.nMax - (int)si.nPage + 1) si.nPos = si.nMax - (int)si.nPage + 1;
        if (si.nPos < si.nMin) si.nPos = si.nMin;
        if (si.nPos != old) { g_scroll = si.nPos; UpdateScrollbar(); InvalidateRect(hwnd, NULL, FALSE); }
        return 0;
    }
    case WM_MOUSEWHEEL:
    {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (g_pageTab == 2) { SlWheel(delta); return 0; }
        if (g_pageTab == 1)
        {
            if (GetKeyState(VK_SHIFT) & 0x8000) g_sheetScrollX -= delta / 120 * 60;
            else g_sheetScroll -= delta / 120 * 60;
            if (g_sheetScroll < 0) g_sheetScroll = 0;
            if (g_sheetScrollX < 0) g_sheetScrollX = 0;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        g_scroll -= delta / 120 * 60;
        if (g_scroll < 0) g_scroll = 0;
        UpdateScrollbar();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_NCHITTEST:
    {
        LRESULT r = DefWindowProcW(hwnd, msg, wp, lp);
        if (r != HTCLIENT) return r;            /* 边框留给系统做拉伸 */
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        if (pt.y < TITLE_H && HitTitle(pt.x, pt.y) < 0) return HTCAPTION;
        return HTCLIENT;
    }

    case WM_MOUSEMOVE:
    {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        RECT rc0;
        GetClientRect(hwnd, &rc0);
        if ((wp & MK_LBUTTON) && g_dragTbl >= 0)
        {
            int page, lx, ly;
            if (HitPage(x, y, &page, &lx, &ly)) DragColTo(lx);
            return 0;
        }
        if (wp & MK_LBUTTON)
        {
            int page, lx, ly;
            if (HitPage(x, y, &page, &lx, &ly))
            {
                g_doc.pos = LayoutHitTest(&g_lay, &g_doc, page, lx, ly);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        int ht = HitTab(x, y);
        int hi = -1, hw = -1, hr = -1, hth = -1;
        if (ht < 0 && y >= TITLE_H + TABS_H)
        {
            for (int i = 0; i < g_itemCount; i++)
            {
                RibbonItem *it = &g_items[i];
                if (it->tab != g_activeTab) continue;
                if (x >= it->x && x < it->x + it->w && y >= it->y && y < it->y + it->h) { hi = i; break; }
            }
        }
        if (y < TITLE_H) hw = HitTitle(x, y);
        if (y >= TOP_H) { hr = HitRight(x, y); hth = HitThumb(x, y); }
        if (ht != g_hoverTab || hi != g_hoverItem || hw != g_hoverWin ||
            hr != g_hoverRb || hth != g_hoverThumb)
        {
            g_hoverTab = ht;
            g_hoverItem = hi;
            g_hoverWin = hw;
            g_hoverRb = hr;
            g_hoverThumb = hth;
            RECT bar = { 0, 0, 4000, TOP_H };
            InvalidateRect(hwnd, &bar, FALSE);
            RECT right = { rc0.right - RIGHT_W, TOP_H, rc0.right, rc0.bottom };
            InvalidateRect(hwnd, &right, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN:
    {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        RECT rc;
        GetClientRect(hwnd, &rc);
        SetFocus(hwnd);

        /* 标题栏 */
        int hw = HitTitle(x, y);
        if (hw == 0) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
        if (hw == 1)
        {
            WINDOWPLACEMENT wpz;
            wpz.length = sizeof(wpz);
            GetWindowPlacement(hwnd, &wpz);
            ShowWindow(hwnd, wpz.showCmd == SW_MAXIMIZE ? SW_RESTORE : SW_MAXIMIZE);
            return 0;
        }
        if (hw == 2) { PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0; }
        if (hw == 3) { SlideMode(0); return 0; }
        if (hw == 4) { SheetMode(1); return 0; }
        if (hw == 5) { SlideMode(1); return 0; }

        /* 选项卡 */
        int ht = HitTab(x, y);
        if (ht >= 0)
        {
            g_activeTab = ht;
            g_hoverItem = -1;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        /* 功能区 */
        if (y >= TITLE_H + TABS_H && y < TOP_H) { HitItem(x, y); return 0; }

        /* QRSL 幻灯片：点缩略图 / 属性按钮 / 画布 */
        if (g_pageTab == 2)
        {
            if (y >= TOP_H && y < rc.bottom - STATUS_H) SlHit(x, y);
            return 0;
        }

        /* Qref 表格：点格子 */
        if (g_pageTab == 1)
        {
            if (g_chartOn)
            {
                ChartClick(x, y);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (y >= TOP_H && y < rc.bottom - STATUS_H)
            {
                int r = 0, c = 0;
                if (ShHit(x, y, &r, &c))
                {
                    g_sheet.cr = r;
                    g_sheet.cc = c;
                    g_caretOn = 1;
                    SetCapture(hwnd);
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
                /* 点列标字母：只选这一列 */
                int lc = 0;
                if (ShHitCol(x, y, &lc))
                {
                    g_sheet.cc = lc;
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
                /* 点行号：整行选中（光标落到该行第一格） */
                if (x >= SH_PAD && x < SH_PAD + SH_HDRW && y >= ShBodyT())
                {
                    int cy = y - ShBodyT() + g_sheetScroll, acc2 = 0, rr = -1;
                    for (int i = 0; i < g_sheet.rows; i++)
                    {
                        int rh = QRefRowH(&g_sheet, i);
                        if (cy >= acc2 && cy < acc2 + rh) { rr = i; break; }
                        acc2 += rh;
                    }
                    if (rr >= 0 && rr < g_sheet.rows)
                    {
                        g_sheet.cr = rr; g_sheet.cc = 0; g_sheet.ce = 0;
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    return 0;
                }
            }
            return 0;
        }

        /* 左栏缩略图：跳到那一页 */
        if (x < LEFT_W)
        {
            int th = HitThumb(x, y);
            if (th >= 0 && th < g_lay.n)
            {
                int ph = (int)(DocPH() * g_scale) + PAGE_GAP;
                g_scroll = th * ph;
                UpdateScrollbar();
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        /* 右栏属性 */
        if (x >= rc.right - RIGHT_W)
        {
            int id = HitRight(x, y);
            if (id >= 200 && id <= 202) { g_rbTab = id - 200; InvalidateRect(hwnd, NULL, FALSE); return 0; }
            if (id > 0) DoItem(id);
            return 0;
        }

        int page, lx, ly;
        if (HitPage(x, y, &page, &lx, &ly))
        {
            /* 先看是不是点在列边界上：是就起拖，不要动光标 */
            int tb = -1, cl = -1;
            if (ColEdgeAt(page, lx, ly, &tb, &cl))
            {
                QTable *t = &g_doc.tbls[tb];
                g_dragTbl = tb;
                g_dragCol = cl;
                g_dragX0 = lx;
                g_dragW0 = t->colw[cl];
                g_dragTot = t->colw[cl] + t->colw[cl + 1];
                UndoPush();
                SetCapture(hwnd);
                return 0;
            }

            int pos = LayoutHitTest(&g_lay, &g_doc, page, lx, ly);
            g_doc.pos = pos;
            g_doc.anchor = pos;
            g_caretOn = 1;
            QDocSyncCaretFmt(&g_doc);
            SetCapture(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_dragTbl >= 0) g_dragTbl = g_dragCol = -1;
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;

    case WM_CHAR:
        if (g_pageTab == 2)
        {
            if (wp == 8) { SlBack(); return 0; }
            if (wp == 9 || wp == 13 || wp == 27) return 0;   /* 交给 WM_KEYDOWN */
            if (wp >= 32 && wp != 127) { SlChar((wchar_t)wp); return 0; }
            return 0;
        }
        if (g_pageTab == 1)
        {
            if (wp == 8) { ShBackspace(); return 0; }
            if (wp == 9 || wp == 13 || wp == 27) return 0;   /* 交给 WM_KEYDOWN */
            if (wp >= 32) { ShChar((wchar_t)wp); return 0; }
            return 0;
        }
        if (wp == 8)  { Backspace(); return 0; }
        if (wp == 13)
        {
            int par, off;
            QDocLocate(&g_doc, g_doc.pos, &par, &off);
            UndoPush();
            if (g_doc.paras[par].inTable)
            {
                int np = QDocTableAddRow(&g_doc, par);     /* 表内回车 = 加一行 */
                if (np >= 0) g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, np, 0);
            }
            else QDocSplitPara(&g_doc);
            QDocSyncCaretFmt(&g_doc);
            AfterEdit();
            return 0;
        }
        if (wp == 27) return 0;
        if (wp >= 32)
        {
            wchar_t c = (wchar_t)wp;
            InsertText(&c, 1);
        }
        return 0;

    case WM_KEYDOWN:
    {
        BOOL ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        BOOL shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

        if (g_pageTab == 2)
        {
            if (wp == VK_F12) { DumpLayout(); return 0; }
            if (SlKey(wp, shift, ctrl)) { InvalidateRect(hwnd, NULL, FALSE); return 0; }
            return 0;
        }

        if (g_pageTab == 1)
        {
            int len = QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc);
            switch (wp)
            {
            case VK_LEFT:
                if (g_sheet.ce > 0) { g_sheet.ce--; ShAfterEdit(); }
                else ShMove(0, -1);
                return 0;
            case VK_RIGHT:
                if (g_sheet.ce < len) { g_sheet.ce++; ShAfterEdit(); }
                else ShMove(0, 1);
                return 0;
            case VK_UP:    ShMove(-1, 0); return 0;
            case VK_DOWN:  ShMove(1, 0);  return 0;
            case VK_TAB:   ShJump(shift); return 0;
            case VK_RETURN: ShMove(shift ? -1 : 1, 0); return 0;
            case VK_HOME:  g_sheet.ce = 0; ShAfterEdit(); return 0;
            case VK_END:   g_sheet.ce = len; ShAfterEdit(); return 0;
            case VK_DELETE: ShDelete(); return 0;
            case VK_BACK:  ShBackspace(); return 0;
            case 'S': if (ctrl) { SheetSave(); return 0; } break;
            case 'C': if (ctrl) { ShCopy(FALSE); return 0; } break;
            case 'X': if (ctrl) { ShCopy(TRUE); return 0; } break;
            case 'V': if (ctrl) { ShPaste(); return 0; } break;
            case VK_ESCAPE:
                if (g_chartOn) { g_chartOn = 0; InvalidateRect(g_main, NULL, FALSE); }
                return 0;
            case VK_F12: DumpLayout(); return 0;
            }
            return 0;
        }

        switch (wp)
        {
        case VK_LEFT:  MoveCaret(-1, shift); return 0;
        case VK_RIGHT: MoveCaret(1, shift); return 0;
        case VK_UP:    MoveVertical(-1, shift); return 0;
        case VK_DOWN:  MoveVertical(1, shift); return 0;
        case VK_HOME:  HomeEnd(FALSE, ctrl, shift); return 0;
        case VK_END:   HomeEnd(TRUE, ctrl, shift); return 0;
        case VK_DELETE: DeleteForward(); return 0;
        case VK_TAB:   TableCellJump(shift); return 0;
        case 'A': if (ctrl) { SelectAll(); return 0; } break;
        case 'S': if (ctrl) { DoSave(); return 0; } break;
        case 'C': if (ctrl) { CopySel(FALSE); return 0; } break;
        case 'X': if (ctrl) { CopySel(TRUE); return 0; } break;
        case 'V': if (ctrl) { Paste(); return 0; } break;
        case 'F': if (ctrl) { DoFind(); return 0; } break;
        case 'H': if (ctrl) { DoReplace(); return 0; } break;
        case 'P': if (ctrl) { DoPrint(); return 0; } break;
        case 'Z': if (ctrl) { UndoPop(); AfterEdit(); return 0; } break;
        case VK_F12:
            DumpLayout();
            return 0;
        case VK_ESCAPE:
            g_doc.anchor = g_doc.pos;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    }

    case WM_IME_STARTCOMPOSITION:
    {
        int page, x, y, h;
        if (g_pageTab == 2)
        {
            COMPOSITIONFORM cf;
            cf.dwStyle = CFS_POINT;
            cf.ptCurrentPos.x = g_slOx + (int)(g_deck.p[g_deck.cur].b[g_deck.cb].x * g_slScale) + 10;
            cf.ptCurrentPos.y = g_slOy + (int)(g_deck.p[g_deck.cur].b[g_deck.cb].y * g_slScale) + 30;
            HIMC himc = ImmGetContext(hwnd);
            if (himc) { ImmSetCompositionWindow(himc, &cf); ImmReleaseContext(hwnd, himc); }
            return 0;
        }
        if (g_pageTab == 1)
        {
            COMPOSITIONFORM cf;
            cf.dwStyle = CFS_POINT;
            cf.ptCurrentPos.x = ShColX(g_sheet.cc) + 5;
            cf.ptCurrentPos.y = ShRowY(g_sheet.cr) + QRefRowH(&g_sheet, g_sheet.cr) - 2;
            HIMC himc = ImmGetContext(hwnd);
            if (himc) { ImmSetCompositionWindow(himc, &cf); ImmReleaseContext(hwnd, himc); }
            return 0;
        }
        if (LayoutCaretRect(&g_lay, &g_doc, g_doc.pos, &page, &x, &y, &h))
        {
            RECT pr;
            PageRect(page, &pr);
            COMPOSITIONFORM cf;
            cf.dwStyle = CFS_POINT;
            cf.ptCurrentPos.x = pr.left + (int)(x * g_scale);
            cf.ptCurrentPos.y = pr.top + (int)((y + h) * g_scale);
            HIMC himc = ImmGetContext(hwnd);
            if (himc) { ImmSetCompositionWindow(himc, &cf); ImmReleaseContext(hwnd, himc); }
        }
        return 0;
    }
    case WM_IME_COMPOSITION:
    {
        HIMC himc = ImmGetContext(hwnd);
        if (himc)
        {
            if (lp & GCS_RESULTSTR)
            {
                LONG n = ImmGetCompositionStringW(himc, GCS_RESULTSTR, NULL, 0);
                if (n > 0)
                {
                    wchar_t *buf = (wchar_t *)malloc((size_t)n + sizeof(wchar_t));
                    ImmGetCompositionStringW(himc, GCS_RESULTSTR, buf, n);
                    int cnt = n / (int)sizeof(wchar_t);
                    if (g_pageTab == 1)
                    {
                        for (int k = 0; k < cnt; k++) ShChar(buf[k]);
                    }
                    else if (g_pageTab == 2)
                    {
                        for (int k = 0; k < cnt; k++) SlChar(buf[k]);
                    }
                    else InsertText(buf, cnt);
                    free(buf);
                }
                g_compLen = 0;
            }
            else if (lp & GCS_COMPSTR)
            {
                LONG n = ImmGetCompositionStringW(himc, GCS_COMPSTR, NULL, 0);
                if (n > 0 && n < (LONG)sizeof(g_comp))
                {
                    ImmGetCompositionStringW(himc, GCS_COMPSTR, g_comp, n);
                    g_compLen = n / (int)sizeof(wchar_t);
                }
                else g_compLen = 0;
            }
            ImmReleaseContext(hwnd, himc);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_IME_ENDCOMPOSITION:
        g_compLen = 0;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_SETFOCUS:
        g_caretOn = 1;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, ID_TIMER);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ===== 4.7 自动备份（Windows 侧）：每 60 秒把改过的内容落到 %LOCALAPPDATA% ===== */
static wchar_t g_autoDir[MAX_PATH] = L"";
static unsigned g_autoDoc = 1, g_autoSheet = 1, g_autoDeck = 1;

static unsigned SigTextW(unsigned h, const wchar_t *t, int n)
{
    h = (h ^ (unsigned)n) * 16777619u;
    for (int i = 0; i < n; i++) h = (h ^ (unsigned)(t[i] & 0xFFFF)) * 16777619u;
    return h;
}

static unsigned DocSigW(void)
{
    unsigned h = 2166136261u;
    for (int i = 0; i < g_doc.npar; i++)
    {
        const QPara *p = &g_doc.paras[i];
        h = (h ^ (unsigned)p->nrun) * 16777619u;
        for (int k = 0; k < p->nrun; k++)
        {
            const QRun *r = &p->runs[k];
            if (r->kind != 0 || !r->text) continue;
            h = SigTextW(h, r->text, r->len);
        }
    }
    return h;
}

static unsigned SheetSigW(void)
{
    unsigned h = 2166136261u;
    if (!g_sheet.c) return h;
    for (int i = 0; i < g_sheet.rows * g_sheet.cols; i++)
    {
        const QRefCellT *c = &g_sheet.c[i];
        if (!c->t || c->len <= 0) continue;
        h = SigTextW(h, c->t, c->len);
    }
    return h;
}

static unsigned DeckSigW(void)
{
    unsigned h = 2166136261u;
    for (int i = 0; i < g_deck.np; i++)
    {
        const QSlPage *p = &g_deck.p[i];
        h = (h ^ (unsigned)p->nb) * 16777619u;
        for (int k = 0; k < p->nb; k++)
        {
            const QSlBox *b = &p->b[k];
            if (!b->t || b->len <= 0) continue;
            h = SigTextW(h, b->t, b->len);
        }
    }
    return h;
}

static void AutoDirInit(void)
{
    wchar_t base[MAX_PATH] = L"";
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) { GetTempPathW(MAX_PATH, base); }
    wchar_t sep[4] = L"\\";
    int bl = (int)wcslen(base);
    if (bl > 0 && (base[bl - 1] == L'\\' || base[bl - 1] == L'/')) sep[0] = 0;
    wchar_t d1[MAX_PATH];
    wsprintfW(d1, L"%s%sQuiddreOfficer", base, sep);
    CreateDirectoryW(d1, NULL);
    wsprintfW(g_autoDir, L"%s\\autosave", d1);
    CreateDirectoryW(g_autoDir, NULL);
}

static void AutoPathW(const wchar_t *nm, wchar_t *out, int cap)
{
    (void)cap;
    wsprintfW(out, L"%s\\%s", g_autoDir, nm);
}

/* 只备份自家的 qrof / qref / qrsl；docx、xls 这些回原格式写风险太大，不碰 */
static void AutosaveTick(void)
{
    if (!g_autoDir[0]) return;
    wchar_t p[MAX_PATH];
    unsigned sd = DocSigW();
    if (sd != g_autoDoc)
    {
        AutoPathW(L"autosave.qrof", p, MAX_PATH);
        if (QrofSave(&g_doc, p)) g_autoDoc = sd;
    }
    unsigned ss = SheetSigW();
    if (ss != g_autoSheet)
    {
        AutoPathW(L"autosave.qref", p, MAX_PATH);
        if (QRefSave(&g_sheet, (const QREF_PATH *)p)) g_autoSheet = ss;
    }
    unsigned sk = DeckSigW();
    if (sk != g_autoDeck)
    {
        AutoPathW(L"autosave.qrsl", p, MAX_PATH);
        if (QSlSave(&g_deck, (const QSL_PATH *)p)) g_autoDeck = sk;
    }
}

static int AutoFileHasBytes(const wchar_t *p)
{
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER sz;
    int ok = GetFileSizeEx(h, &sz) && sz.QuadPart > 0;
    CloseHandle(h);
    return ok;
}

/* 启动时没给文件：问一句要不要把上次没存的内容捞回来 */
static void RecoverAutosaveWin(void)
{
    AutoDirInit();
    wchar_t p[MAX_PATH];
    AutoPathW(L"autosave.qrof", p, MAX_PATH);
    int hasDoc = AutoFileHasBytes(p);
    AutoPathW(L"autosave.qref", p, MAX_PATH);
    int hasSheet = AutoFileHasBytes(p);
    AutoPathW(L"autosave.qrsl", p, MAX_PATH);
    int hasDeck = AutoFileHasBytes(p);
    if (!hasDoc && !hasSheet && !hasDeck) return;
    /* 直接捞回来，不弹框（弹框会把启动卡住，脚本化环境还会被系统自动回车） */
    int got = 0;

    if (hasDoc)
    {
        AutoPathW(L"autosave.qrof", p, MAX_PATH);
        if (QrofLoad(&g_doc, p))
        {
            g_doc.pos = g_doc.anchor = 0;
            LayoutBuild(&g_lay, &g_doc);
        }
    }
    if (hasSheet)
    {
        AutoPathW(L"autosave.qref", p, MAX_PATH);
        if (QRefLoad(&g_sheet, (const QREF_PATH *)p)) { SheetMode(1); got = 1; }
    }
    if (hasDeck)
    {
        AutoPathW(L"autosave.qrsl", p, MAX_PATH);
        if (QSlLoad(&g_deck, (const QSL_PATH *)p)) SlideMode(1);
    }
    if (hasDoc) { g_pageTab = 0; got = 1; }
    InvalidateRect(g_main, NULL, FALSE);
    if (got)
    {
        /* 捞完就把备份删掉，免得下次启动又捞一遍；用户再改动会自动写新的 */
        AutoPathW(L"autosave.qrof", p, MAX_PATH); DeleteFileW(p);
        AutoPathW(L"autosave.qref", p, MAX_PATH); DeleteFileW(p);
        AutoPathW(L"autosave.qrsl", p, MAX_PATH); DeleteFileW(p);
        if (g_main)
            SetWindowTextW(g_main, APP_NAME L" - 已从自动备份捞回（记得另存）");
    }
}
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    (void)prev;

    QSlInit(&g_deck);
    g_deckInit = 1;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                     &IID_IWICImagingFactory, (void **)&g_wic);

    /* 无界面自检：QuiddreOfficer.exe --pdf 进.qrof 出.pdf（打包前验导出用） */
    if (cmdline && wcsncmp(cmdline, L"--pdf", 5) == 0)
    {
        wchar_t in[MAX_PATH] = L"", out[MAX_PATH] = L"";
        wchar_t *p = cmdline + 5;
        while (*p == L' ') p++;
        int n = 0;
        while (*p && *p != L' ' && n < MAX_PATH - 1) in[n++] = *p++;
        while (*p == L' ') p++;
        n = 0;
        while (*p && *p != L' ' && n < MAX_PATH - 1) out[n++] = *p++;

        QDocInit(&g_doc);
        if (!QrofLoad(&g_doc, in)) return 2;
        LayoutBuild(&g_lay, &g_doc);
        int ok = ExportPdfFile(out) ? 0 : 3;
        return ok;
    }

    typedef BOOL (WINAPI *SetCtxFn)(HANDLE);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32)
    {
        SetCtxFn fn = (SetCtxFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (fn) fn((HANDLE)-4); else SetProcessDPIAware();
    }

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_IBEAM);
    wc.lpszClassName = L"QuiddreOfficerMain";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    if (!wc.hIcon) wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    RegisterClassExW(&wc);

    g_main = CreateWindowExW(0, wc.lpszClassName, APP_NAME,
                             WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_VSCROLL,
                             CW_USEDEFAULT, CW_USEDEFAULT,
                             1360, 940, NULL, NULL, inst, NULL);
    if (!g_main) return 0;

    ShowWindow(g_main, show);
    UpdateWindow(g_main);

    /* 内部自检用：--tab N 指定启动选项卡，--pane N 指定右栏分档 */
    if (cmdline)
    {
        wchar_t *pt2 = wcsstr(cmdline, L"--tab ");
        if (pt2) { int v = (int)wcstol(pt2 + 6, NULL, 10); if (v >= 0 && v < TAB_COUNT) g_activeTab = v; }
        wchar_t *pp2 = wcsstr(cmdline, L"--pane ");
        if (pp2) { int v = (int)wcstol(pp2 + 7, NULL, 10); if (v >= 0 && v < 3) g_rbTab = v; }
        wchar_t *ps2 = wcsstr(cmdline, L"--sheet");
        if (ps2) SheetMode(1);
        wchar_t *psl = wcsstr(cmdline, L"--slide");
        if (psl) SlideMode(1);
        wchar_t *pds = wcsstr(cmdline, L"--demo-sl");
        if (pds)
        {
            if (!g_deckInit) { QSlInit(&g_deck); g_deckInit = 1; }
            QSlSetText(&g_deck, 0, 0, L"QRSL 1 幻灯片");
            QSlSetText(&g_deck, 0, 1,
                       L"QRSL 是 Quiddre 自研的幻灯片格式。\n"
                       L"画布固定 960 × 540，16:9。\n"
                       L"一页里可以放多个文本框，字号、加粗、对齐都能调。\n"
                       L"文件是纯文本，UTF-8，能直接用记事本看。");
            int p1 = QSlAddPage(&g_deck, 0);
            if (p1 > 0)
            {
                QSlSetText(&g_deck, p1, 0, L"第二页：下个版本做什么");
                QSlSetText(&g_deck, p1, 1,
                           L"1.0 起把 QRSL 接进 QROF 文档里当对象。\n"
                           L"后面再上版式模板、母版、导出 PDF。");
            }
            g_deck.cur = 0;
            g_deck.cb = 1;
            g_deck.care = 0;
            g_deck.dirty = 0;
            SlideMode(1);
        }
        /* 3.1 自检：造带标题 1/2/3 的文档并插目录，配合 --printpdf 出 PDF */
        wchar_t *ptoc = wcsstr(cmdline, L"--toc-demo");
        if (ptoc)
        {
            QDocClear(&g_doc);
            g_doc.pos = g_doc.anchor = 0;
            struct { const wchar_t *t; int sty; } tseq[8] = {
                { L"Quiddre Officer 3.1", QSTY_H1 },
                { L"一、段落样式表", QSTY_H2 },
                { L"1.1 三种标题与正文", QSTY_H3 },
                { L"套用样式会把字号、加粗、字体、段距直接写进段落与文字，"
                  L"所以排版层、PDF、打印、DOCX 导出都不用再认样式。", QSTY_BODY },
                { L"1.2 目录条目", QSTY_H3 },
                { L"目录条目用点线连到右侧页码，页码取自排版结果的每页首行。", QSTY_BODY },
                { L"二、目录", QSTY_H2 },
                { L"插入目录后可以随时更新，改完标题再点一次就行。", QSTY_BODY } };
            for (int k = 0; k < 8; k++)
            {
                int par0 = 0, off0 = 0;
                QDocLocate(&g_doc, g_doc.pos, &par0, &off0);
                QDocInsert(&g_doc, tseq[k].t, (int)wcslen(tseq[k].t),
                           g_doc.curSize, g_doc.curBold, g_doc.curUnder);
                QDocSplitPara(&g_doc);
                QDocApplyStyOne(&g_doc, par0, tseq[k].sty);
            }
            for (int k = 0; k < 60; k++)
            {
                QDocInsert(&g_doc, L"填充段落，让内容跨页，目录页码才有值。", 22,
                           g_doc.curSize, g_doc.curBold, g_doc.curUnder);
                QDocSplitPara(&g_doc);
            }
            g_doc.pos = g_doc.anchor = 0;
            Relayout();
            int ntoc = QDocInsertToc(&g_doc, 3, &g_lay);
            Relayout();
            { wchar_t mb[128]; wsprintfW(mb, L"[toc-demo] entries=%d npar=%d", ntoc, g_doc.npar); OutputDebugStringW(mb); }
        }

        /* 3.2 自检：造带批注与修订的文档，配合 --printpdf 出 PDF、并导出 docx */
        wchar_t *prv = wcsstr(cmdline, L"--review-demo");
        if (prv)
        {
            QDocClear(&g_doc);
            g_doc.pos = g_doc.anchor = 0;
            const wchar_t *t[4] = {
                L"Quiddre Officer 3.2 批注与修订",
                L"这一段上有批注：报价与库存按上周数据填写。",
                L"修订模式打开后，新输入的字带绿色下划线，删掉的字保留删除线。",
                L"接受或拒绝之后，修订标记就清干净了。" };
            for (int k = 0; k < 4; k++)
            {
                QDocInsert(&g_doc, t[k], (int)wcslen(t[k]), 12, 0, 0);
                if (k < 3) QDocSplitPara(&g_doc);
            }
            QDocCmtAdd(&g_doc, 1, 8, 6, L"审校", L"这里要写清是哪一周的数据。");

            int len1 = QDocParaLen(&g_doc, 1);
            int len2 = QDocParaLen(&g_doc, 2);
            QDocSetRevRange(&g_doc, QDocOffset(&g_doc, 1, len1 - 3), QDocOffset(&g_doc, 1, len1), 2);
            g_doc.track = 1;
            g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, 2, len2);
            int before = QDocTotal(&g_doc);
            QDocInsert(&g_doc, L"（已核）", 4, 12, 0, 0);
            g_doc.track = 0;
            (void)before;
            g_doc.pos = g_doc.anchor = 0;
            Relayout();
            {
                wchar_t mb[128];
                wsprintfW(mb, L"[review-demo] cmt=%d rev=%d npar=%d",
                          g_doc.ncmt, QDocRevCount(&g_doc), g_doc.npar);
                OutputDebugStringW(mb);
            }
            OODocxExport(&g_doc, "review-demo.docx", NULL);
            if (wcsstr(cmdline, L"--review-tab")) { g_activeTab = TAB_REVIEW; LayoutRibbon(); }
        }

        /* 3.3 自检：表格修订与一格多条批注 */
        wchar_t *psd = wcsstr(cmdline, L"--sheet-demo");
        if (psd)
        {
            static const wchar_t *sd[5][4] = {
                { L"型号", L"数量", L"单价", L"备注" },
                { L"S24", L"12", L"2680", L"华强南" },
                { L"Fold6", L"3", L"7999", L"国行" },
                { L"iPad A1489", L"8", L"420", L"翻新" },
                { L"合计", L"38", L"—", L"待盘点" } };
            SheetMode(1);
            for (int r = 0; r < 5; r++)
                for (int c = 0; c < 4; c++)
                    QRefSetCell(&g_sheet, r, c, sd[r][c]);
            QRefCmtAdd(&g_sheet, 1, 3, L"我", L"这台电池健康度 82%，按换电算");
            QRefCmtAdd(&g_sheet, 1, 3, L"店长", L"复核：换电报价按 2680 折 200，含拆机费。这条故意写长，用来看批注列表是不是全文显示，不再在 96 字处截断加省略号。");
            QRefSetTrack(&g_sheet, 1);
            QRefRevMark(&g_sheet, 3, 3, 1);
            QRefRevMark(&g_sheet, 4, 2, 2);
            /* 3.4：再放一张表，验证多表读写与切换 */
            QRefSheetAdd(&g_sheet, L"第二表");
            QRefSetCell(&g_sheet, 0, 0, L"分店");
            QRefSetCell(&g_sheet, 1, 0, L"南山");
            QRefCmtAdd(&g_sheet, 0, 0, L"店长", L"第二表的批注");
            QRefSheetSelect(&g_sheet, 0);
            if (wcsstr(cmdline, L"--sheet2")) QRefSheetSelect(&g_sheet, 1);
            g_sheet.cr = 2; g_sheet.cc = 1; g_sheet.ce = 0;
            g_sheet.dirty = 1;
            {
                wchar_t mb[160];
                wsprintfW(mb, L"[sheet-demo] cmt=%d cell2cmt=%d rev=%d track=%d sheet=%d",
                          g_sheet.ncmt, QRefCmtCountAt(&g_sheet, 1, 3),
                          QRefRevCount(&g_sheet), QRefTrack(&g_sheet),
                          QRefSheetCount(&g_sheet));
                OutputDebugStringW(mb);
            }
            if (wcsstr(cmdline, L"--review-tab")) { g_activeTab = TAB_REVIEW; LayoutRibbon(); }
        }

        /* 3.5 自检：--ledger-check 写一份带隐藏账本表的 xlsx 再读回，结果落一个 txt 就退出 */
        if (wcsstr(cmdline, L"--ledger-check"))
        {
            wchar_t tdir[MAX_PATH] = L"";
            GetTempPathW(MAX_PATH, tdir);
            wchar_t wpath[MAX_PATH];
            wsprintfW(wpath, L"%sqo-ledger-check.xlsx", tdir);
            char u8[MAX_PATH * 3] = "";
            int ul = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, u8, (int)sizeof(u8), NULL, NULL);

            QRef gg;
            QRefInit(&gg);
            QRefSheetRename(&gg, 0, L"主表");
            QRefSetCell(&gg, 0, 0, L"货");
            QRefSetCell(&gg, 1, 0, L"S24");
            QRefCmtAdd(&gg, 1, 0, L"我", L"第一条");
            QRefCmtAdd(&gg, 1, 0, L"店长", L"第二条");
            QRefSetTrack(&gg, 1);
            QRefRevMark(&gg, 1, 0, 1);
            int okw = (ul > 0) ? OOXlsxExport(&gg, u8, NULL) : 0;

            QRef rr;
            int okr = (ul > 0) ? OOXlsxImport(&rr, u8) : 0;

            wchar_t rp[MAX_PATH];
            wsprintfW(rp, L"%sqo-ledger-check.txt", tdir);
            FILE *fp = _wfopen(rp, L"wb");
            /* 3.6：同一份样例再走一遍 ODS */
            wchar_t wods[MAX_PATH];
            wsprintfW(wods, L"%sqo-ledger-check.ods", tdir);
            int oe = 0, oi = 0, os = 0, oc = 0, ot = 0, ov = 0;
            OdsSelfCheck(wods, &oe, &oi, &os, &oc, &ot, &ov);
            if (fp)
            {
                fprintf(fp, "export=%d import=%d sheet=%d cmt2=%d track=%d rev=%d\n",
                        okw, okr, QRefSheetCount(&rr), QRefCmtCountAt(&rr, 1, 0),
                        QRefTrack(&rr), QRefCellRev(&rr, 1, 0));
                fprintf(fp, "ods-check export=%d import=%d sheet=%d cmt2=%d track=%d rev=%d\n",
                        oe, oi, os, oc, ot, ov);
                fclose(fp);
            }
            if (okr) QRefFree(&rr);
            QRefFree(&gg);
            return (okw && okr && oe && oi) ? 0 : 1;
        }

        wchar_t *pd2 = wcsstr(cmdline, L"--demo");
        if (pd2 && wcsncmp(pd2, L"--demo-sl", 9) == 0) pd2 = NULL;   /* 别和幻灯片样例抢 */
        if (pd2)
        {
            static const wchar_t *demo[6][4] = {
                { L"型号",     L"数量", L"单价",  L"备注" },
                { L"S24",      L"12",   L"2680",  L"华强南" },
                { L"Fold6",    L"3",    L"7999",  L"国行" },
                { L"iPad A1489", L"8",  L"420",   L"翻新" },
                { L"iPhone 7P", L"15",  L"350",   L"卡贴" },
                { L"合计",     L"38",   L"—",     L"待盘点" } };
            SheetMode(1);
            for (int r = 0; r < 6; r++)
                for (int c = 0; c < 4; c++)
                    QRefSetCell(&g_sheet, r, c, demo[r][c]);
            g_sheet.cr = 1; g_sheet.cc = 2; g_sheet.ce = 0;
            QRefCmtAdd(&g_sheet, 1, 3, L"我", L"这台电池健康度 82%，按换电算");
            QRefCmtAdd(&g_sheet, 1, 3, L"店长", L"复核后按换电 2480 结算");
            g_sheet.dirty = 1;
        }
        if (pt2 || pp2 || ps2 || pd2 || psl || pds || psd) { LayoutRibbon(); InvalidateRect(g_main, NULL, FALSE); }

        /* 自检用：往当前页 / 当前格塞一张图，路径跟在后面 */
        wchar_t *ppi = wcsstr(cmdline, L"--sl-pic ");
        if (ppi && g_pageTab == 2)
        {
            wchar_t pp[MAX_PATH] = L"";
            int q = 0;
            const wchar_t *s3 = ppi + 9;
            while (*s3 == L'"') s3++;
            while (*s3 && *s3 != L'"' && q < MAX_PATH - 1) pp[q++] = *s3++;
            if (q) { SlInsertImageFile(pp); InvalidateRect(g_main, NULL, FALSE); }
        }
        wchar_t *pqi = wcsstr(cmdline, L"--sh-pic ");
        if (pqi && g_pageTab == 1)
        {
            wchar_t pp[MAX_PATH] = L"";
            int q = 0;
            const wchar_t *s3 = pqi + 9;
            while (*s3 == L'"') s3++;
            while (*s3 && *s3 != L'"' && q < MAX_PATH - 1) pp[q++] = *s3++;
            if (q) { ShInsertImageFile(pp); InvalidateRect(g_main, NULL, FALSE); }
        }
    }

    if (cmdline && *cmdline)
    {
        wchar_t path[MAX_PATH];
        int i = 0, j = 0;
        while (cmdline[i] == L' ' || cmdline[i] == L'\t') i++;
        if (cmdline[i] == L'"')
        {
            i++;
            while (cmdline[i] && cmdline[i] != L'"' && j < MAX_PATH - 1) path[j++] = cmdline[i++];
        }
        else
        {
            while (cmdline[i] && cmdline[i] != L' ' && j < MAX_PATH - 1) path[j++] = cmdline[i++];
        }
        path[j] = 0;
        if (j > 0 && path[0] != L'-' && !LoadAny(path))
            MessageBoxW(g_main, L"这个文件打不开，不是 QROF 或 RTF 文档。", APP_NAME, MB_ICONWARNING);
    }
    /* 4.7：没给文件就问问要不要捞回自动备份；之后记下当前指纹，别一启动就重写备份 */
    {
        int hasFile = 0;
        if (cmdline)
        {
            const wchar_t *q = cmdline;
            while (*q == L' ' || *q == L'\t') q++;
            hasFile = (*q && *q != L'-');
        }
        if (!hasFile) RecoverAutosaveWin();
        else AutoDirInit();
        g_autoDoc = DocSigW();
        g_autoSheet = SheetSigW();
        g_autoDeck = DeckSigW();
    }

    /* 内部自检用：--printpdf <出.pdf> 把当前视图（文档 / 表格 / 幻灯片）直接印成 PDF */
    {
        const wchar_t *pp = cmdline ? wcsstr(cmdline, L"--printpdf") : NULL;
        if (pp)
        {
            wchar_t out[MAX_PATH] = L"print-test.pdf";
            pp += 10;
            while (*pp == L' ' || *pp == L'\t') pp++;
            if (*pp)
            {
                int j = 0;
                if (*pp == L'"')
                {
                    pp++;
                    while (*pp && *pp != L'"' && j < MAX_PATH - 1) out[j++] = *pp++;
                }
                else
                {
                    while (*pp && *pp != L' ' && *pp != L'\t' && j < MAX_PATH - 1) out[j++] = *pp++;
                }
                out[j] = 0;
            }
            int okp = ExportPdfFile(out);
            FILE *f = _wfopen(L"print-test.log", L"w");
            if (f)
            {
                fprintf(f, "view=%d ok=%d pages=%d out=%ls\n", g_pageTab, okp, g_prDbgPages, out);
                fclose(f);
            }
            return okp ? 0 : 1;
        }
    }

    /* 内部自检用：--picktest 验「另存为」过滤器索引和后缀的对应关系，然后退出 */
    if (cmdline && wcsstr(cmdline, L"--picktest"))
    {
        const wchar_t *nm[3] = { L"doc", L"sheet", L"deck" };
        const wchar_t *fl[3] = { FILTER_DOC_SAVE, FILTER_SHEET_SAVE, FILTER_DECK_SAVE };
        FILE *f = _wfopen(L"pick-test.log", L"w");
        if (f)
        {
            for (int c = 0; c < 3; c++)
            {
                for (int i = 1; i <= 4; i++)
                {
                    wchar_t p[64];
                    lstrcpynW(p, L"abc", 64);
                    ApplyPickExt(p, fl[c], i);
                    fprintf(f, "%ls idx=%d -> %ls\n", nm[c], i, p);
                }
                wchar_t p[64];
                lstrcpynW(p, L"abc.qrof", 64);
                ApplyPickExt(p, fl[c], 2);
                fprintf(f, "%ls 自带后缀 idx=2 -> %ls\n", nm[c], p);
            }
            fclose(f);
        }
        return 0;
    }

    /* 内部自检用：--save 打开后立刻存回原格式，然后退出（用来验回写路径） */
    if (cmdline && wcsstr(cmdline, L"--save") &&
        (g_file[0] || (g_sheetInited && g_sheetFile[0]) || (g_deckInit && g_deckFile[0])))
    {
        const wchar_t *p = (g_pageTab == 1) ? g_sheetFile : (g_pageTab == 2 ? g_deckFile : g_file);
        int ok;
        /* 走和界面保存同一套分派：WPS 家族必须交给 wps.c，才能保住容器与只读语义 */
        if (g_pageTab == 1)
            ok = (EndsEx(p, L".et") || EndsEx(p, L".ett")) ? WpsSheetSave(&g_sheet, p) : OFSheetSave(&g_sheet, p);
        else if (g_pageTab == 2)
            ok = (EndsEx(p, L".dps") || EndsEx(p, L".dpt")) ? WpsDeckSave(&g_deck, p) : OFDeckSave(&g_deck, p);
        else
            ok = (EndsEx(p, L".wps") || EndsEx(p, L".wpt")) ? WpsDocSave(&g_doc, p) : OFDocSave(&g_doc, p);
        FILE *f = _wfopen(L"save-test.log", L"w");
        if (f) { fprintf(f, "mode=%d ok=%d file=%ls\n", g_pageTab, ok, p); fclose(f); }
        return ok ? 0 : 2;
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}





