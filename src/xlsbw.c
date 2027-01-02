/*
 * xlsbw.c — Excel 二进制工作簿（.xlsb / BIFF12）写入器（纯 C，零第三方库）。
 *
 * 包结构（zip）：
 *   [Content_Types].xml
 *   _rels/.rels
 *   xl/workbook.bin              BrtBeginBook / BrtBeginBundleShs / BrtBundleSh… / BrtEndBook
 *   xl/_rels/workbook.bin.rels   rId → 各 sheet / sharedStrings / styles
 *   xl/sharedStrings.bin         BrtBeginSst / BrtSSTItem… / BrtEndSst
 *   xl/styles.bin                最小样式表（Excel 缺它就打不开）
 *   xl/worksheets/sheetN.bin     BrtBeginSheet / BrtWsDim / BrtRowHdr / 单元格… / BrtEndSheet
 *
 * BIFF12 记录头是变长的（与 BIFF8 固定 4 字节完全不同）：
 *   type：1 字节；最高位为 1 再读 1 字节 → type = (b0 & 0x7F) | (b1 << 7)
 *   len ：1–4 字节，每字节低 7 位有效，最高位为 1 表示后面还有
 * 写侧必须用最短编码，Excel 按最短编码反读。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "xlsbw.h"
#include "oozip.h"
#include "qref.h"

#ifdef _WIN32
#include <windows.h>
#endif

/* ---- 字节缓冲 ---- */
typedef struct {
    unsigned char *p;
    int n, cap;
} B;

static void BNeed(B *b, int k)
{
    if (b->n + k <= b->cap) return;
    int nc = b->cap ? b->cap * 2 : 4096;
    while (nc < b->n + k) nc *= 2;
    unsigned char *np = (unsigned char *)realloc(b->p, (size_t)nc);
    if (!np) return;
    b->p = np;
    b->cap = nc;
}
static void B8(B *b, unsigned v) { BNeed(b, 1); if (b->n < b->cap) b->p[b->n++] = (unsigned char)v; }
static void B16(B *b, unsigned v)
{
    BNeed(b, 2);
    if (b->n + 1 < b->cap) { b->p[b->n++] = (unsigned char)v; b->p[b->n++] = (unsigned char)(v >> 8); }
}
static void B32(B *b, unsigned v)
{
    BNeed(b, 4);
    if (b->n + 3 < b->cap)
    {
        b->p[b->n++] = (unsigned char)v; b->p[b->n++] = (unsigned char)(v >> 8);
        b->p[b->n++] = (unsigned char)(v >> 16); b->p[b->n++] = (unsigned char)(v >> 24);
    }
}
static void BMem(B *b, const void *d, int n)
{
    if (n <= 0) return;
    BNeed(b, n);
    if (b->n + n <= b->cap) { memcpy(b->p + b->n, d, (size_t)n); b->n += n; }
}
static void BF8(B *b, double d) { unsigned char t[8]; memcpy(t, &d, 8); BMem(b, t, 8); }

static void BrtHdr(B *b, unsigned type, int len)
{
    if (type < 0x80) B8(b, type);
    else { B8(b, (type & 0x7F) | 0x80); B8(b, (type >> 7) & 0x7F); }
    unsigned L = (unsigned)len;
    do
    {
        unsigned c = L & 0x7F;
        L >>= 7;
        if (L) c |= 0x80;
        B8(b, c);
    } while (L);
}
static void BrtEmpty(B *b, unsigned type) { BrtHdr(b, type, 0); }
static void BrtRec(B *b, unsigned type, B *pay)
{
    if (!pay || pay->n == 0) { BrtHdr(b, type, 0); return; }
    BrtHdr(b, type, pay->n);
    BMem(b, pay->p, pay->n);
}
/* XLWideString：cch(4) + UTF-16LE */
static void WStr(B *b, const wchar_t *s, int cch)
{
    if (cch < 0) cch = (int)wcslen(s);
    B32(b, (unsigned)cch);
    for (int i = 0; i < cch; i++)
    {
        unsigned u = (unsigned)s[i];
        B16(b, u > 0xFFFF ? 0x3F : u);
    }
}

