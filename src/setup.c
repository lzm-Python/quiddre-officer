/*
 * Quiddre Officer 安装器
 * 不引 Inno / NSIS：自己就是一个 exe，主程序以「附加载荷 + 16 字节尾记录」的形式
 * 追加在自己后面，运行时读自己的尾巴把载荷还原出来。
 *
 * 载荷布局：[QuiddreOfficer.exe 字节][uint64 载荷长度]["QOINST01"]
 * 安装位置：%LOCALAPPDATA%\Programs\QuiddreOfficer（不要求管理员）
 * 会做的事：落文件、建桌面与开始菜单快捷方式、关联网 .qrof、写卸载登记
 * 参数：/uninstall 卸载（删快捷方式、注册表、目录，最后删自己）
 *
 * © 2026 Quiddre (LZM). All Rights Reserved.
 */

#define WINVER 0x0601
#define _WIN32_WINNT 0x0601

#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <stdio.h>
#include <string.h>

#define APP_NAME  L"Quiddre Officer"
#define APP_VER   L"0.9.10"
#define PROG_EXE  L"QuiddreOfficer.exe"
#define MAGIC     "QOINST01"
#define FOOT      16

static HWND  g_win = NULL;
static HWND  g_stat = NULL;
static wchar_t g_dir[MAX_PATH];
static wchar_t g_exe[MAX_PATH];
static int   g_uninstall = 0;
static int   g_quiet = 0;
static int   g_done = 0;

static void SetStat(const wchar_t *s)
{
    if (!g_stat) return;
    SetWindowTextW(g_stat, s);
    UpdateWindow(g_stat);
}

/* ---------- 读自己的载荷 ---------- */

static BOOL ReadPayload(const wchar_t *self, unsigned char **out, DWORD *outLen)
{
    HANDLE h = CreateFileW(self, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < FOOT) { CloseHandle(h); return FALSE; }

    unsigned char foot[FOOT];
    LARGE_INTEGER pos;
    pos.QuadPart = sz.QuadPart - FOOT;
    SetFilePointerEx(h, pos, NULL, FILE_BEGIN);
    DWORD got = 0;
    ReadFile(h, foot, FOOT, &got, NULL);
    if (got != FOOT || memcmp(foot + 8, MAGIC, 8) != 0) { CloseHandle(h); return FALSE; }

    unsigned long long len = 0;
    memcpy(&len, foot, 8);
    if (len == 0 || (long long)len > sz.QuadPart) { CloseHandle(h); return FALSE; }

    pos.QuadPart = sz.QuadPart - FOOT - (LONGLONG)len;
    SetFilePointerEx(h, pos, NULL, FILE_BEGIN);

    unsigned char *buf = (unsigned char *)malloc((size_t)len);
    if (!buf) { CloseHandle(h); return FALSE; }

    DWORD total = 0;
    while (total < (DWORD)len)
    {
        DWORD n = 0;
        if (!ReadFile(h, buf + total, (DWORD)len - total, &n, NULL) || n == 0) break;
        total += n;
    }
    CloseHandle(h);

    if (total != (DWORD)len) { free(buf); return FALSE; }
    *out = buf;
    *outLen = (DWORD)len;
    return TRUE;
}

/* ---------- 路径与目录 ---------- */

static BOOL EnsureDir(const wchar_t *path)
{
    wchar_t tmp[MAX_PATH];
    lstrcpynW(tmp, path, MAX_PATH);

    for (wchar_t *p = tmp + 3; *p; p++)
    {
        if (*p != L'\\') continue;
        *p = 0;
        CreateDirectoryW(tmp, NULL);
        *p = L'\\';
    }
    CreateDirectoryW(tmp, NULL);
    return GetFileAttributesW(tmp) != INVALID_FILE_ATTRIBUTES;
}

static BOOL Join(wchar_t *out, const wchar_t *a, const wchar_t *b)
{
    wsprintfW(out, L"%s\\%s", a, b);
    return TRUE;
}

/* ---------- 快捷方式 ---------- */

static BOOL MakeLink(const wchar_t *lnk, const wchar_t *target, const wchar_t *workdir)
{
    IShellLinkW *sl = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IShellLinkW, (void **)&sl)) || !sl) return FALSE;

    wchar_t args[64];
    wsprintfW(args, L"");
    sl->lpVtbl->SetPath(sl, target);
    sl->lpVtbl->SetArguments(sl, args);
    sl->lpVtbl->SetWorkingDirectory(sl, workdir);
    sl->lpVtbl->SetDescription(sl, APP_NAME L" 文档");

    IPersistFile *pf = NULL;
    BOOL ok = FALSE;
    if (SUCCEEDED(sl->lpVtbl->QueryInterface(sl, &IID_IPersistFile, (void **)&pf)) && pf)
    {
        ok = SUCCEEDED(pf->lpVtbl->Save(pf, lnk, TRUE));
        pf->lpVtbl->Release(pf);
    }
    sl->lpVtbl->Release(sl);
    return ok;
}

