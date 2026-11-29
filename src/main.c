/*
 * Quiddre Officer 0.2.0
 * Win32 + RichEdit：A4 画布、正文输入、字号/行距/缩进/对齐、RTF 存取、TXT 导出。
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
#define APP_VER    L"0.2.0"

#define PAGE_W    794          /* A4 @96dpi */
#define PAGE_H    1123
#define MARGIN    96           /* 2.54cm @96dpi */

#define TOP_H     44
#define STATUS_H  28

#define ID_OPEN    1001
#define ID_SAVE    1002
#define ID_TXT     1003
#define ID_BOLD    1004
#define ID_UNDER   1005
#define ID_SIZE    1006
#define ID_LINE    1007
#define ID_INDENT  1008
#define ID_LEFT    1009
#define ID_CENTER  1010
#define ID_RIGHT   1011
#define ID_TIMER   1012

typedef struct { int x, y, w, h; const wchar_t *label; int id; } Btn;

static HWND    g_editor  = NULL;
static HWND    g_main    = NULL;
static HFONT   g_fontUI  = NULL;
static double  g_zoom    = 1.0;
static Btn     g_btns[12];
static int     g_btnCount = 0;
static int     g_hover    = -1;
static wchar_t g_file[MAX_PATH] = L"";
static int     g_fontIdx  = 1;      /* 0小五 1小四 2四号 3三号 4小二 */
static int     g_lineIdx  = 0;      /* 0单倍 1 1.5 2双倍 */
static int     g_indent   = 0;

static const int FONT_PT[5] = { 9, 12, 14, 16, 18 };
static const wchar_t *FONT_NAME[5] = { L"小五", L"小四", L"四号", L"三号", L"小二" };
static const wchar_t *LINE_NAME[3] = { L"单倍", L"1.5 倍", L"双倍" };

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

/* ---------- 布局 ---------- */

static void GetPageRect(RECT *page)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int areaW = rc.right;
    int areaH = rc.bottom - TOP_H - STATUS_H;

    double z = fmin((double)(areaW - 80) / PAGE_W, (double)(areaH - 50) / PAGE_H);
    if (z > 1.0) z = 1.0;
    if (z < 0.2) z = 0.2;
    g_zoom = z;

    int pw = (int)(PAGE_W * z);
    int ph = (int)(PAGE_H * z);
    page->left = (areaW - pw) / 2;
    page->top = TOP_H + (areaH - ph) / 2;
    if (page->top < TOP_H + 12) page->top = TOP_H + 12;
    page->right = page->left + pw;
    page->bottom = page->top + ph;
}

