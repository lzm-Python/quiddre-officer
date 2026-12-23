/*
 * csv.c - CSV / TSV 读写（Quiddre Officer 0.9.7）
 *
 * 表格视图的通用出入口：.csv 逗号、.tsv/.txt 制表符。
 * 读：先探 BOM，再试严格 UTF-8，不合法就当 GBK(936)；支持引号包裹、引号内换行、"" 转义。
 * 写：默认 UTF-8 带 BOM（Excel / WPS 双击不乱码），含分隔符或引号的格自动加引号。
 */
#include "qref.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
static FILE *Cfopen(const wchar_t *p, const wchar_t *m) { return _wfopen(p, m); }
#else
static FILE *Cfopen(const char *p, const char *m) { return fopen(p, m); }
#endif

/* ---------- 读文件 ---------- */

static unsigned char *Slurp(const QREF_PATH *path, int *outLen)
{
    FILE *f = Cfopen(path,
#ifdef _WIN32
                     L"rb"
#else
                     "rb"
#endif
    );
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 64L * 1024 * 1024) { fclose(f); return NULL; }
    unsigned char *b = (unsigned char *)malloc((size_t)sz + 2);
    if (!b) { fclose(f); return NULL; }
    size_t got = fread(b, 1, (size_t)sz, f);
    fclose(f);
    if ((long)got != sz) { free(b); return NULL; }
    b[sz] = 0;
    b[sz + 1] = 0;
    *outLen = (int)sz;
    return b;
}

/* UTF-8 严格校验：返回 1 表示整段是合法 UTF-8 */
static int ValidUtf8(const unsigned char *b, int n)
{
    int i = 0;
    while (i < n)
    {
        unsigned char c = b[i];
        int extra;
        if (c < 0x80) { i++; continue; }
        else if ((c & 0xE0) == 0xC0) extra = 1;
        else if ((c & 0xF0) == 0xE0) extra = 2;
        else if ((c & 0xF8) == 0xF0) extra = 3;
        else return 0;
        if (i + extra >= n) return 0;
        for (int k = 1; k <= extra; k++)
            if ((b[i + k] & 0xC0) != 0x80) return 0;
        i += extra + 1;
    }
    return 1;
}

/* 字节 → 宽字符；自动判编码 */
static wchar_t *ToWide(const unsigned char *b, int n, int *outLen)
{
    int off = 0, cp = CP_UTF8;
    int wide = 0;   /* 1 = 源是 UTF-16LE */

    if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) off = 3;
    else if (n >= 2 && b[0] == 0xFF && b[1] == 0xFE) { off = 2; wide = 1; }

    wchar_t *w = NULL;
    if (wide)
    {
        int len = (n - off) / 2;
        w = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
        if (w) memcpy(w, b + off, (size_t)len * sizeof(wchar_t));
        *outLen = len;
        if (w) w[len] = 0;
        return w;
    }

    if (off == 0 && !ValidUtf8(b, n)) cp = 936;   /* 不是 UTF-8 就按 GBK 解 */

    int len = MultiByteToWideChar(cp, 0, (const char *)b + off, n - off, NULL, 0);
    if (len <= 0) return NULL;
    w = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(cp, 0, (const char *)b + off, n - off, w, len);
    w[len] = 0;
    *outLen = len;
    return w;
}

/* ---------- 解析 ---------- */

/* 第一遍：引号感知地数行列（末尾换行不算新行） */
static void MeasureTable(const wchar_t *t, int n, wchar_t sep, int *outRows, int *outCols)
{
    int rows = 1, cols = 1, cur = 1, inQ = 0;

    for (int i = 0; i < n; i++)
    {
        wchar_t c = t[i];
        if (inQ)
        {
            if (c == L'"')
            {
                if (i + 1 < n && t[i + 1] == L'"') { i++; continue; }
                inQ = 0;
            }
            continue;
        }
        if (c == L'"') { inQ = 1; continue; }
        if (c == sep) { cur++; continue; }
        if (c == L'\r' || c == L'\n')
        {
            if (c == L'\r' && i + 1 < n && t[i + 1] == L'\n') i++;
            if (cur > cols) cols = cur;
            cur = 1;
            rows++;          /* 先按「换行后还有一行」计，收尾再看 */
            continue;
        }
    }

    /* 文件以换行结尾时不额外多算一行 */
    int lastNL = 0;
    for (int i = n - 1; i >= 0; i--)
    {
        if (t[i] == L'\r' || t[i] == L'\n' || t[i] == L' ' || t[i] == L'\t') { lastNL = 1; continue; }
        break;
    }
    if (lastNL && rows > 1) rows--;
    if (cur > cols) cols = cur;

    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    if (cols > QREF_MAXCOL) cols = QREF_MAXCOL;
    *outRows = rows;
    *outCols = cols;
}