/* ---------- 注册表 ---------- */

static void SetStr(HKEY root, const wchar_t *key, const wchar_t *name, const wchar_t *val)
{
    HKEY h = NULL;
    if (RegCreateKeyExW(root, key, 0, NULL, 0, KEY_WRITE, NULL, &h, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(h, name, 0, REG_SZ, (const BYTE *)val, (DWORD)((lstrlenW(val) + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
}

static void DelTree(HKEY root, const wchar_t *key)
{
    RegDeleteTreeW(root, key);
}

static int ReadStr(HKEY root, const wchar_t *sub, const wchar_t *val, wchar_t *out, int cap)
{
    HKEY k;
    out[0] = 0;
    if (RegOpenKeyExW(root, sub, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return 0;
    DWORD cb = (DWORD)(cap * sizeof(wchar_t)), type = 0;
    int ok = (RegQueryValueExW(k, val, NULL, &type, (BYTE *)out, &cb) == ERROR_SUCCESS && type == REG_SZ);
    RegCloseKey(k);
    if (ok) out[cap - 1] = 0;
    return ok;
}

/* 图标外壳：把 .docx 的默认 ProgID 换成我们自己的类，
   类里放我们的图标 + 沿用原程序的打开命令 —— 图标变了，双击还是 Office / WPS。 */
static void IconShim(const wchar_t *ext, const wchar_t *prog, const wchar_t *icon, const wchar_t *fallback)
{
    wchar_t cur[256] = L"", cmd[1024] = L"", path[256], bp[300], cls[256];

    ReadStr(HKEY_CLASSES_ROOT, ext, NULL, cur, 256);
    if (cur[0] && _wcsicmp(cur, prog))
    {
        wsprintfW(bp, L"Software\\Quiddre\\Officer\\Backup\\%s.prog", ext + 1);
        SetStr(HKEY_CURRENT_USER, bp, NULL, cur);

        wsprintfW(path, L"%s\\shell\\open\\command", cur);
        if (ReadStr(HKEY_CLASSES_ROOT, path, NULL, cmd, 1024) && cmd[0])
        {
            wsprintfW(bp, L"Software\\Quiddre\\Officer\\Backup\\%s.cmd", ext + 1);
            SetStr(HKEY_CURRENT_USER, bp, NULL, cmd);
        }
    }

    wsprintfW(bp, L"Software\\Quiddre\\Officer\\Backup\\%s.cmd", ext + 1);
    if (!ReadStr(HKEY_CURRENT_USER, bp, NULL, cmd, 1024)) cmd[0] = 0;

    wsprintfW(cls, L"Software\\Classes\\%s", prog);
    SetStr(HKEY_CURRENT_USER, cls, NULL, L"Quiddre Officer 文件");
    wsprintfW(path, L"%s\\DefaultIcon", cls);
    SetStr(HKEY_CURRENT_USER, path, NULL, icon);
    wsprintfW(path, L"%s\\shell\\open\\command", cls);
    SetStr(HKEY_CURRENT_USER, path, NULL, cmd[0] ? cmd : fallback);

    wsprintfW(path, L"Software\\Classes\\%s", ext);
    SetStr(HKEY_CURRENT_USER, path, NULL, prog);
}

static void IconUnshim(const wchar_t *ext, const wchar_t *prog)
{
    wchar_t cur[256] = L"", bp[300], path[256];

    wsprintfW(path, L"Software\\Classes\\%s", ext);
    if (ReadStr(HKEY_CURRENT_USER, path, NULL, cur, 256) && !_wcsicmp(cur, prog))
    {
        wsprintfW(bp, L"Software\\Quiddre\\Officer\\Backup\\%s.prog", ext + 1);
        if (ReadStr(HKEY_CURRENT_USER, bp, NULL, cur, 256) && cur[0])
        {
            wsprintfW(path, L"Software\\Classes\\%s", ext);
            SetStr(HKEY_CURRENT_USER, path, NULL, cur);
        }
        else
        {
            wsprintfW(path, L"Software\\Classes\\%s", ext);
            DelTree(HKEY_CURRENT_USER, path);
        }
    }

    wsprintfW(path, L"Software\\Classes\\%s", prog);
    DelTree(HKEY_CURRENT_USER, path);
    wsprintfW(bp, L"Software\\Quiddre\\Officer\\Backup\\%s.prog", ext + 1);
    DelTree(HKEY_CURRENT_USER, bp);
    wsprintfW(bp, L"Software\\Quiddre\\Officer\\Backup\\%s.cmd", ext + 1);
    DelTree(HKEY_CURRENT_USER, bp);
}

static void RegisterAssoc(void)
{
    wchar_t exe[MAX_PATH], cmd[MAX_PATH + 8], icon[MAX_PATH + 8];
    wchar_t iconDoc[MAX_PATH + 8], iconSheet[MAX_PATH + 8], iconSlide[MAX_PATH + 8];
    wchar_t iconMd[MAX_PATH + 8], iconCsv[MAX_PATH + 8], iconTsv[MAX_PATH + 8];
    wchar_t iconDocx[MAX_PATH + 8], iconXlsx[MAX_PATH + 8], iconPptx[MAX_PATH + 8];
    Join(exe, g_dir, PROG_EXE);
    wsprintfW(cmd, L"\"%s\" \"%%1\"", exe);
    wsprintfW(icon, L"%s,1", exe);
    wsprintfW(iconDoc, L"%s,2", exe);
    wsprintfW(iconSheet, L"%s,3", exe);
    wsprintfW(iconSlide, L"%s,4", exe);
    wsprintfW(iconMd, L"%s,5", exe);
    wsprintfW(iconCsv, L"%s,6", exe);
    wsprintfW(iconTsv, L"%s,7", exe);
    wsprintfW(iconDocx, L"%s,8", exe);
    wsprintfW(iconXlsx, L"%s,9", exe);
    wsprintfW(iconPptx, L"%s,10", exe);

    /* 自有格式：文档 / 表格 / 幻灯片 */
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\.qrof", NULL, L"Quiddre.Officer.Doc");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Doc", NULL, L"Quiddre Officer 文档");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Doc\\DefaultIcon", NULL, iconDoc);
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Doc\\shell\\open\\command", NULL, cmd);

    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\.qref", NULL, L"Quiddre.Officer.Sheet");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Sheet", NULL, L"Quiddre Officer 表格");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Sheet\\DefaultIcon", NULL, iconSheet);
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Sheet\\shell\\open\\command", NULL, cmd);

    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\.qrsl", NULL, L"Quiddre.Officer.Slide");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Slide", NULL, L"Quiddre Officer 幻灯片");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Slide\\DefaultIcon", NULL, iconSlide);
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Slide\\shell\\open\\command", NULL, cmd);

    /* 0.9.7：Markdown 与 CSV / TSV，各用自己的图标（5 / 6 / 7） */
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\.md", NULL, L"Quiddre.Officer.Md");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\.markdown", NULL, L"Quiddre.Officer.Md");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Md", NULL, L"Markdown 文档");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Md\\DefaultIcon", NULL, iconMd);
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Md\\shell\\open\\command", NULL, cmd);

    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\.csv", NULL, L"Quiddre.Officer.Csv");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Csv", NULL, L"CSV 表格");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Csv\\DefaultIcon", NULL, iconCsv);
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Csv\\shell\\open\\command", NULL, cmd);

    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\.tsv", NULL, L"Quiddre.Officer.Tsv");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Tsv", NULL, L"TSV 表格");
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Tsv\\DefaultIcon", NULL, iconTsv);
    SetStr(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Tsv\\shell\\open\\command", NULL, cmd);

    /* 0.9.8：OOXML 三件套换图标（8 / 9 / 10），双击仍交给 Office / WPS */
    IconShim(L".docx", L"Quiddre.Officer.Docx", iconDocx, cmd);
    IconShim(L".xlsx", L"Quiddre.Officer.Xlsx", iconXlsx, cmd);
    IconShim(L".pptx", L"Quiddre.Officer.Pptx", iconPptx, cmd);

    SetStr(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\QuiddreOfficer",
           L"DisplayName", APP_NAME);
    SetStr(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\QuiddreOfficer",
           L"DisplayVersion", APP_VER);
    SetStr(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\QuiddreOfficer",
           L"Publisher", L"Quiddre (LZM)");

    wchar_t un[MAX_PATH + 32];
    wsprintfW(un, L"\"%s\" /uninstall", g_exe);
    SetStr(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\QuiddreOfficer",
           L"UninstallString", un);

    /* 让资源管理器立刻重建图标缓存，不然装完还是老图标 */
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
}

static void UnregisterAssoc(void)
{
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\.qrof");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Doc");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\.qref");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Sheet");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\.qrsl");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Slide");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\.md");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\.markdown");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Md");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\.csv");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Csv");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\.tsv");
    DelTree(HKEY_CURRENT_USER, L"Software\\Classes\\Quiddre.Officer.Tsv");
    IconUnshim(L".docx", L"Quiddre.Officer.Docx");
    IconUnshim(L".xlsx", L"Quiddre.Officer.Xlsx");
    IconUnshim(L".pptx", L"Quiddre.Officer.Pptx");
    DelTree(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\QuiddreOfficer");
}