/* ---- 记录号 ---- */
#define BR_ROW_HDR        0
#define BR_COL_INFO       60   /* 4.8：列宽 */
#define BR_CELL_REAL      5
#define BR_CELL_ISST      7
#define BR_SST_ITEM       19
#define BR_BEGIN_SHEET    129
#define BR_END_SHEET      130
#define BR_BEGIN_BOOK     131
#define BR_END_BOOK       132
#define BR_BEGIN_BUNDLESHS 143
#define BR_END_BUNDLESHS  144
#define BR_BEGIN_SHEETDATA 145
#define BR_END_SHEETDATA  146
#define BR_WS_DIM         148
#define BR_BUNDLE_SH      156
#define BR_BEGIN_SST      159
#define BR_END_SST        160
#define BR_BEGIN_STYLESHEET 278
#define BR_END_STYLESHEET 279
#define BR_FONT           43
#define BR_FILL           44
#define BR_BORDER         45
#define BR_XF             47
#define BR_FMT            46
#define BR_BEGIN_FMTS     615
#define BR_END_FMTS       616
#define BR_BEGIN_FONTS    611
#define BR_END_FONTS      612
#define BR_BEGIN_FILLS    603
#define BR_END_FILLS      604
#define BR_BEGIN_BORDERS  613
#define BR_END_BORDERS    614
#define BR_BEGIN_CELLXFS  617
#define BR_END_CELLXFS    618
#define BR_BEGIN_STYLEXFS 626
#define BR_END_STYLEXFS   627

/* ---- SST ---- */
typedef struct {
    wchar_t **s;
    int *len;
    int n, cap;
} Sst;

static int SstAdd(Sst *s, const wchar_t *t, int len)
{
    for (int i = 0; i < s->n; i++)
        if (s->len[i] == len && wmemcmp(s->s[i], t, (size_t)len) == 0) return i;
    if (s->n == s->cap)
    {
        int nc = s->cap ? s->cap * 2 : 64;
        wchar_t **ns = (wchar_t **)realloc(s->s, sizeof(wchar_t *) * (size_t)nc);
        int *nl = (int *)realloc(s->len, sizeof(int) * (size_t)nc);
        if (!ns || !nl) { if (ns) s->s = ns; if (nl) s->len = nl; return 0; }
        s->s = ns; s->len = nl; s->cap = nc;
    }
    s->s[s->n] = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(len + 1));
    if (!s->s[s->n]) return 0;
    wmemcpy(s->s[s->n], t, (size_t)len);
    s->s[s->n][len] = 0;
    s->len[s->n] = len;
    return s->n++;
}

static int AsNum(const wchar_t *t, int len, double *out)
{
    if (!t || len <= 0 || len > 30) return 0;
    wchar_t buf[40];
    wmemcpy(buf, t, (size_t)len);
    buf[len] = 0;
    int a = 0, b = len - 1;
    while (a <= b && (buf[a] == L' ' || buf[a] == L'\t')) a++;
    while (b >= a && (buf[b] == L' ' || buf[b] == L'\t')) b--;
    if (a > b) return 0;
    int dot = 0, dig = 0;
    for (int i = a; i <= b; i++)
    {
        wchar_t c = buf[i];
        if (c >= L'0' && c <= L'9') { dig++; continue; }
        if (c == L'.' && !dot) { dot = 1; continue; }
        if ((c == L'-' || c == L'+') && i == a) continue;
        if ((c == L'e' || c == L'E') && i > a) continue;
        return 0;
    }
    if (!dig) return 0;
    char mb[48];
    int k = 0;
    for (int i = a; i <= b && k < 46; i++) mb[k++] = (char)buf[i];
    mb[k] = 0;
    char *end = NULL;
    double v = strtod(mb, &end);
    if (!end || *end) return 0;
    *out = v;
    return 1;
}