/* 第二遍：填格 */
static void FillTable(QRef *s, const wchar_t *t, int n, wchar_t sep)
{
    wchar_t *cell = (wchar_t *)malloc(((size_t)n + 2) * sizeof(wchar_t));
    if (!cell) return;
    int cl = 0, r = 0, c = 0, inQ = 0;

    for (int i = 0; i <= n; i++)
    {
        wchar_t ch = (i < n) ? t[i] : L'\n';

        if (inQ)
        {
            if (ch == L'"')
            {
                if (i + 1 < n && t[i + 1] == L'"') { cell[cl++] = L'"'; i++; continue; }
                inQ = 0;
                continue;
            }
            cell[cl++] = ch;
            continue;
        }
        if (ch == L'"' && cl == 0) { inQ = 1; continue; }

        if (ch == sep || ch == L'\r' || ch == L'\n')
        {
            cell[cl] = 0;
            if (r < s->rows && c < s->cols) QRefSetCell(s, r, c, cell);
            cl = 0;
            if (ch == sep) { c++; continue; }
            c = 0;
            r++;
            if (ch == L'\r' && i + 1 < n && t[i + 1] == L'\n') i++;
            continue;
        }
        if (cl < n) cell[cl++] = ch;
    }

    free(cell);
}

/* ---------- 对外 ---------- */

int QCsvLoad(QRef *s, const QREF_PATH *path, wchar_t sep)
{
    int n = 0;
    unsigned char *b = Slurp(path, &n);
    if (!b)
    {
        /* 分不清"文件不存在"和"0 字节空表"：再开一次看长度 */
        FILE *f0 = Cfopen(path,
#ifdef _WIN32
                          L"rb"
#else
                          "rb"
#endif
        );
        if (!f0) return 0;
        fseek(f0, 0, SEEK_END);
        long sz0 = ftell(f0);
        fclose(f0);
        if (sz0 != 0) return 0;
        QRefReset(s, 1, 1);     /* 0 字节 csv/tsv 给一个 1x1 空格子，能直接打字 */
        return 1;
    }

    int wn = 0;
    wchar_t *w = ToWide(b, n, &wn);
    free(b);
    if (!w) return 0;

    /* 先量行列（引号感知），再按实际尺寸建表填格 */
    int estRows = 1, estCols = 1;
    MeasureTable(w, wn, sep, &estRows, &estCols);

    QRefReset(s, estRows, estCols);
    for (int i = 0; i < estCols; i++) s->cw[i] = QREF_DEFCOLW;   /* 统一列宽，不沿用旧表 */
    FillTable(s, w, wn, sep);

    free(w);
    s->cr = s->cc = s->ce = 0;
    s->dirty = 0;
    return 1;
}

int QCsvSave(const QRef *s, const QREF_PATH *path, wchar_t sep, int bom)
{
    FILE *f = Cfopen(path,
#ifdef _WIN32
                     L"wb"
#else
                     "wb"
#endif
    );
    if (!f) return 0;

    if (bom) { fputc(0xEF, f); fputc(0xBB, f); fputc(0xBF, f); }

    int ok = 1;
    for (int r = 0; r < s->rows && ok; r++)
    {
        for (int c = 0; c < s->cols; c++)
        {
            const wchar_t *t = QRefCell(s, r, c);
            int len = QRefCellLen(s, r, c);

            int needQ = 0;
            for (int i = 0; i < len; i++)
            {
                wchar_t ch = t[i];
                if (ch == sep || ch == L'"' || ch == L'\r' || ch == L'\n') { needQ = 1; break; }
            }

            char nb[8];
            if (c) { nb[0] = (char)sep; fwrite(nb, 1, 1, f); }

            if (needQ) fwrite("\"", 1, 1, f);
            for (int i = 0; i < len; i++)
            {
                wchar_t ch = t[i];
                char u8[8];
                int un = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, u8, sizeof(u8), NULL, NULL);
                if (un <= 0) continue;
                if (ch == L'"') fwrite("\"\"", 1, 2, f);
                else if (un > 0) fwrite(u8, 1, (size_t)un, f);
            }
            if (needQ) fwrite("\"", 1, 1, f);
        }
        fwrite("\r\n", 1, 2, f);
    }

    if (fflush(f) != 0) ok = 0;
    fclose(f);
    return ok;
}

/* 按扩展名给默认分隔符：.tsv / .txt 用制表符，其余逗号 */
#ifdef _WIN32
wchar_t QCsvSepFor(const wchar_t *path)
{
    const wchar_t *dot = NULL;
    for (const wchar_t *p = path; *p; p++) if (*p == L'.') dot = p;
    if (!dot) return L',';
    if ((dot[1] == L't' || dot[1] == L'T') && (dot[2] == L's' || dot[2] == L'S')) return L'\t';
    if ((dot[1] == L't' || dot[1] == L'T') && (dot[2] == L'x' || dot[2] == L'X')) return L'\t';
    return L',';
}
#else
wchar_t QCsvSepFor(const char *path)
{
    const char *dot = NULL;
    for (const char *p = path; *p; p++) if (*p == '.') dot = p;
    if (!dot) return L',';
    if ((dot[1] == 't' || dot[1] == 'T') && (dot[2] == 's' || dot[2] == 'S')) return L'\t';
    if ((dot[1] == 't' || dot[1] == 'T') && (dot[2] == 'x' || dot[2] == 'X')) return L'\t';
    return L',';
}
#endif