/* ---------- 安装 / 卸载 ---------- */

static void SleepUI(int ms)
{
    /* 静默模式没有消息循环，直接睡；否则 GetMessage 会把整个安装卡死 */
    if (g_quiet || !g_win) { Sleep((DWORD)ms); return; }

    MSG m;
    DWORD end = GetTickCount() + (DWORD)ms;
    while (GetTickCount() < end && GetMessageW(&m, NULL, 0, 0) > 0)
    {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

static BOOL CopyBytes(const wchar_t *dest, const unsigned char *buf, DWORD len)
{
    HANDLE h = CreateFileW(dest, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    DWORD total = 0;
    while (total < len)
    {
        DWORD n = 0;
        if (!WriteFile(h, buf + total, len - total, &n, NULL) || n == 0) break;
        total += n;
    }
    CloseHandle(h);
    return total == len;
}

static void DoInstall(void)
{
    unsigned char *payload = NULL;
    DWORD len = 0;

    SetStat(L"正在读取安装载荷…");
    if (!ReadPayload(g_exe, &payload, &len))
    {
        if (!g_quiet) MessageBoxW(g_win, L"安装包损坏：读不到内嵌的程序。请重新下载。",
                    APP_NAME, MB_ICONERROR);
        return;
    }

    SetStat(L"正在创建目录…");
    if (!EnsureDir(g_dir))
    {
        free(payload);
        if (!g_quiet) MessageBoxW(g_win, L"目录建不出来，检查一下有没有写权限。", APP_NAME, MB_ICONERROR);
        return;
    }

    wchar_t target[MAX_PATH];
    Join(target, g_dir, PROG_EXE);

    SetStat(L"正在写入程序…");
    if (!CopyBytes(target, payload, len))
    {
        free(payload);
        if (!g_quiet) MessageBoxW(g_win, L"程序写不进去。可能是同名文件正在运行，先关掉它。",
                    APP_NAME, MB_ICONERROR);
        return;
    }
    free(payload);
    SleepUI(80);

    SetStat(L"正在建快捷方式…");
    wchar_t desk[MAX_PATH] = L"", menu[MAX_PATH] = L"", lnk[MAX_PATH], dir2[MAX_PATH];

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desk)))
    {
        wsprintfW(lnk, L"%s\\Quiddre Officer.lnk", desk);
        MakeLink(lnk, target, g_dir);
    }
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, menu)))
    {
        wsprintfW(dir2, L"%s\\Quiddre Officer", menu);
        CreateDirectoryW(dir2, NULL);
        wsprintfW(lnk, L"%s\\Quiddre Officer.lnk", dir2);
        MakeLink(lnk, target, g_dir);
        wsprintfW(lnk, L"%s\\卸载 Quiddre Officer.lnk", dir2);
        MakeLink(lnk, g_exe, g_dir);
    }

    SetStat(L"正在关联 .qrof…");
    RegisterAssoc();
    SleepUI(80);

    SetStat(L"装好了。桌面和开始菜单都有入口，.qrof 双击直接开。");
    g_done = 1;
    if (!g_quiet) MessageBoxW(g_win, L"Quiddre Officer " APP_VER L" 装好了。\n\n"
                        L"桌面有快捷方式，开始菜单里有卸载入口。\n"
                        L".qrof 已关联，双击就能打开。",
                L"安装完成", MB_OK | MB_ICONINFORMATION);
    if (g_win) PostMessageW(g_win, WM_CLOSE, 0, 0);
}