static void LayoutButtons(void)
{
    const wchar_t *labels[11] = { L"打开", L"保存", L"导出 TXT", L"B", L"U",
                                  L"字号", L"行距", L"缩进", L"左", L"中", L"右" };
    const int ids[11] = { ID_OPEN, ID_SAVE, ID_TXT, ID_BOLD, ID_UNDER,
                          ID_SIZE, ID_LINE, ID_INDENT, ID_LEFT, ID_CENTER, ID_RIGHT };
    const int w[11]   = { 58, 58, 76, 34, 34, 86, 84, 66, 36, 36, 36 };

    int x = 12;
    g_btnCount = 0;
    for (int i = 0; i < 11; i++)
    {
        g_btns[i].x = x; g_btns[i].y = 8; g_btns[i].w = w[i]; g_btns[i].h = 28;
        g_btns[i].label = labels[i]; g_btns[i].id = ids[i];
        x += w[i] + 6;
        g_btnCount++;
        if (i == 2 || i == 4 || i == 7) x += 8;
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

static void PaintMain(void)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(g_main, &ps);
    RECT rc;
    GetClientRect(g_main, &rc);

    FillBox(dc, 0, 0, rc.right, rc.bottom, RGB(238, 239, 242));
    FillBox(dc, 0, 0, rc.right, TOP_H, RGB(28, 29, 34));
    FillBox(dc, 0, TOP_H - 2, rc.right, 2, RGB(31, 79, 168));

    wchar_t buf[64];
    for (int i = 0; i < g_btnCount; i++)
    {
        Btn *b = &g_btns[i];
        COLORREF bg;
        const wchar_t *text = b->label;

        if (b->id == ID_SIZE)      { wsprintfW(buf, L"字号 %s", FONT_NAME[g_fontIdx]); text = buf; }
        else if (b->id == ID_LINE){ wsprintfW(buf, L"行距 %s", LINE_NAME[g_lineIdx]); text = buf; }
        else if (b->id == ID_INDENT) { wsprintfW(buf, g_indent ? L"缩进 开" : L"缩进 关"); text = buf; }

        if (b->id == ID_INDENT && g_indent) bg = RGB(31, 79, 168);
        else if (i == g_hover)             bg = RGB(58, 60, 68);
        else                               bg = RGB(42, 44, 51);

        FillBox(dc, b->x, b->y, b->w, b->h, bg);
        DrawLabel(dc, g_fontUI, RGB(228, 231, 238), text, b->x, b->y, b->w, b->h,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    RECT page;
    GetPageRect(&page);

    FillBox(dc, page.left + 3, page.top + 4, page.right - page.left, page.bottom - page.top, RGB(198, 201, 208));
    FillBox(dc, page.left, page.top, page.right - page.left, page.bottom - page.top, RGB(255, 255, 255));

    int m = (int)(MARGIN * g_zoom);
    HPEN pen = CreatePen(PS_DOT, 1, RGB(232, 233, 237));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, page.left + m, page.top, NULL);        LineTo(dc, page.left + m, page.bottom);
    MoveToEx(dc, page.right - m, page.top, NULL);       LineTo(dc, page.right - m, page.bottom);
    MoveToEx(dc, page.left, page.top + m, NULL);        LineTo(dc, page.right, page.top + m);
    MoveToEx(dc, page.left, page.bottom - m, NULL);     LineTo(dc, page.right, page.bottom - m);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    FillBox(dc, 0, rc.bottom - STATUS_H, rc.right, STATUS_H, RGB(240, 241, 244));

    int chars = g_editor ? GetWindowTextLengthW(g_editor) : 0;
    wsprintfW(buf, L"A4 · 缩放 %d%% · %d 字", (int)(g_zoom * 100), chars);
    DrawLabel(dc, g_fontUI, RGB(92, 98, 112), buf, 16, rc.bottom - STATUS_H,
              rc.right - 32, STATUS_H, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    if (g_file[0])
        DrawLabel(dc, g_fontUI, RGB(92, 98, 112), g_file, 0, rc.bottom - STATUS_H,
                  rc.right - 16, STATUS_H, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    EndPaint(g_main, &ps);
}

/* ---------- 交互 ---------- */

static void HitButton(int x, int y)
{
    for (int i = 0; i < g_btnCount; i++)
    {
        Btn *b = &g_btns[i];
        if (x < b->x || x >= b->x + b->w || y < b->y || y >= b->y + b->h) continue;

        switch (b->id)
        {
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
        default: break;
        }

        InvalidateRect(g_main, NULL, FALSE);
        SetFocus(g_editor);
        return;
    }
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
        LayoutButtons();
        SetTimer(hwnd, ID_TIMER, 700, NULL);
        return 0;
    }
    case WM_SIZE:
        LayoutButtons();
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
        int hit = -1;
        for (int i = 0; i < g_btnCount; i++)
            if (x >= g_btns[i].x && x < g_btns[i].x + g_btns[i].w &&
                y >= g_btns[i].y && y < g_btns[i].y + g_btns[i].h) { hit = i; break; }
        if (hit != g_hover)
        {
            g_hover = hit;
            RECT bar = { 0, 0, 2000, TOP_H };
            InvalidateRect(hwnd, &bar, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
        HitButton(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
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
                             1200, 900, NULL, NULL, inst, NULL);
    if (!g_main) return 0;

    ShowWindow(g_main, show);
    UpdateWindow(g_main);
    SetFocus(g_editor);

    SetWindowTextW(g_main, APP_NAME L" - 未命名");

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
