/*
 * Quiddre Officer 0.3.0
 * Win32 + RichEdit。外壳改为功能区（Ribbon）式：文件 / 开始 / 视图 三个标签，分组带标题。
 * 结构参照 WPS 2016：薄启动壳 + 功能分组，格式引擎后续按模块独立接入。
 */

#define WINVER 0x0601
#define _WIN32_WINNT 0x0601

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <richedit.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define APP_NAME   L"Quiddre Officer"
#define APP_VER    L"0.3.0"

#define PAGE_W    794          /* A4 @96dpi */
#define PAGE_H    1123
#define MARGIN    96           /* 2.54cm @96dpi */

#define TAB_H     34
#define RIBBON_H  86
#define TOP_H     (TAB_H + RIBBON_H)
#define STATUS_H  28

#define TAB_FILE  0
#define TAB_HOME  1
#define TAB_VIEW  2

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
#define ID_ZOOM_IN  1014
#define ID_ZOOM_OUT 1015
#define ID_ZOOM_100 1016

typedef struct { int x, y, w, h; const wchar_t *label; int id; int tab; } RibbonItem;
typedef struct { int x0, x1; const wchar_t *title; int tab; } RibbonGroup;

static HWND    g_editor = NULL;
static HWND    g_main   = NULL;
static HFONT   g_fontUI = NULL;
static HFONT   g_fontSmall = NULL;
static double  g_zoom    = 1.0;
static double  g_userZoom = 1.0;

static RibbonItem  g_items[24];
static int         g_itemCount = 0;
static RibbonGroup g_groups[8];
static int         g_groupCount = 0;
static int         g_activeTab = TAB_HOME;
static int         g_hoverTab  = -1;
static int         g_hoverItem = -1;
static RECT        g_tabRects[3];

static wchar_t g_file[MAX_PATH] = L"";
static int     g_fontIdx = 1;      /* 0小五 1小四 2四号 3三号 4小二 */
static int     g_lineIdx = 0;      /* 0单倍 1 1.5 2双倍 */
static int     g_indent  = 0;

static const int FONT_PT[5] = { 9, 12, 14, 16, 18 };
static const wchar_t *FONT_NAME[5] = { L"小五", L"小四", L"四号", L"三号", L"小二" };
static const wchar_t *LINE_NAME[3] = { L"单倍", L"1.5 倍", L"双倍" };
static const wchar_t *TAB_NAME[3]  = { L"文件", L"开始", L"视图" };

/* ---------- 流回调 ---------- */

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

/* ---------- 排版命令 ---------- */