static void DoUninstall(void)
{
    wchar_t desk[MAX_PATH] = L"", menu[MAX_PATH] = L"", p[MAX_PATH];

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desk)))
    {
        wsprintfW(p, L"%s\\Quiddre Officer.lnk", desk);
        DeleteFileW(p);
    }
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, menu)))
    {
        wsprintfW(p, L"%s\\Quiddre Officer\\Quiddre Officer.lnk", menu);
        DeleteFileW(p);
        wsprintfW(p, L"%s\\Quiddre Officer\\卸载 Quiddre Officer.lnk", menu);
        DeleteFileW(p);
        wsprintfW(p, L"%s\\Quiddre Officer", menu);
        RemoveDirectoryW(p);
    }

    UnregisterAssoc();

    /* 目录和自己都要等进程退出后才能删：交给 cmd 收尾 */
    wchar_t cmd[MAX_PATH * 3];
    wsprintfW(cmd, L"/c ping -n 3 127.0.0.1 > nul & del /f /q \"%s\\%s\" & rd /s /q \"%s\" & del /f /q \"%s\"",
              g_dir, PROG_EXE, g_dir, g_exe);

    ShellExecuteW(NULL, L"open", L"cmd.exe", cmd, NULL, SW_HIDE);

    g_done = 1;
    if (g_win) PostMessageW(g_win, WM_CLOSE, 0, 0);
}

