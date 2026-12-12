/*
 * Quiddre Officer 0.4.0
 * 自研文档格式 QROF：按段落 + 字符 run 存，纯文本可读。
 * 兼容出口保留 RTF / TXT，打开时按扩展名分流。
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
#include <string.h>
#include <wchar.h>

#define APP_NAME   L"Quiddre Officer"
#define APP_VER    L"0.4.0"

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
#define ID_EXP_QROF 1017
#define ID_EXP_RTF  1018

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
    return save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
}

static BOOL EndsWithI(const wchar_t *s, const wchar_t *suffix)
{
    int ls = lstrlenW(s), lf = lstrlenW(suffix);
    if (lf > ls) return FALSE;
    return lstrcmpiW(s + ls - lf, suffix) == 0;
}

/* ---------- QROF 写入 ---------- */

static wchar_t *g_qbuf = NULL;
static int      g_qlen = 0;
static int      g_qcap = 0;

static void QBReset(void) { g_qlen = 0; }

static void QBEnsure(int add)
{
    if (g_qlen + add + 1 > g_qcap)
    {
        g_qcap = (g_qlen + add) * 2 + 1024;
        g_qbuf = (wchar_t *)realloc(g_qbuf, (size_t)g_qcap * sizeof(wchar_t));
    }
}

static void QBPut(const wchar_t *s)
{
    int n = lstrlenW(s);
    QBEnsure(n);
    memcpy(g_qbuf + g_qlen, s, (size_t)n * sizeof(wchar_t));
    g_qlen += n;
}

static void QBPutC(wchar_t c)
{
    QBEnsure(1);
    g_qbuf[g_qlen++] = c;
}

static void QBPutI(int v)
{
    wchar_t t[16];
    wsprintfW(t, L"%d", v);
    QBPut(t);
}

static void GetCharFmtAt(int pos, int *bold, int *under, int *pt)
{
    CHARRANGE cr;
    cr.cpMin = pos;
    cr.cpMax = pos + 1;
    SendMessageW(g_editor, EM_EXSETSEL, 0, (LPARAM)&cr);

    CHARFORMAT2W cf;
    ZeroMemory(&cf, sizeof(cf));
    cf.cbSize = sizeof(cf);
    SendMessageW(g_editor, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);

    *bold  = (cf.dwEffects & CFE_BOLD) ? 1 : 0;
    *under = (cf.dwEffects & CFE_UNDERLINE) ? 1 : 0;
    *pt    = cf.yHeight / 20;
    if (*pt <= 0) *pt = FONT_PT[g_fontIdx];
}

static BOOL WriteUtf8W(const wchar_t *path, const wchar_t *buf, int len)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    int bytes = WideCharToMultiByte(CP_UTF8, 0, buf, len, NULL, 0, NULL, NULL);
    char *u8 = (char *)malloc(bytes > 0 ? bytes : 1);
    BOOL ok = FALSE;
    if (u8 && bytes > 0)
    {
        WideCharToMultiByte(CP_UTF8, 0, buf, len, u8, bytes, NULL, NULL);
        DWORD w = 0;
        ok = WriteFile(h, u8, (DWORD)bytes, &w, NULL) != 0;
    }
    free(u8);
    CloseHandle(h);
    return ok;
}

