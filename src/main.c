/*
 * Quiddre Officer - 主程序骨架
 * 纯 Win32 + GDI，第一版只做窗口与 A4 画布，验证工具链与编译产物。
 * 后续阶段再接入 Direct2D / DirectWrite 与 docx 解析。
 */

#include <windows.h>
#include <math.h>
#include <stdio.h>

#define APP_NAME   L"Quiddre Officer"
#define APP_VER    L"0.1.0"

/* A4 在 96 DPI 下的像素尺寸 */
#define PAGE_W    794
#define PAGE_H    1123

static HBRUSH  g_bgBrush    = NULL;   /* 窗口底色 */
static HBRUSH  g_pageBrush  = NULL;   /* 纸张白 */
static HFONT   g_fontTitle  = NULL;
static HFONT   g_fontUI     = NULL;
static HFONT   g_fontSmall  = NULL;

static void MakeFonts(int dpi)
{
    int base = MulDiv(9, dpi, 96);
    g_fontTitle = CreateFontW(-MulDiv(15, dpi, 96), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0,
                              DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, L"微软雅黑");
    g_fontUI    = CreateFontW(-base, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                              OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH, L"微软雅黑");
    g_fontSmall = CreateFontW(-MulDiv(8, dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                              DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, L"微软雅黑");
}

static void DrawTextAt(HDC dc, HFONT font, COLORREF color, const wchar_t *text, RECT rc, UINT flags)
{
    HGDIOBJ oldFont;
    COLORREF oldColor;
    SetBkMode(dc, TRANSPARENT);
    oldFont  = SelectObject(dc, font);
    oldColor = SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &rc, flags | DT_NOPREFIX);
    SetTextColor(dc, oldColor);
    SelectObject(dc, oldFont);
}

static void Paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);

    int w = rc.right;
    int h = rc.bottom;
    int topH = 40;
    int statusH = 30;

    /* 底色 */
    FillRect(dc, &rc, g_bgBrush);

    /* 顶栏 */
    RECT top = {0, 0, w, topH};
    HBRUSH topBrush = CreateSolidBrush(RGB(28, 29, 34));
    FillRect(dc, &top, topBrush);
    DeleteObject(topBrush);

    RECT accent = {0, topH - 2, w, topH};
    HBRUSH accentBrush = CreateSolidBrush(RGB(31, 79, 168));
    FillRect(dc, &accent, accentBrush);
    DeleteObject(accentBrush);

    RECT titleRc = {18, 8, w - 200, topH - 6};
    DrawTextAt(dc, g_fontTitle, RGB(236, 238, 242), APP_NAME, titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    RECT verRc = {w - 190, 8, w - 16, topH - 6};
    DrawTextAt(dc, g_fontSmall, RGB(150, 156, 170), APP_VER L"  ·  空白文档", verRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    /* 工作区 */
    int areaX = 0;
    int areaY = topH;
    int areaW = w;
    int areaH = h - topH - statusH;
    if (areaH < 40) areaH = 40;

    double zoom = fmin((double)(areaW - 80) / PAGE_W, (double)(areaH - 60) / PAGE_H);
    if (zoom > 1.0) zoom = 1.0;
    if (zoom < 0.2) zoom = 0.2;

    int pw = (int)(PAGE_W * zoom);
    int ph = (int)(PAGE_H * zoom);
    int px = areaX + (areaW - pw) / 2;
    int py = areaY + (areaH - ph) / 2;
    if (py < areaY + 20) py = areaY + 20;

    /* 纸张阴影 */
    RECT shadow = {px + 3, py + 4, px + pw + 3, py + ph + 4};
    HBRUSH shadowBrush = CreateSolidBrush(RGB(196, 199, 206));
    FillRect(dc, &shadow, shadowBrush);
    DeleteObject(shadowBrush);

    /* 纸张 */
    RECT page = {px, py, px + pw, py + ph};
    FillRect(dc, &page, g_pageBrush);

    HPEN pen = CreatePen(PS_SOLID, 1, RGB(214, 217, 224));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, px, py, NULL);
    LineTo(dc, px + pw - 1, py);
    LineTo(dc, px + pw - 1, py + ph - 1);
    LineTo(dc, px, py + ph - 1);
    LineTo(dc, px, py);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    /* 纸张首页提示 */
    RECT hint = {px, py + ph / 2 - 40, px + pw, py + ph / 2 + 40};
    DrawTextAt(dc, g_fontTitle, RGB(176, 181, 192), L"Quiddre Officer", hint,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    RECT hint2 = {px, py + ph / 2 - 14, px + pw, py + ph / 2 + 30};
    DrawTextAt(dc, g_fontSmall, RGB(190, 194, 204), L"空白文档 · 尚未接入排版内核", hint2,
               DT_CENTER | DT_TOP | DT_SINGLELINE);

    /* 状态栏 */
    RECT status = {0, h - statusH, w, h};
    HBRUSH statusBrush = CreateSolidBrush(RGB(240, 241, 244));
    FillRect(dc, &status, statusBrush);
    DeleteObject(statusBrush);

    wchar_t info[128];
    swprintf(info, 128, L"A4 · 210×297mm · 缩放 %d%%", (int)(zoom * 100));
    RECT infoRc = {16, h - statusH, w - 16, h};
    DrawTextAt(dc, g_fontUI, RGB(92, 98, 112), info, infoRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    EndPaint(hwnd, &ps);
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
        MakeFonts(dpi);
        g_bgBrush   = CreateSolidBrush(RGB(238, 239, 242));
        g_pageBrush = CreateSolidBrush(RGB(255, 255, 255));
        return 0;
    }
    case WM_PAINT:
        Paint(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;
    case WM_DESTROY:
        if (g_fontTitle) DeleteObject(g_fontTitle);
        if (g_fontUI)    DeleteObject(g_fontUI);
        if (g_fontSmall) DeleteObject(g_fontSmall);
        if (g_bgBrush)   DeleteObject(g_bgBrush);
        if (g_pageBrush) DeleteObject(g_pageBrush);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    (void)prev;
    (void)cmdline;

    /* 高分屏按系统 DPI 缩放 */
    typedef BOOL (WINAPI *SetCtxFn)(HANDLE);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32)
    {
        SetCtxFn fn = (SetCtxFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (fn) fn((HANDLE)-4); /* PER_MONITOR_AWARE_V2 */
        else SetProcessDPIAware();
    }

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = inst;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"QuiddreOfficerMain";
    wc.hIcon         = LoadIconW(inst, L"APPICON");
    if (!wc.hIcon) wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, APP_NAME L" - 未命名",
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                1200, 860, NULL, NULL, inst, NULL);
    if (!hwnd) return 0;

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