static void ApplyCharFormat(void)
{
    CHARFORMAT2W cf;
    ZeroMemory(&cf, sizeof(cf));
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_FACE | CFM_SIZE | CFM_CHARSET;
    cf.yHeight = FONT_PT[g_fontIdx] * 20;
    cf.bCharSet = GB2312_CHARSET;
    lstrcpynW(cf.szFaceName, L"宋体", LF_FACESIZE);
    SendMessageW(g_editor, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
}

static void ApplyParaFormat(void)
{
    PARAFORMAT2 pf;
    ZeroMemory(&pf, sizeof(pf));
    pf.cbSize = sizeof(pf);
    pf.dwMask = PFM_LINESPACING | PFM_OFFSET | PFM_STARTINDENT;

    pf.bLineSpacingRule = (g_lineIdx == 0) ? 0 : (g_lineIdx == 1 ? 1 : 2);
    pf.dyLineSpacing = 0;
    pf.dxStartIndent = 0;
    pf.dxOffset = g_indent ? (FONT_PT[g_fontIdx] * 2 * 20) : 0;

    SendMessageW(g_editor, EM_SETPARAFORMAT, 0, (LPARAM)&pf);
}

static void SetAlign(int align)
{
    PARAFORMAT2 pf;
    ZeroMemory(&pf, sizeof(pf));
    pf.cbSize = sizeof(pf);
    pf.dwMask = PFM_ALIGNMENT;
    pf.wAlignment = (WORD)align;
    SendMessageW(g_editor, EM_SETPARAFORMAT, 0, (LPARAM)&pf);
}

static void ToggleEffect(DWORD mask, DWORD effect)
{
    CHARFORMAT2W cf;
    ZeroMemory(&cf, sizeof(cf));
    cf.cbSize = sizeof(cf);
    SendMessageW(g_editor, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);

    cf.dwMask = mask;
    if (cf.dwEffects & effect) cf.dwEffects &= ~effect;
    else                       cf.dwEffects |= effect;
    SendMessageW(g_editor, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
}

/* ---------- 文件 ---------- */

static BOOL PickFile(BOOL save, wchar_t *out)
{
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrFilter = save ? L"RTF 文档 (*.rtf)\0*.rtf\0" : L"RTF 文档 (*.rtf)\0*.rtf\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = out;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"rtf";
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
}

static void DoSave(void)
{
    wchar_t path[MAX_PATH];
    lstrcpynW(path, g_file, MAX_PATH);
    if (!PickFile(TRUE, path)) return;

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        MessageBoxW(g_main, L"无法写入文件。", APP_NAME, MB_ICONERROR);
        return;
    }

    StreamCtx ctx = { h };
    EDITSTREAM es;
    ZeroMemory(&es, sizeof(es));
    es.dwCookie = (DWORD_PTR)&ctx;
    es.pfnCallback = OutStream;
    SendMessageW(g_editor, EM_STREAMOUT, SF_RTF, (LPARAM)&es);
    CloseHandle(h);

    lstrcpynW(g_file, path, MAX_PATH);
    SetWindowTextW(g_main, path);
}

static void DoOpen(void)
{
    wchar_t path[MAX_PATH] = L"";
    if (!PickFile(FALSE, path)) return;

    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        MessageBoxW(g_main, L"无法打开文件。", APP_NAME, MB_ICONERROR);
        return;
    }

    StreamCtx ctx = { h };
    EDITSTREAM es;
    ZeroMemory(&es, sizeof(es));
    es.dwCookie = (DWORD_PTR)&ctx;
    es.pfnCallback = InStream;
    SendMessageW(g_editor, EM_STREAMIN, SF_RTF, (LPARAM)&es);
    CloseHandle(h);

    lstrcpynW(g_file, path, MAX_PATH);
    SetWindowTextW(g_main, path);
}

static void DoExportTxt(void)
{
    wchar_t path[MAX_PATH] = L"未命名.txt";

    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrFilter = L"纯文本 (*.txt)\0*.txt\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT;
    if (!GetSaveFileNameW(&ofn)) return;

    int len = GetWindowTextLengthW(g_editor);
    wchar_t *buf = (wchar_t *)malloc((len + 1) * sizeof(wchar_t));
    if (!buf) return;
    GetWindowTextW(g_editor, buf, len + 1);

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE)
    {
        int bytes = WideCharToMultiByte(CP_UTF8, 0, buf, -1, NULL, 0, NULL, NULL);
        char *u8 = (char *)malloc(bytes);
        if (u8)
        {
            WideCharToMultiByte(CP_UTF8, 0, buf, -1, u8, bytes, NULL, NULL);
            DWORD w = 0;
            WriteFile(h, u8, (DWORD)(bytes - 1), &w, NULL);
            free(u8);
        }
        CloseHandle(h);
    }
    free(buf);
}

static void DoNew(void)
{
    SetWindowTextW(g_editor, L"");
    g_file[0] = 0;
    SetWindowTextW(g_main, APP_NAME L" - 未命名");
    ApplyCharFormat();
    ApplyParaFormat();
}

/* ---------- 布局 ---------- */

static void GetPageRect(RECT *page)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int areaW = rc.right;
    int areaH = rc.bottom - TOP_H - STATUS_H;

    double fit = fmin((double)(areaW - 80) / PAGE_W, (double)(areaH - 50) / PAGE_H);
    double z = fit * g_userZoom;
    if (z > 2.0) z = 2.0;
    if (z < 0.25) z = 0.25;
    g_zoom = z;

    int pw = (int)(PAGE_W * z);
    int ph = (int)(PAGE_H * z);
    page->left = (pw > areaW - 24) ? 12 : (areaW - pw) / 2;
    page->top  = (ph > areaH - 24) ? TOP_H + 12 : TOP_H + (areaH - ph) / 2;
    page->right = page->left + pw;
    page->bottom = page->top + ph;
}

static void AddItem(int *x, int tab, int w, const wchar_t *label, int id)
{
    RibbonItem *it = &g_items[g_itemCount++];
    it->x = *x; it->y = TAB_H + 10; it->w = w; it->h = 30;
    it->label = label; it->id = id; it->tab = tab;
    *x += w + 6;
}