static int ToU8(XLSBW_PATH path, char *out, int cap)
{
#ifdef _WIN32
    return WideCharToMultiByte(CP_UTF8, 0, path, -1, out, cap, NULL, NULL) > 0;
#else
    if (!path || !out || cap < 2) return 0;
    snprintf(out, (size_t)cap, "%s", path);
    return 1;
#endif
}

/* ---- 最小样式表 ---- */
/* XF = ixfeParent(2) + ifmt(2) + 位域。ifmt 用内建号，不必再写 numFmts。 */
static void BuildXf(B *x, unsigned ifmt)
{
    B16(x, 0);
    B16(x, ifmt);
    B16(x, 0x0001);
    B32(x, 0);
    B32(x, 0);
}

/* 4.6：模型格式号 → 内建 ifmt（与 xlsx/ods 的取号一一对应） */
static const unsigned kXfFmt[6] = { 0, 2, 4, 10, 7, 1 };

static void BuildStyles(B *st, int hasFmt)
{
    BrtEmpty(st, BR_BEGIN_STYLESHEET);

    BrtEmpty(st, BR_BEGIN_FONTS);
    {
        B p;
        memset(&p, 0, sizeof(p));
        B16(&p, 0x0074);        /* 字号 10 磅（20 twips） */
        B16(&p, 0x0000);        /* 字符集/装饰位 */
        B16(&p, 400);           /* 字重 */
        B16(&p, 0);
        B16(&p, 0);
        B8(&p, 0);
        B8(&p, 0x86);           /* GB2312 */
        B8(&p, 0);
        {
            static const wchar_t nm[] = { 0x5B8B, 0x4F53, 0 };   /* 宋体 */
            B8(&p, 2);          /* 名字长度 */
            B16(&p, (unsigned)nm[0]);
            B16(&p, (unsigned)nm[1]);
        }
        BrtRec(st, BR_FONT, &p);
        free(p.p);
    }
    BrtEmpty(st, BR_END_FONTS);

    BrtEmpty(st, BR_BEGIN_FILLS);
    {
        B p;
        memset(&p, 0, sizeof(p));
        B16(&p, 0);
        B16(&p, 0x0041);        /* pattern none + fBuiltIn */
        B16(&p, 0);
        B16(&p, 0);
        BrtRec(st, BR_FILL, &p);
        free(p.p);
    }
    {
        B p;
        memset(&p, 0, sizeof(p));
        B16(&p, 0);
        B16(&p, 0x0041);
        B16(&p, 0);
        B16(&p, 0);
        BrtRec(st, BR_FILL, &p);
        free(p.p);
    }
    BrtEmpty(st, BR_END_FILLS);

    BrtEmpty(st, BR_BEGIN_BORDERS);
    {
        B p;
        memset(&p, 0, sizeof(p));
        B8(&p, 0);              /* 四边线型，全 0 = 无线 */
        B8(&p, 0);
        B8(&p, 0);
        B8(&p, 0);
        B8(&p, 0);
        B8(&p, 0);
        B32(&p, 0);
        BrtRec(st, BR_BORDER, &p);
        free(p.p);
    }
    BrtEmpty(st, BR_END_BORDERS);

    BrtEmpty(st, BR_BEGIN_STYLEXFS);
    {
        B x;
        memset(&x, 0, sizeof(x));
        BuildXf(&x, 0);
        BrtRec(st, BR_XF, &x);
        free(x.p);
    }
    BrtEmpty(st, BR_END_STYLEXFS);

    /* 4.6：cellXfs 下标 = 模型格式号，格子只需写 iStyleRef */
    BrtEmpty(st, BR_BEGIN_CELLXFS);
    {
        int n = hasFmt ? 6 : 1;
        for (int i = 0; i < n; i++)
        {
            B x;
            memset(&x, 0, sizeof(x));
            BuildXf(&x, kXfFmt[i]);
            BrtRec(st, BR_XF, &x);
            free(x.p);
        }
    }
    BrtEmpty(st, BR_END_CELLXFS);

    BrtEmpty(st, BR_END_STYLESHEET);
}