static BOOL SaveQrof(const wchar_t *path)
{
    int n = GetWindowTextLengthW(g_editor);
    if (n < 0) n = 0;
    wchar_t *txt = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
    if (!txt) return FALSE;
    GetWindowTextW(g_editor, txt, n + 1);

    QBReset();
    QBPut(L"QROF 1\nfont=宋体\n\n");

    int lines = (int)SendMessageW(g_editor, EM_GETLINECOUNT, 0, 0);
    for (int i = 0; i < lines; i++)
    {
        int cs = (int)SendMessageW(g_editor, EM_LINEINDEX, i, 0);
        int ce = (i + 1 < lines) ? (int)SendMessageW(g_editor, EM_LINEINDEX, i + 1, 0) : n;
        if (cs < 0 || ce <= cs) continue;

        CHARRANGE cr;
        cr.cpMin = cs; cr.cpMax = cs;
        SendMessageW(g_editor, EM_EXSETSEL, 0, (LPARAM)&cr);

        PARAFORMAT2 pf;
        ZeroMemory(&pf, sizeof(pf));
        pf.cbSize = sizeof(pf);
        SendMessageW(g_editor, EM_GETPARAFORMAT, 0, (LPARAM)&pf);

        QBPut(L"P align=");  QBPutI(pf.wAlignment);
        QBPut(L" line=");    QBPutI(pf.bLineSpacingRule);
        QBPut(L" indent=");  QBPutI(pf.dxOffset > 0 ? 1 : 0);
        QBPutC(L'\n');

        int p = cs;
        while (p < ce && (txt[p] == L'\r' || txt[p] == L'\n')) p++;
        while (p < ce && txt[p] != L'\r' && txt[p] != L'\n')
        {
            int b, u, sz;
            GetCharFmtAt(p, &b, &u, &sz);
            QBPut(L"R b="); QBPutI(b);
            QBPut(L" u=");  QBPutI(u);
            QBPut(L" size="); QBPutI(sz);
            QBPutC(L'\n');
            QBPut(L"T ");

            while (p < ce && txt[p] != L'\r' && txt[p] != L'\n')
            {
                if (p > cs)
                {
                    int b2, u2, s2;
                    GetCharFmtAt(p, &b2, &u2, &s2);
                    if (b2 != b || u2 != u || s2 != sz) break;
                }
                wchar_t c = txt[p];
                if (c == L'\\') QBPut(L"\\\\");
                else QBPutC(c);
                p++;
            }
            QBPutC(L'\n');
        }
    }

    BOOL ok = WriteUtf8W(path, g_qbuf, g_qlen);
    free(txt);
    return ok;
}

/* ---------- QROF 读取 ---------- */

#define QMAXPAR 4000
#define QMAXRUN 12000

typedef struct { int align, line, indent, cpStart, cpEnd; } QPar;
typedef struct { int b, u, size, cpStart, cpEnd; } QRun;

static int QKeyInt(const wchar_t *line, const wchar_t *key)
{
    const wchar_t *p = wcsstr(line, key);
    if (!p) return 0;
    return _wtoi(p + lstrlenW(key));
}