static void AddGroup(int x0, int x1, const wchar_t *title, int tab)
{
    RibbonGroup *g = &g_groups[g_groupCount++];
    g->x0 = x0; g->x1 = x1; g->title = title; g->tab = tab;
}

static void LayoutRibbon(void)
{
    int x = 12;
    int start;

    g_itemCount = 0;
    g_groupCount = 0;

    /* 文件 */
    start = x;
    AddItem(&x, TAB_FILE, 68, L"新建",   ID_NEW);
    AddItem(&x, TAB_FILE, 68, L"打开",   ID_OPEN);
    AddItem(&x, TAB_FILE, 68, L"保存",   ID_SAVE);
    AddItem(&x, TAB_FILE, 84, L"导出 TXT", ID_TXT);
    AddGroup(start, x - 6, L"文件", TAB_FILE);

    /* 开始 */
    x = 12;
    start = x;
    AddItem(&x, TAB_HOME, 92, L"字号", ID_SIZE);
    AddItem(&x, TAB_HOME, 34, L"B",    ID_BOLD);
    AddItem(&x, TAB_HOME, 34, L"U",    ID_UNDER);
    AddGroup(start, x - 6, L"字体", TAB_HOME);

    start = x + 6;
    AddItem(&x, TAB_HOME, 34, L"左",   ID_LEFT);
    AddItem(&x, TAB_HOME, 34, L"中",   ID_CENTER);
    AddItem(&x, TAB_HOME, 34, L"右",   ID_RIGHT);
    AddItem(&x, TAB_HOME, 88, L"行距", ID_LINE);
    AddItem(&x, TAB_HOME, 66, L"缩进", ID_INDENT);
    AddGroup(start, x - 6, L"段落", TAB_HOME);

    /* 视图 */
    x = 12;
    start = x;
    AddItem(&x, TAB_VIEW, 66, L"放大",   ID_ZOOM_IN);
    AddItem(&x, TAB_VIEW, 66, L"缩小",   ID_ZOOM_OUT);
    AddItem(&x, TAB_VIEW, 66, L"100%",   ID_ZOOM_100);
    AddGroup(start, x - 6, L"显示比例", TAB_VIEW);

    /* 标签 */
    int tx = 12;
    for (int i = 0; i < 3; i++)
    {
        g_tabRects[i].left = tx;
        g_tabRects[i].top = 0;
        g_tabRects[i].right = tx + 64;
        g_tabRects[i].bottom = TAB_H;
        tx += 64;
    }
}

static void LayoutEditor(void)
{
    RECT page;
    GetPageRect(&page);
    int m = (int)(MARGIN * g_zoom);
    MoveWindow(g_editor, page.left + m, page.top + m,
               (page.right - page.left) - 2 * m,
               (page.bottom - page.top) - 2 * m, TRUE);
}

/* ---------- 绘制 ---------- */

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