int XlsbWrite(QRef *s, XLSBW_PATH path)
{
    if (!s) return 0;

    int nsheet = s->nslots > 0 ? s->nslots : 1;
    if (nsheet > QREF_MAXSHEET) nsheet = QREF_MAXSHEET;
    int ret0 = s->cur;
    int ok = 0;

    typedef struct { int kind; double num; int sst; int fmt; } CI;
    CI **ci = (CI **)calloc((size_t)nsheet, sizeof(CI *));
    int *rows = (int *)calloc((size_t)nsheet, sizeof(int));
    int *cols = (int *)calloc((size_t)nsheet, sizeof(int));
    wchar_t (*names)[32] = (wchar_t (*)[32])calloc((size_t)nsheet, sizeof(wchar_t[32]));
    QRefMerge **mg = (QRefMerge **)calloc((size_t)nsheet, sizeof(QRefMerge *));
    int (*cw)[QREF_MAXCOL] = (int (*)[QREF_MAXCOL])calloc((size_t)nsheet, sizeof(int[QREF_MAXCOL]));
    int *nmg = (int *)calloc((size_t)nsheet, sizeof(int));
    Sst sst;
    memset(&sst, 0, sizeof(sst));
    B wb, ss, sty;
    memset(&wb, 0, sizeof(wb));
    memset(&ss, 0, sizeof(ss));
    memset(&sty, 0, sizeof(sty));

    if (!ci || !rows || !cols || !names || !mg || !nmg || !cw) goto out;

    for (int i = 0; i < nsheet; i++)
    {
        QRefSheetSelect(s, i);
        rows[i] = s->rows > 0 ? s->rows : 1;
        cols[i] = s->cols > 0 ? s->cols : 1;
        ci[i] = (CI *)calloc((size_t)(rows[i] * cols[i]), sizeof(CI));
        mg[i] = (QRefMerge *)calloc((size_t)(s->nmg > 0 ? s->nmg : 1), sizeof(QRefMerge));
        if (!ci[i] || !mg[i]) goto out;
        nmg[i] = s->nmg;
        if (s->nmg > 0) memcpy(mg[i], s->mg, sizeof(QRefMerge) * (size_t)s->nmg);
        for (int k = 0; k < QREF_MAXCOL; k++) cw[i][k] = s->cw[k];   /* 4.8：这一表的列宽 */
        if (s->slots && i < s->nslots && s->slots[i].name[0]) wcsncpy(names[i], s->slots[i].name, 31);
        else swprintf(names[i], 32, L"Sheet%d", i + 1);

        for (int r = 0; r < rows[i]; r++)
        {
            for (int c = 0; c < cols[i] && c < QREF_MAXCOL; c++)
            {
                QRefCellT *t = &s->c[r * s->cols + c];
                CI *o = &ci[i][r * cols[i] + c];
                if (!t->t || t->len <= 0) { o->kind = 0; o->fmt = 0; continue; }
                o->fmt = QRefCellFmt(s, r, c);   /* 4.6：格式跟着格子走 */
                double v;
                if (AsNum(t->t, t->len, &v)) { o->kind = 1; o->num = v; }
                else { o->kind = 2; o->sst = SstAdd(&sst, t->t, t->len); }
            }
        }
    }
    QRefSheetSelect(s, ret0 >= 0 && ret0 < nsheet ? ret0 : 0);

    /* workbook.bin */
    BrtEmpty(&wb, BR_BEGIN_BOOK);
    BrtEmpty(&wb, BR_BEGIN_BUNDLESHS);
    for (int i = 0; i < nsheet; i++)
    {
        B p;
        memset(&p, 0, sizeof(p));
        B32(&p, 0);                     /* hsState = 可见 */
        B32(&p, (unsigned)(i + 1));     /* iTabID */
        {
            wchar_t rid[16];
            swprintf(rid, 16, L"rId%d", i + 1);
            WStr(&p, rid, -1);
        }
        WStr(&p, names[i], -1);
        BrtRec(&wb, BR_BUNDLE_SH, &p);
        free(p.p);
    }
    BrtEmpty(&wb, BR_END_BUNDLESHS);
    BrtEmpty(&wb, BR_END_BOOK);

    /* sharedStrings.bin */
    {
        B hdr;
        memset(&hdr, 0, sizeof(hdr));
        B32(&hdr, (unsigned)sst.n);
        B32(&hdr, (unsigned)sst.n);
        BrtHdr(&ss, BR_BEGIN_SST, hdr.n);
        BMem(&ss, hdr.p, hdr.n);
        free(hdr.p);
    }
    for (int i = 0; i < sst.n; i++)
    {
        B p;
        memset(&p, 0, sizeof(p));
        B8(&p, 0);                      /* 无富文本 */
        WStr(&p, sst.s[i], sst.len[i]);
        BrtRec(&ss, BR_SST_ITEM, &p);
        free(p.p);
    }
    BrtEmpty(&ss, BR_END_SST);

    {
        int hasFmt = 0;
        for (int i = 0; i < nsheet && !hasFmt; i++)
            for (int r = 0; r < rows[i] && !hasFmt; r++)
                for (int c = 0; c < cols[i] && c < QREF_MAXCOL; c++)
                    if (ci[i][r * cols[i] + c].fmt) { hasFmt = 1; break; }
        BuildStyles(&sty, hasFmt);
    }

    /* zip 组装 */
    OOZip z;
    memset(&z, 0, sizeof(z));

    static const char ct[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"bin\" ContentType=\"application/vnd.ms-excel.sheet.binary.macroEnabled.main\"/>"
        "<Override PartName=\"/xl/workbook.bin\" ContentType=\"application/vnd.ms-excel.sheet.binary.macroEnabled.main\"/>"
        "<Override PartName=\"/xl/sharedStrings.bin\" ContentType=\"application/vnd.ms-excel.sharedStrings\"/>"
        "<Override PartName=\"/xl/styles.bin\" ContentType=\"application/vnd.ms-excel.styles\"/>"
        "</Types>";
    static const char rels[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.bin\"/>"
        "</Relationships>";

    char wbrels[8192];
    int k = snprintf(wbrels, sizeof(wbrels),
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
    for (int i = 0; i < nsheet; i++)
        k += snprintf(wbrels + k, sizeof(wbrels) - (size_t)k,
            "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet%d.bin\"/>",
            i + 1, i + 1);
    k += snprintf(wbrels + k, sizeof(wbrels) - (size_t)k,
        "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings\" Target=\"sharedStrings.bin\"/>",
        nsheet + 1);
    k += snprintf(wbrels + k, sizeof(wbrels) - (size_t)k,
        "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.bin\"/>",
        nsheet + 2);
    snprintf(wbrels + k, sizeof(wbrels) - (size_t)k, "</Relationships>");

    OOZipSet(&z, "[Content_Types].xml", ct, (int)sizeof(ct) - 1);
    OOZipSet(&z, "_rels/.rels", rels, (int)sizeof(rels) - 1);
    OOZipSet(&z, "xl/_rels/workbook.bin.rels", wbrels, (int)strlen(wbrels));
    OOZipSet(&z, "xl/workbook.bin", wb.p, wb.n);
    OOZipSet(&z, "xl/sharedStrings.bin", ss.p, ss.n);
    OOZipSet(&z, "xl/styles.bin", sty.p, sty.n);

    for (int i = 0; i < nsheet; i++)
    {
        B sh;
        memset(&sh, 0, sizeof(sh));
        BrtEmpty(&sh, BR_BEGIN_SHEET);
        {
            B d;
            memset(&d, 0, sizeof(d));
            B32(&d, 0);
            B32(&d, (unsigned)(rows[i] - 1));
            B32(&d, 0);
            B32(&d, (unsigned)(cols[i] - 1));
            BrtRec(&sh, BR_WS_DIM, &d);
            free(d.p);
        }
        /* 4.8：列宽（BrtColInfo 18 字节；coldx 是 1/256 字符，ixfe 15 = 默认样式，flags 0） */
        for (int c = 0; c < cols[i] && c < QREF_MAXCOL; c++)
        {
            int px = cw[i][c] > 0 ? cw[i][c] : QREF_DEFCOLW;
            int coldx = ((px - 5) * 256 + 3) / 7;
            if (coldx < 700) coldx = 700;
            if (coldx > 14000) coldx = 14000;
            B p;
            memset(&p, 0, sizeof(p));
            B32(&p, (unsigned)c);
            B32(&p, (unsigned)c);
            B32(&p, (unsigned)coldx);
            B32(&p, 15);
            B16(&p, 0x0002);        /* flags：fUserSet = 1，不置这一位读侧会当默认宽 */
            BrtRec(&sh, BR_COL_INFO, &p);
            free(p.p);
        }
        BrtEmpty(&sh, BR_BEGIN_SHEETDATA);
        for (int r = 0; r < rows[i]; r++)
        {
            int any = 0;
            for (int c = 0; c < cols[i] && c < QREF_MAXCOL; c++)
                if (ci[i][r * cols[i] + c].kind) { any = 1; break; }
            if (!any) continue;
            {
                B p;
                memset(&p, 0, sizeof(p));
                B32(&p, (unsigned)r);      /* 行号只出现在 BrtRowHdr */
                B32(&p, 0);
                B16(&p, 300);
                B16(&p, 0);
                B8(&p, 0);
                B8(&p, 0);
                B8(&p, 0);
                B32(&p, 0);
                BrtRec(&sh, BR_ROW_HDR, &p);
                free(p.p);
            }
            for (int c = 0; c < cols[i] && c < QREF_MAXCOL; c++)
            {
                CI *o = &ci[i][r * cols[i] + c];
                if (!o->kind) continue;
                B p;
                memset(&p, 0, sizeof(p));
                B32(&p, (unsigned)c);      /* 单元格 = 列 + 样式 + 值，没有行号 */
                B16(&p, (unsigned)(o->fmt < 0 ? 0 : (o->fmt > 5 ? 0 : o->fmt)));   /* iStyleRef */
                B16(&p, 0);
                if (o->kind == 1)
                {
                    BF8(&p, o->num);
                    BrtRec(&sh, BR_CELL_REAL, &p);
                }
                else
                {
                    B32(&p, (unsigned)o->sst);
                    BrtRec(&sh, BR_CELL_ISST, &p);
                }
                free(p.p);
            }
        }
        BrtEmpty(&sh, BR_END_SHEETDATA);
        BrtEmpty(&sh, BR_END_SHEET);

        {
            char part[64];
            snprintf(part, sizeof(part), "xl/worksheets/sheet%d.bin", i + 1);
            OOZipSet(&z, part, sh.p, sh.n);
        }
        free(sh.p);
    }

    {
        char p8[2048];
        if (ToU8(path, p8, (int)sizeof(p8))) ok = OOZipWrite(&z, p8);
    }
    OOZipFree(&z);

out:
    free(wb.p);
    free(ss.p);
    free(sty.p);
    for (int i = 0; i < sst.n; i++) free(sst.s[i]);
    free(sst.s);
    free(sst.len);
    if (ci) for (int i = 0; i < nsheet; i++) { free(ci[i]); if (mg) free(mg[i]); }
    free(ci); free(rows); free(cols); free(names); free(mg); free(nmg); free(cw);
    return ok;
}