static BOOL LoadQrof(const wchar_t *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    DWORD size = GetFileSize(h, NULL);
    char *raw = (char *)malloc((size_t)size + 1);
    if (!raw) { CloseHandle(h); return FALSE; }

    DWORD rd = 0;
    ReadFile(h, raw, size, &rd, NULL);
    raw[rd] = 0;
    CloseHandle(h);

    int wn = MultiByteToWideChar(CP_UTF8, 0, raw, (int)rd, NULL, 0);
    wchar_t *w = (wchar_t *)malloc(((size_t)wn + 2) * sizeof(wchar_t));
    BOOL ok = FALSE;
    if (w && wn > 0)
    {
        MultiByteToWideChar(CP_UTF8, 0, raw, (int)rd, w, wn);
        w[wn] = 0;

        if (wcsncmp(w, L"QROF", 4) == 0)
        {
            wchar_t *doc = (wchar_t *)malloc(((size_t)wn * 2 + 32) * sizeof(wchar_t));
            if (doc)
            {
                QPar *pars = (QPar *)malloc(sizeof(QPar) * QMAXPAR);
                QRun *runs = (QRun *)malloc(sizeof(QRun) * QMAXRUN);
                if (pars && runs)
                {
                    int dn = 0, np = 0, nr = 0, curRun = -1, curPar = -1;
                    wchar_t *p = w;

                    while (*p)
                    {
                        wchar_t *e = p;
                        while (*e && *e != L'\n') e++;
                        int len = (int)(e - p);
                        while (len > 0 && p[len - 1] == L'\r') len--;

                        if (len > 0)
                        {
                            if (p[0] == L'P' && (len == 1 || p[1] == L' '))
                            {
                                if (np > 0) doc[dn++] = L'\r';
                                if (np < QMAXPAR)
                                {
                                    QPar *q = &pars[np++];
                                    q->align  = QKeyInt(p, L"align=");
                                    q->line   = QKeyInt(p, L"line=");
                                    q->indent = QKeyInt(p, L"indent=");
                                    q->cpStart = dn;
                                    q->cpEnd   = dn;
                                    curPar = np - 1;
                                    curRun = -1;
                                }
                            }
                            else if (p[0] == L'R' && (len == 1 || p[1] == L' '))
                            {
                                if (nr < QMAXRUN)
                                {
                                    QRun *r = &runs[nr++];
                                    r->b    = QKeyInt(p, L"b=");
                                    r->u    = QKeyInt(p, L"u=");
                                    r->size = QKeyInt(p, L"size=");
                                    r->cpStart = dn;
                                    r->cpEnd   = dn;
                                    curRun = nr - 1;
                                }
                            }
                            else if (p[0] == L'T' && (len == 1 || p[1] == L' '))
                            {
                                int k = (len >= 2) ? 2 : len;
                                while (k < len)
                                {
                                    wchar_t c = p[k];
                                    if (c == L'\\' && k + 1 < len)
                                    {
                                        wchar_t n2 = p[k + 1];
                                        doc[dn++] = (n2 == L'n') ? L' ' : n2;
                                        k += 2;
                                    }
                                    else { doc[dn++] = c; k++; }
                                }
                                if (curRun >= 0) runs[curRun].cpEnd = dn;
                            }
                        }
                        p = e;
                        if (*p == L'\n') p++;
                    }

                    for (int i = 0; i < np; i++)
                        pars[i].cpEnd = (i + 1 < np) ? pars[i + 1].cpStart : dn;

                    doc[dn] = 0;
                    (void)curPar;
                    SetWindowTextW(g_editor, doc);

                    for (int i = 0; i < nr; i++)
                    {
                        if (runs[i].cpEnd <= runs[i].cpStart) continue;
                        CHARRANGE cr;
                        cr.cpMin = runs[i].cpStart;
                        cr.cpMax = runs[i].cpEnd;
                        SendMessageW(g_editor, EM_EXSETSEL, 0, (LPARAM)&cr);

                        CHARFORMAT2W cf;
                        ZeroMemory(&cf, sizeof(cf));
                        cf.cbSize = sizeof(cf);
                        cf.dwMask = CFM_FACE | CFM_SIZE | CFM_CHARSET | CFM_BOLD | CFM_UNDERLINE;
                        cf.yHeight = runs[i].size * 20;
                        if (cf.yHeight <= 0) cf.yHeight = 240;
                        cf.bCharSet = GB2312_CHARSET;
                        lstrcpynW(cf.szFaceName, L"宋体", LF_FACESIZE);
                        cf.dwEffects = (runs[i].b ? CFE_BOLD : 0) | (runs[i].u ? CFE_UNDERLINE : 0);
                        SendMessageW(g_editor, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
                    }

                    for (int i = 0; i < np; i++)
                    {
                        if (pars[i].cpStart >= dn) continue;
                        CHARRANGE cr;
                        cr.cpMin = pars[i].cpStart;
                        cr.cpMax = pars[i].cpStart + 1;
                        if (cr.cpMax > dn) cr.cpMax = dn;
                        SendMessageW(g_editor, EM_EXSETSEL, 0, (LPARAM)&cr);

                        PARAFORMAT2 pf;
                        ZeroMemory(&pf, sizeof(pf));
                        pf.cbSize = sizeof(pf);
                        pf.dwMask = PFM_ALIGNMENT | PFM_LINESPACING | PFM_OFFSET | PFM_STARTINDENT;
                        pf.wAlignment = (WORD)pars[i].align;
                        pf.bLineSpacingRule = (BYTE)pars[i].line;
                        pf.dxStartIndent = 0;
                        pf.dxOffset = pars[i].indent ? 480 : 0;
                        SendMessageW(g_editor, EM_SETPARAFORMAT, 0, (LPARAM)&pf);
                    }
                    ok = TRUE;
                }
                free(pars);
                free(runs);
                free(doc);
            }
        }
        free(w);
    }
    free(raw);
    return ok;
}

/* ---------- 保存 / 打开 / 导出 ---------- */

static void DoSave(void)
{
    wchar_t path[MAX_PATH];
    lstrcpynW(path, g_file, MAX_PATH);
    if (!PickPath(TRUE, L"Quiddre 文档 (*.qrof)\0*.qrof\0", L"qrof", path)) return;

    if (!SaveQrof(path))
    {
        MessageBoxW(g_main, L"无法写入文件。", APP_NAME, MB_ICONERROR);
        return;
    }

    lstrcpynW(g_file, path, MAX_PATH);
    SetWindowTextW(g_main, path);
}

static BOOL LoadAny(const wchar_t *path)
{
    BOOL ok = FALSE;
    if (EndsWithI(path, L".rtf"))
    {
        HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE)
        {
            StreamCtx ctx = { h };
            EDITSTREAM es;
            ZeroMemory(&es, sizeof(es));
            es.dwCookie = (DWORD_PTR)&ctx;
            es.pfnCallback = InStream;
            SendMessageW(g_editor, EM_STREAMIN, SF_RTF, (LPARAM)&es);
            CloseHandle(h);
            ok = TRUE;
        }
    }
    else
    {
        ok = LoadQrof(path);
    }

    if (ok)
    {
        lstrcpynW(g_file, path, MAX_PATH);
        SetWindowTextW(g_main, path);
    }
    return ok;
}