static void PaintRibbon(HDC dc, int width)
{
    FillBox(dc, 0, 0, width, TAB_H, RGB(246, 246, 246));
    FillBox(dc, 0, TAB_H, width, RIBBON_H, RGB(255, 255, 255));
    FillBox(dc, 0, TOP_H - 1, width, 1, RGB(214, 214, 214));

    /* 标签 */
    for (int i = 0; i < 3; i++)
    {
        BOOL active = (i == g_activeTab);
        COLORREF fg = active ? RGB(31, 79, 168) : (i == g_hoverTab ? RGB(31, 79, 168) : RGB(64, 64, 64));
        if (active) FillBox(dc, g_tabRects[i].left, 1, 64, TAB_H - 1, RGB(255, 255, 255));
        DrawLabel(dc, g_fontUI, fg, TAB_NAME[i], g_tabRects[i].left, 0, 64, TAB_H - 2,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (active) FillBox(dc, g_tabRects[i].left, TAB_H - 2, 64, 2, RGB(31, 79, 168));
    }

    /* 分组 */
    wchar_t buf[64];
    for (int gi = 0; gi < g_groupCount; gi++)
    {
        RibbonGroup *g = &g_groups[gi];
        if (g->tab != g_activeTab) continue;

        FillBox(dc, g->x1 + 3, TAB_H + 8, 1, RIBBON_H - 26, RGB(226, 226, 226));
        DrawLabel(dc, g_fontSmall, RGB(150, 150, 150), g->title,
                  g->x0, TOP_H - 22, g->x1 - g->x0, 16, DT_CENTER | DT_SINGLELINE);
    }

    /* 按钮 */
    for (int i = 0; i < g_itemCount; i++)
    {
        RibbonItem *it = &g_items[i];
        if (it->tab != g_activeTab) continue;

        const wchar_t *text = it->label;
        if (it->id == ID_SIZE)      { wsprintfW(buf, L"字号 %s", FONT_NAME[g_fontIdx]); text = buf; }
        else if (it->id == ID_LINE) { wsprintfW(buf, L"行距 %s", LINE_NAME[g_lineIdx]); text = buf; }
        else if (it->id == ID_INDENT) { wsprintfW(buf, g_indent ? L"缩进 开" : L"缩进 关"); text = buf; }

        BOOL hot = (i == g_hoverItem);
        BOOL toggledOn = (it->id == ID_INDENT && g_indent);
        if (toggledOn)      FillBox(dc, it->x, it->y, it->w, it->h, RGB(31, 79, 168));
        else if (hot)       FillBox(dc, it->x, it->y, it->w, it->h, RGB(232, 240, 251));
        else                FillBox(dc, it->x, it->y, it->w, it->h, RGB(250, 250, 250));

        DrawLabel(dc, g_fontUI, toggledOn ? RGB(255, 255, 255) : RGB(58, 58, 58),
                  text, it->x, it->y, it->w, it->h,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    /* 右上角标识 */
    wchar_t right[64];
    wsprintfW(right, L"Quiddre Officer  %s", APP_VER);
    DrawLabel(dc, g_fontSmall, RGB(160, 160, 160), right, width - 260, 0, 248, TAB_H,
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

static void PaintMain(void)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(g_main, &ps);
    RECT rc;
    GetClientRect(g_main, &rc);

    FillBox(dc, 0, 0, rc.right, rc.bottom, RGB(237, 238, 241));

    RECT page;
    GetPageRect(&page);
    FillBox(dc, page.left + 3, page.top + 4, page.right - page.left, page.bottom - page.top, RGB(199, 202, 209));
    FillBox(dc, page.left, page.top, page.right - page.left, page.bottom - page.top, RGB(255, 255, 255));

    int m = (int)(MARGIN * g_zoom);
    HPEN pen = CreatePen(PS_DOT, 1, RGB(233, 234, 238));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, page.left + m, page.top, NULL);    LineTo(dc, page.left + m, page.bottom);
    MoveToEx(dc, page.right - m, page.top, NULL);   LineTo(dc, page.right - m, page.bottom);
    MoveToEx(dc, page.left, page.top + m, NULL);    LineTo(dc, page.right, page.top + m);
    MoveToEx(dc, page.left, page.bottom - m, NULL); LineTo(dc, page.right, page.bottom - m);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    PaintRibbon(dc, rc.right);

    FillBox(dc, 0, rc.bottom - STATUS_H, rc.right, STATUS_H, RGB(247, 247, 247));
    FillBox(dc, 0, rc.bottom - STATUS_H, rc.right, 1, RGB(219, 219, 219));

    wchar_t buf[128];
    int chars = g_editor ? GetWindowTextLengthW(g_editor) : 0;
    wsprintfW(buf, L"第 1 页 · 1 节 · 缩放 %d%% · %d 字", (int)(g_zoom * 100), chars);
    DrawLabel(dc, g_fontUI, RGB(96, 96, 96), buf, 16, rc.bottom - STATUS_H,
              rc.right - 32, STATUS_H, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    if (g_file[0])
        DrawLabel(dc, g_fontSmall, RGB(130, 130, 130), g_file, 0, rc.bottom - STATUS_H,
                  rc.right - 16, STATUS_H, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    EndPaint(g_main, &ps);
}

/* ---------- 交互 ---------- */

static void ApplyZoom(void)
{
    LayoutEditor();
    InvalidateRect(g_main, NULL, TRUE);
}

static void HitItem(int x, int y)
{
    for (int i = 0; i < g_itemCount; i++)
    {
        RibbonItem *it = &g_items[i];
        if (it->tab != g_activeTab) continue;
        if (x < it->x || x >= it->x + it->w || y < it->y || y >= it->y + it->h) continue;

        switch (it->id)
        {
        case ID_NEW:    DoNew(); break;
        case ID_OPEN:   DoOpen(); break;
        case ID_SAVE:   DoSave(); break;
        case ID_TXT:    DoExportTxt(); break;
        case ID_BOLD:   ToggleEffect(CFM_BOLD, CFE_BOLD); break;
        case ID_UNDER:  ToggleEffect(CFM_UNDERLINE, CFE_UNDERLINE); break;
        case ID_SIZE:   g_fontIdx = (g_fontIdx + 1) % 5; ApplyCharFormat(); ApplyParaFormat(); break;
        case ID_LINE:   g_lineIdx = (g_lineIdx + 1) % 3; ApplyParaFormat(); break;
        case ID_INDENT: g_indent = !g_indent; ApplyParaFormat(); break;
        case ID_LEFT:   SetAlign(PFA_LEFT); break;
        case ID_CENTER: SetAlign(PFA_CENTER); break;
        case ID_RIGHT:  SetAlign(PFA_RIGHT); break;
        case ID_ZOOM_IN:  g_userZoom *= 1.15; if (g_userZoom > 2.0) g_userZoom = 2.0; ApplyZoom(); break;
        case ID_ZOOM_OUT: g_userZoom /= 1.15; if (g_userZoom < 0.4) g_userZoom = 0.4; ApplyZoom(); break;
        case ID_ZOOM_100: g_userZoom = 1.0; ApplyZoom(); break;
        default: break;
        }

        InvalidateRect(g_main, NULL, FALSE);
        SetFocus(g_editor);
        return;
    }
}

static int HitTab(int x, int y)
{
    if (y < 0 || y >= TAB_H) return -1;
    for (int i = 0; i < 3; i++)
        if (x >= g_tabRects[i].left && x < g_tabRects[i].right) return i;
    return -1;
}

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

        LoadLibraryW(L"Msftedit.dll");
        g_editor = CreateWindowExW(0, MSFTEDIT_CLASS, L"",
                                   WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_WANTRETURN |
                                   WS_VSCROLL | ES_AUTOVSCROLL,
                                   0, 0, 100, 100, hwnd, NULL, GetModuleHandleW(NULL), NULL);
        if (!g_editor) return -1;

        SendMessageW(g_editor, EM_SETBKGNDCOLOR, 0, RGB(255, 255, 255));
        SendMessageW(g_editor, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(4, 4));
        SendMessageW(g_editor, EM_SETOPTIONS, ECOOP_OR, ECO_AUTOVSCROLL);

        ApplyCharFormat();
        ApplyParaFormat();
        LayoutRibbon();
        SetTimer(hwnd, ID_TIMER, 700, NULL);
        return 0;
    }
    case WM_SIZE:
        LayoutRibbon();
        LayoutEditor();
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;
    case WM_PAINT:
        PaintMain();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        RECT status = { 0, rc.bottom - STATUS_H, rc.right, rc.bottom };
        InvalidateRect(hwnd, &status, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE:
    {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        int ht = HitTab(x, y);
        int hi = -1;
        if (ht < 0)
        {
            for (int i = 0; i < g_itemCount; i++)
            {
                RibbonItem *it = &g_items[i];
                if (it->tab != g_activeTab) continue;
                if (x >= it->x && x < it->x + it->w && y >= it->y && y < it->y + it->h) { hi = i; break; }
            }
        }
        if (ht != g_hoverTab || hi != g_hoverItem)
        {
            g_hoverTab = ht;
            g_hoverItem = hi;
            RECT bar = { 0, 0, 3000, TOP_H };
            InvalidateRect(hwnd, &bar, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
    {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        int ht = HitTab(x, y);
        if (ht >= 0)
        {
            g_activeTab = ht;
            g_hoverItem = -1;
            InvalidateRect(hwnd, NULL, FALSE);
            SetFocus(g_editor);
            return 0;
        }
        HitItem(x, y);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g_editor);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, ID_TIMER);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    (void)prev; (void)cmdline;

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
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"QuiddreOfficerMain";
    wc.hIcon = LoadIconW(inst, L"APPICON");
    if (!wc.hIcon) wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    RegisterClassExW(&wc);

    g_main = CreateWindowExW(0, wc.lpszClassName, APP_NAME L" - 未命名",
                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             1280, 940, NULL, NULL, inst, NULL);
    if (!g_main) return 0;

    ShowWindow(g_main, show);
    UpdateWindow(g_main);
    SetFocus(g_editor);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
