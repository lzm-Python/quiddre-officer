/*
 * windows.h - Linux 上的最小 Win32 垫层（只够 qdoc.c / layout.c 原样编译）
 *   文件 IO 走 POSIX，宽窄字符转换走 UTF-8 手写转换，
 *   字体度量走 Pango（与绘制共用同一套度量，保证排出来的行盒和画出来的一致）。
 */
#ifndef QO_WINDOWS_SHIM_H
#define QO_WINDOWS_SHIM_H

#include <stddef.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 基础类型 ---- */
typedef int            BOOL;
typedef unsigned int   DWORD;
typedef unsigned long  ULONG;
typedef int            HANDLE;
typedef long           LONG;
typedef void          *LPVOID;
typedef void          *LPCVOID;
typedef char          *LPSTR;
typedef const char    *LPCSTR;

#ifndef TRUE
#define TRUE  1
#define FALSE 0
#endif

#define INVALID_HANDLE_VALUE (-1)
#define INVALID_FILE_SIZE ((DWORD)0xFFFFFFFFu)
#define CP_UTF8 65001
#define CP_936  936      /* GBK：读中文 CSV 用，实现在 shim.c 里走 iconv */

#ifndef MAX_PATH
#define MAX_PATH 260
#endif

/* CreateFileW 用的常量 */
#define GENERIC_READ          0x80000000u
#define GENERIC_WRITE         0x40000000u
#define FILE_SHARE_READ       0x00000001u
#define OPEN_EXISTING         3
#define CREATE_ALWAYS         2
#define FILE_ATTRIBUTE_NORMAL 0x80

/* ---- 文件 IO ---- */
HANDLE CreateFileW(const wchar_t *path, DWORD access, DWORD share, void *sa,
                   DWORD disposition, DWORD flags, void *tmpl);
BOOL   ReadFile(HANDLE h, void *buf, DWORD n, DWORD *got, void *ov);
BOOL   WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *put, void *ov);
DWORD  GetFileSize(HANDLE h, DWORD *high);
BOOL   CloseHandle(HANDLE h);
DWORD  GetTempPathW(DWORD n, wchar_t *buf);
BOOL   DeleteFileW(const wchar_t *path);
wchar_t *lstrcpyW(wchar_t *d, const wchar_t *s);
wchar_t *lstrcatW(wchar_t *d, const wchar_t *s);
wchar_t *lstrcpynW(wchar_t *d, const wchar_t *s, int n);
char    *lstrcpynA(char *d, const char *s, int n);

/* ---- 编码转换 ---- */
int WideCharToMultiByte(unsigned cp, DWORD flags, const wchar_t *src, int slen,
                        char *dst, int dlen, const char *defCh, BOOL *used);
int MultiByteToWideChar(unsigned cp, DWORD flags, const char *src, int slen,
                        wchar_t *dst, int dlen);

/* ---- GDI 假面（真身是 Pango） ---- */
typedef struct QFontRec *HFONT;
typedef struct QDcRec   *HDC;
typedef void            *HGDIOBJ;

typedef struct { LONG cx, cy; } SIZE;
typedef struct {
    LONG tmHeight;
    LONG tmAscent;
    LONG tmDescent;
    LONG tmInternalLeading;
    LONG tmExternalLeading;
    LONG tmAveCharWidth;
    LONG tmMaxCharWidth;
    LONG tmWeight;
    LONG tmOverhang;
    LONG tmDigitizedAspectX;
    LONG tmDigitizedAspectY;
    wchar_t tmFirstChar;
    wchar_t tmLastChar;
    wchar_t tmDefaultChar;
    wchar_t tmBreakChar;
    unsigned char tmItalic, tmUnderlined, tmStruckOut, tmPitchAndFamily, tmCharSet;
} TEXTMETRICW;

#define FW_NORMAL         400
#define FW_BOLD           700
#define GB2312_CHARSET    134
#define OUT_TT_PRECIS     4
#define CLIP_DEFAULT_PRECIS 0
#define CLEARTYPE_QUALITY 5
#define DEFAULT_PITCH     0
#define TRANSPARENT       1

HDC    CreateCompatibleDC(HDC like);
HFONT  CreateFontW(int height, int width, int esc, int orient, int weight,
                   DWORD italic, DWORD under, DWORD strike, DWORD charset,
                   DWORD outPrec, DWORD clipPrec, DWORD quality, DWORD pitch,
                   const wchar_t *face);
HGDIOBJ SelectObject(HDC dc, HGDIOBJ obj);
BOOL   DeleteObject(HGDIOBJ obj);
int    SetBkMode(HDC dc, int mode);
BOOL   GetTextMetricsW(HDC dc, TEXTMETRICW *tm);
BOOL   GetTextExtentPoint32W(HDC dc, const wchar_t *s, int n, SIZE *sz);
int    MulDiv(int a, int b, int c);

#ifdef __cplusplus
}
#endif

#endif /* QO_WINDOWS_SHIM_H */