static void DoOpen(void)
{
    wchar_t path[MAX_PATH] = L"";
    const wchar_t *filter = L"Quiddre 文档 (*.qrof)\0*.qrof\0RTF 文档 (*.rtf)\0*.rtf\0所有文件 (*.*)\0*.*\0";
    if (!PickPath(FALSE, filter, L"qrof", path)) return;

    if (!LoadAny(path))
        MessageBoxW(g_main, L"这个文件打不开，不是 QROF 或 RTF 文档。", APP_NAME, MB_ICONWARNING);
}

static void DoExportQrof(void)
{
    wchar_t path[MAX_PATH] = L"未命名.qrof";
    if (!PickPath(TRUE, L"Quiddre 文档 (*.qrof)\0*.qrof\0", L"qrof", path)) return;
    if (!SaveQrof(path)) MessageBoxW(g_main, L"无法写入文件。", APP_NAME, MB_ICONERROR);
}

static void DoExportRtf(void)
{
    wchar_t path[MAX_PATH] = L"未命名.rtf";
    if (!PickPath(TRUE, L"RTF 文档 (*.rtf)\0*.rtf\0", L"rtf", path)) return;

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
    AddItem(&x, TAB_FILE, 68, L"新建", ID_NEW);
    AddItem(&x, TAB_FILE, 68, L"打开", ID_OPEN);
    AddItem(&x, TAB_FILE, 68, L"保存", ID_SAVE);
    AddGroup(start, x - 6, L"文件", TAB_FILE);

    start = x + 6;
    AddItem(&x, TAB_FILE, 92, L"导出 QROF", ID_EXP_QROF);
    AddItem(&x, TAB_FILE, 84, L"导出 RTF",  ID_EXP_RTF);
    AddItem(&x, TAB_FILE, 84, L"导出 TXT",  ID_TXT);
    AddGroup(start, x - 6, L"导出", TAB_FILE);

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

    DrawLabel(dc, g_fontSmall, RGB(160, 160, 160), L"© 2026 Quiddre (LZM). All Rights Reserved.",
              rc.right / 2 - 160, rc.bottom - STATUS_H, rc.right / 2 + 160, STATUS_H,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);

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
        case ID_EXP_QROF: DoExportQrof(); break;
        case ID_EXP_RTF:  DoExportRtf(); break;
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
    (void)prev;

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
    wc.hIconSm = (HICON)LoadImageW(inst, L"APPICON", IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    RegisterClassExW(&wc);

    g_main = CreateWindowExW(0, wc.lpszClassName, APP_NAME L" - 未命名",
                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             1280, 940, NULL, NULL, inst, NULL);
    if (!g_main) return 0;

    ShowWindow(g_main, show);
    UpdateWindow(g_main);
    SetFocus(g_editor);

    /* 双击文件时由命令行带路径进来 */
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
        if (j > 0)
        {
            if (LoadAny(path)) SetFocus(g_editor);
            else MessageBoxW(g_main, L"这个文件打不开，不是 QROF 或 RTF 文档。", APP_NAME, MB_ICONWARNING);
        }
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