/* ---------- 窗口 ---------- */

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m)
    {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) { if (g_uninstall) DoUninstall(); else DoInstall(); return 0; }
        if (LOWORD(wp) == IDCANCEL) { PostMessageW(h, WM_CLOSE, 0, 0); return 0; }
        break;
    case WM_CLOSE:
        if (!g_done && !g_uninstall)
        {
            if (MessageBoxW(h, L"还没装完，确实要退出吗？", APP_NAME,
                            MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
        }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show)
{
    (void)prev;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    GetModuleFileNameW(NULL, g_exe, MAX_PATH);

    if (cmd && wcsstr(cmd, L"/silent")) g_quiet = 1;

    if (cmd && (wcsstr(cmd, L"/uninstall") || wcsstr(cmd, L"-uninstall")))
        g_uninstall = 1;

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, g_dir)))
    {
        wchar_t sub[MAX_PATH];
        lstrcpynW(sub, g_dir, MAX_PATH);
        wsprintfW(g_dir, L"%s\\Programs\\QuiddreOfficer", sub);
    }
    else lstrcpynW(g_dir, L"C:\\QuiddreOfficer", MAX_PATH);

    /* 静默：给批处理/自动部署用，不建窗口 */
    if (g_quiet)
    {
        if (g_uninstall) DoUninstall(); else DoInstall();
        return g_done ? 0 : 1;
    }

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"QOInstaller";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);

    int W = 520, H = 250;
    int x = (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - H) / 2;

    g_win = CreateWindowExW(WS_EX_DLGMODALFRAME, L"QOInstaller",
                            g_uninstall ? L"卸载 Quiddre Officer" : L"安装 Quiddre Officer " APP_VER,
                            WS_POPUP | WS_CAPTION | WS_SYSMENU,
                            x, y, W, H, NULL, NULL, inst, NULL);
    if (!g_win) return 0;

    HFONT ui = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    HWND t1 = CreateWindowExW(0, L"STATIC", APP_NAME L"  " APP_VER, WS_CHILD | WS_VISIBLE,
                              24, 20, W - 48, 26, g_win, NULL, NULL, NULL);
    HWND t2 = CreateWindowExW(0, L"STATIC",
                              g_uninstall ? L"会把程序、快捷方式与 .qrof 关联一起删掉。"
                                          : L"纯 C 写的轻量办公软件，自有 QROF 格式。装到这里：",
                              WS_CHILD | WS_VISIBLE, 24, 50, W - 48, 20, g_win, NULL, NULL, NULL);
    HWND t3 = CreateWindowExW(0, L"STATIC", g_dir, WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS,
                              24, 74, W - 48, 20, g_win, NULL, NULL, NULL);
    g_stat = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
                             24, 108, W - 48, 40, g_win, NULL, NULL, NULL);

    HWND ok = CreateWindowExW(0, L"BUTTON", g_uninstall ? L"卸载" : L"安装",
                              WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                              W - 220, 180, 92, 30, g_win, (HMENU)IDOK, NULL, NULL);
    HWND ca = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE,
                              W - 120, 180, 92, 30, g_win, (HMENU)IDCANCEL, NULL, NULL);

    HFONT big = CreateFontW(-MulDiv(13, 96, 96), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
                            OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH, L"微软雅黑");
    SendMessageW(t1, WM_SETFONT, (WPARAM)big, TRUE);
    SendMessageW(t2, WM_SETFONT, (WPARAM)ui, TRUE);
    SendMessageW(t3, WM_SETFONT, (WPARAM)ui, TRUE);
    SendMessageW(g_stat, WM_SETFONT, (WPARAM)ui, TRUE);
    SendMessageW(ok, WM_SETFONT, (WPARAM)ui, TRUE);
    SendMessageW(ca, WM_SETFONT, (WPARAM)ui, TRUE);

    ShowWindow(g_win, show);
    UpdateWindow(g_win);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        if (!IsDialogMessageW(g_win, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return 0;
}



