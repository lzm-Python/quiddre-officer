/*
 * xlsb.c — Excel 二进制工作簿（.xlsb / BIFF12）只读。
 *
 * 三步：解 zip → 读 workbook.bin 拿工作表清单 → 读 sharedStrings.bin 与各 sheetN.bin 填格子。
 *
 * BIFF12 记录头（与 BIFF8 完全不同，这里最容易栽）：
 *   type = 变长整数，1–2 字节：先读 1 字节，若最高位为 1 再读第二字节
 *          type = (b0 & 0x7F) | ((b1 & 0x7F) << 7)
 *   len  = 变长整数，1–4 字节：每字节低 7 位有效，最高位为 1 表示后面还有
 * 注意实际文件里 len 用的是「最短编码」，不是固定 4 字节；
 * 按固定 4 字节读会把整张表读成一条记录，1.4 第一版就栽在这。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xlsb.h"
#include "oozip.h"

#define XLSB_MAXROWS 65536
#define XLSB_MAXCOLS QREF_MAXCOL
#define XLSB_MAXSHEET QREF_MAXSHEET

/* ---- BIFF12 记录号 ---- */
#define BR_ROW_HDR      0
#define BR_CELL_BLANK   1
#define BR_CELL_RK      2
#define BR_CELL_ERR     3
#define BR_CELL_BOOL    4
#define BR_CELL_REAL    5
#define BR_CELL_ST      6
#define BR_CELL_ISST    7
#define BR_FMLA_STR     8
#define BR_FMLA_NUM     9
#define BR_FMLA_BOOL    10
#define BR_FMLA_ERR     11
#define BR_SST_ITEM     19
#define BR_COL_INFO     60
#define BR_BEGIN_SHEET  129
#define BR_WS_DIM       148
#define BR_BUNDLE_SH    156
#define BR_BEGIN_SST    159
#define BR_MERGE_CELL   176
#define BR_FMT          46
#define BR_XF           47
#define BR_BEGIN_FMTS   615
#define BR_END_FMTS     616
#define BR_BEGIN_CELLXFS 617
#define BR_END_CELLXFS  618

static unsigned Rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned Rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

/* BIFF 的 RK：bit1 = 整数，否则高 32 位拼成 double；bit0 = 值除以 100 */
static double RkValue(unsigned rk)
{
    double v;
    if (rk & 2)
    {
        int iv = (int)rk >> 2;
        v = (double)iv;
    }
    else
    {
        unsigned long long bits = (unsigned long long)(rk & 0xFFFFFFFCu) << 32;
        memcpy(&v, &bits, 8);
    }
    if (rk & 1) v /= 100.0;
    return v;
}

/* ---- 记录游标 ---- */
typedef struct {
    const unsigned char *b;
    int len;
    int pos;
} Cur;

static int Next(Cur *c, int *type, const unsigned char **d, int *n)
{
    int i = c->pos;
    if (i >= c->len) return 0;
    int t = c->b[i++];
    if (t & 0x80)
    {
        if (i >= c->len) return 0;
        t = (t & 0x7F) | ((c->b[i++] & 0x7F) << 7);
    }
    unsigned nl = 0;
    int sh = 0;
    for (;;)
    {
        if (i >= c->len) return 0;
        unsigned x = c->b[i++];
        nl |= (x & 0x7F) << sh;
        sh += 7;
        if (!(x & 0x80)) break;
        if (sh > 28) return 0;
    }
    if ((long)i + (long)nl > (long)c->len) return 0;
    *type = t;
    *d = c->b + i;
    *n = (int)nl;
    c->pos = i + (int)nl;
    return 1;
}

/* UTF-16LE 串：off 处 4 字节 cch，随后 cch 个 UTF-16 单元。超出 payload 返回 NULL */
static wchar_t *StrAt(const unsigned char *p, int n, int off)
{
    if (off < 0 || off + 4 > n) return NULL;
    unsigned cch = Rd32(p + off);
    if (cch > 32767u) return NULL;
    if ((long)off + 4 + (long)cch * 2 > (long)n) return NULL;
    wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * ((size_t)cch + 1));
    if (!w) return NULL;
    int k = 0;
    for (unsigned i = 0; i < cch; i++)
    {
        unsigned u = Rd16(p + off + 4 + i * 2);
        /* 单元格里只有 BMP + 少量代理对；代理对在 4 字节 wchar_t 上合成码点 */
        if (u >= 0xD800 && u <= 0xDBFF && i + 1 < cch && sizeof(wchar_t) == 4)
        {
            unsigned lo = Rd16(p + off + 4 + (i + 1) * 2);
            if (lo >= 0xDC00 && lo <= 0xDFFF)
            {
                w[k++] = (wchar_t)(0x10000u + ((u - 0xD800u) << 10) + (lo - 0xDC00u));
                i++;
                continue;
            }
        }
        if (u == 0x0A || u == 0x0D) u = L' ';   /* 表格模型是单行格 */
        w[k++] = (wchar_t)u;
    }
    w[k] = 0;
    return w;
}

/* 在 buf 里找子串（Windows 没有 memmem） */
static const unsigned char *FindSub(const unsigned char *b, int n, const char *s)
{
    int sl = (int)strlen(s);
    if (sl <= 0 || n < sl) return NULL;
    for (int i = 0; i + sl <= n; i++)
        if (b[i] == (unsigned char)s[0] && memcmp(b + i, s, (size_t)sl) == 0)
            return b + i;
    return NULL;
}

int XlsbProbe(const unsigned char *buf, int len)
{
    if (!buf || len < 64) return 0;
    if (buf[0] != 'P' || buf[1] != 'K') return 0;
    /* 中央目录里有明文文件名，扫一遍就知道是不是 xlsb，不必解压 */
    if (FindSub(buf, len, "xl/workbook.bin")) return 1;
    if (FindSub(buf, len, "xl\\workbook.bin")) return 1;
    return 0;
}

/* ---- 工作表清单 ---- */
typedef struct {
    wchar_t name[64];
    wchar_t rel[32];
    char    file[80];   /* xl/worksheets/sheetN.bin */
    int     skip;       /* 1 = 图表页等非工作表 */
} Sh;

static int ParseBundleSh(const unsigned char *d, int n, Sh *sh)
{
    if (n < 8) return 0;
    int off = 8;   /* hsState(4) + iTabID(4) */
    if (off + 4 > n) return 0;
    unsigned cch = Rd32(d + off);
    off += 4;
    if (cch == 0xFFFFFFFFu) cch = 0;
    if (cch > 31u || (long)off + (long)cch * 2 > (long)n) return 0;
    int k = 0;
    for (unsigned i = 0; i < cch; i++) sh->rel[k++] = (wchar_t)Rd16(d + off + i * 2);
    sh->rel[k] = 0;
    off += (int)cch * 2;

    if (off + 4 > n) return 0;
    cch = Rd32(d + off);
    off += 4;
    if (cch > 63u || (long)off + (long)cch * 2 > (long)n) return 0;
    k = 0;
    for (unsigned i = 0; i < cch; i++) sh->name[k++] = (wchar_t)Rd16(d + off + i * 2);
    sh->name[k] = 0;
    return 1;
}

/* 从 workbook.bin.rels 里按 rId 找 Target，只保留文件名 */
static void FindTarget(const char *rels, int rl, const wchar_t *rid, char *out, int cap)
{
    char id[32];
    int k = 0;
    for (int i = 0; rid[i] && k < 31; i++) id[k++] = (char)rid[i];
    id[k] = 0;
    out[0] = 0;
    if (!id[0]) return;

    for (int i = 0; i + 3 < rl; i++)
    {
        if (memcmp(rels + i, "Id=\"", 4) != 0) continue;
        int j = i + 4;
        int e = j;
        while (e < rl && rels[e] != '"') e++;
        int l = e - j;
        if (l != k || l <= 0 || memcmp(rels + j, id, (size_t)l) != 0) continue;
        /* 同一条关系里往后找 Target=" */
        int q = i;
        while (q < rl && memcmp(rels + q, "<Relationship", 13) != 0 && q > 0)
        {
            if (q > 0 && rels[q - 1] == '>') break;
            q--;
            if (i - q > 4096) break;
        }
        int t = i;
        while (t < rl)
        {
            if (memcmp(rels + t, "Target=\"", 8) == 0) break;
            if (rels[t] == '>') break;
            t++;
        }
        if (t >= rl || memcmp(rels + t, "Target=\"", 8) != 0) return;
        t += 8;
        int e2 = t;
        while (e2 < rl && rels[e2] != '"') e2++;
        /* Target 原样留下：worksheets/ 开头的才是工作表，chartsheets/ 等一律跳过 */
        int bl = e2 - t;
        if (bl <= 0 || bl >= cap) return;
        memcpy(out, rels + t, (size_t)bl);
        out[bl] = 0;
        return;
    }
}

/* ---- 单元格扫描 ---- */
typedef struct {
    int maxR, maxC;
    int colw[XLSB_MAXCOLS + 1];   /* 1/256 字符 */
} Dim;

static int IsCellRec(int t)
{
    return t >= BR_CELL_RK && t <= BR_FMLA_ERR;
}

static void PutNum(QRef *s, int r, int c, double v)
{
    wchar_t buf[64];
    QCalcNumStr(v, buf, 64);
    QRefSetCell(s, r, c, buf);
}

/* ---- 4.6：样式表 styles.bin ----
 * 与 .xlsx 的 numFmts + cellXfs 一一对应：
 *   BrtBeginFmts…BrtFmt(ifmt + XLWideString)…BrtEndFmts
 *   BrtBeginCellXFs…BrtXF(ixfeParent + ifmt + 位域)…BrtEndCellXFs
 * 单元格的 iStyleRef 只索引 cellXfs 那一组，cellStyleXfs 里的 XF 与格子无关。
 */
typedef struct {
    int nf;              /* 自定义格式条数 */
    int fId[64];
    char fCode[64][64];
    int nxf;             /* cellXfs 条数 */
    int xfFmt[512];      /* xf 下标 → ifmt */
} Stl;

static int FmtOfNfId2(int id)
{
    switch (id)
    {
    case 1: return 5;
    case 2: return 1;
    case 4: return 2;
    case 7: return 4;
    case 10: return 3;
    default: return 0;
    }
}

/* 与 ooxlsx 的 CodeFmt 同口径：货币 > 百分比 > 千分位 > 小数 > 纯整数 */
static int CodeFmt2(const char *c, int n)
{
    int cur = 0, pct = 0, grp = 0, dec = 0, zero = 0, i;
    for (i = 0; i < n && c[i]; i++)
    {
        char ch = c[i];
        if (ch == '%') pct = 1;
        else if (ch == ',' && i + 1 < n && (c[i + 1] == '#' || c[i + 1] == '0')) grp = 1;
        else if (ch == '.' && i + 1 < n && (c[i + 1] == '0' || c[i + 1] == '#')) dec = 1;
        else if (ch == '0') zero = 1;
        else if (ch == '$' || ch == '\\' || (unsigned char)ch >= 0x80) cur = 1;
    }
    if (i == 0) return 0;
    if (cur) return 4;
    if (pct) return 3;
    if (grp) return 2;
    if (dec) return 1;
    if (zero) return 5;
    return 0;
}

static void LoadStl(const unsigned char *b, int len, Stl *st)
{
    memset(st, 0, sizeof(*st));
    Cur cu;
    cu.b = b;
    cu.len = len;
    cu.pos = 0;
    int t, n;
    const unsigned char *d;
    int inXf = 0;
    while (Next(&cu, &t, &d, &n))
    {
        if (t == BR_BEGIN_CELLXFS) { inXf = 1; st->nxf = 0; continue; }
        if (t == BR_END_CELLXFS) { inXf = 0; continue; }
        if (t == BR_FMT && n >= 6 && st->nf < 64)
        {
            int id = (int)Rd16(d);
            int cch = (int)Rd32(d + 2);                 /* XLWideString：cch(4) + UTF-16LE */
            if (cch < 0 || 6 + cch * 2 > n) continue;   /* 越界就不要这条 */
            int k = 0;
            for (int i = 0; i < cch && k < 63; i++)
            {
                unsigned u = Rd16(d + 6 + i * 2);
                /* 高位字节统一压成 0x81，CodeFmt2 认 >=0x80 为货币符号 */
                st->fCode[st->nf][k++] = (u < 0x80) ? (char)u : (char)0x81;
            }
            st->fCode[st->nf][k] = 0;
            st->fId[st->nf] = id;
            st->nf++;
            continue;
        }
        if (t == BR_XF && inXf && n >= 4 && st->nxf < 512)
        {
            st->xfFmt[st->nxf++] = (int)Rd16(d + 2);
            continue;
        }
    }
}

/* cellXfs 下标 → 模型格式号（0 常规 / 1 两位小数 / 2 千分位 / 3 百分比 / 4 货币 / 5 整数） */
static int StlFmt(const Stl *st, int sx)
{
    if (sx < 0 || sx >= st->nxf) return 0;
    int id = st->xfFmt[sx];
    for (int i = 0; i < st->nf; i++)
        if (st->fId[i] == id) return CodeFmt2(st->fCode[i], (int)strlen(st->fCode[i]));
    return FmtOfNfId2(id);
}

static void ScanSheet(const unsigned char *b, int len, Dim *dm)
{
    memset(dm, 0, sizeof(*dm));
    dm->maxR = -1;
    dm->maxC = -1;
    Cur cu;
    cu.b = b;
    cu.len = len;
    cu.pos = 0;
    int t, n;
    const unsigned char *d;
    int row = -1;
    while (Next(&cu, &t, &d, &n))
    {
        if (t == BR_ROW_HDR && n >= 4)
        {
            row = (int)Rd32(d);
            if (row > dm->maxR) dm->maxR = row;
        }
        else if (t == BR_COL_INFO && n >= 18)
        {
            int c0 = (int)Rd32(d);
            int c1 = (int)Rd32(d + 4);
            unsigned dx = Rd32(d + 8);
            for (int k = c0; k <= c1 && k <= XLSB_MAXCOLS; k++)
                if (k >= 0) dm->colw[k] = (int)dx;
        }
        else if (t == BR_MERGE_CELL && n >= 8)
        {
            int r2 = (int)Rd16(d + 2), c2 = (int)Rd16(d + 6);
            if (r2 > dm->maxR) dm->maxR = r2;
            if (c2 > dm->maxC) dm->maxC = c2;
        }
        else if (IsCellRec(t) && n >= 9)
        {
            int c = (int)Rd32(d);
            if (c > dm->maxC) dm->maxC = c;
            if (row > dm->maxR) dm->maxR = row;
        }
    }
}

static void FillSheet(QRef *s, const unsigned char *b, int len, wchar_t **sst, int nsst, const Stl *st)
{
    Cur cu;
    cu.b = b;
    cu.len = len;
    cu.pos = 0;
    int t, n;
    const unsigned char *d;
    int row = -1;
    while (Next(&cu, &t, &d, &n))
    {
        if (t == BR_ROW_HDR)
        {
            if (n >= 4) row = (int)Rd32(d);
            continue;
        }
        if (t == BR_MERGE_CELL && n >= 8)
        {
            QRefAddMerge(s, (int)Rd16(d), (int)Rd16(d + 4), (int)Rd16(d + 2), (int)Rd16(d + 6));
            continue;
        }
        if (!IsCellRec(t) || n < 9 || row < 0) continue;

        /* BIFF12 的 Cell 是 col + style + 值，行号来自上一条 BrtRowHdr */
        int c = (int)Rd32(d);
        int r = row;
        if (r < 0 || r >= XLSB_MAXROWS || c < 0 || c >= QREF_MAXCOL) continue;

        switch (t)
        {
        case BR_CELL_RK:
            PutNum(s, r, c, RkValue(Rd32(d + 8)));
            break;
        case BR_CELL_REAL:
        {
            if (n < 16) break;
            double v;
            memcpy(&v, d + 8, 8);
            PutNum(s, r, c, v);
            break;
        }
        case BR_CELL_ISST:
        {
            int ix = (int)Rd32(d + 8);
            if (ix >= 0 && ix < nsst && sst[ix]) QRefSetCell(s, r, c, sst[ix]);
            break;
        }
        case BR_CELL_BOOL:
            QRefSetCell(s, r, c, d[8] ? L"TRUE" : L"FALSE");
            break;
        case BR_CELL_ERR:
        {
            wchar_t w[16];
            swprintf(w, 16, L"#ERR%d", (int)d[8]);
            QRefSetCell(s, r, c, w);
            break;
        }
        case BR_CELL_ST:
        case BR_FMLA_STR:
        {
            wchar_t *w = StrAt(d, n, 8);
            if (w)
            {
                QRefSetCell(s, r, c, w);
                free(w);
            }
            break;
        }
        case BR_FMLA_NUM:
        {
            if (n < 16) break;
            double v;
            memcpy(&v, d + 8, 8);
            PutNum(s, r, c, v);
            break;
        }
        case BR_FMLA_BOOL:
            QRefSetCell(s, r, c, d[8] ? L"TRUE" : L"FALSE");
            break;
        case BR_FMLA_ERR:
        {
            wchar_t w[16];
            swprintf(w, 16, L"#ERR%d", (int)d[8]);
            QRefSetCell(s, r, c, w);
            break;
        }
        default:
            break;
        }

        /* 4.6：iStyleRef 在单元格头第 5–6 字节；格式必须落在写值之后 */
        {
            int mdl = StlFmt(st, (int)Rd16(d + 4));
            if (mdl > 0) QRefSetFmt(s, r, c, mdl);
        }
    }
}

/* ---- 共享字符串 ---- */
static wchar_t **LoadSst(const unsigned char *b, int len, int *out)
{
    *out = 0;
    wchar_t **v = NULL;
    int nv = 0, cap = 0;
    Cur cu;
    cu.b = b;
    cu.len = len;
    cu.pos = 0;
    int t, n;
    const unsigned char *d;
    while (Next(&cu, &t, &d, &n))
    {
        if (t != BR_SST_ITEM || n < 5) continue;
        /* BrtSSTItem: RichStr = flags(1) + cch(4) + UTF-16 */
        wchar_t *w = StrAt(d, n, 1);
        if (!w) continue;
        if (nv >= cap)
        {
            int nc = cap ? cap * 2 : 64;
            wchar_t **t2 = (wchar_t **)realloc(v, sizeof(wchar_t *) * (size_t)nc);
            if (!t2) { free(w); break; }
            v = t2;
            cap = nc;
        }
        v[nv++] = w;
    }
    *out = nv;
    return v;
}

int XlsbLoad(QRef *s, const unsigned char *buf, int len)
{
    if (!XlsbProbe(buf, len)) return 0;

    OOZip z;
    memset(&z, 0, sizeof(z));
    if (!OOZipReadMem(&z, buf, len)) return 0;

    int ok = 0;
    Sh sh[XLSB_MAXSHEET];
    int nsh = 0;
    memset(sh, 0, sizeof(sh));

    /* ---- workbook.bin：工作表清单 ---- */
    int wbl = 0;
    const char *wb = OOZipText(&z, "xl/workbook.bin", &wbl);
    if (!wb) { OOZipFree(&z); return 0; }
    {
        Cur cu;
        cu.b = (const unsigned char *)wb;
        cu.len = wbl;
        cu.pos = 0;
        int t, n;
        const unsigned char *d;
        while (Next(&cu, &t, &d, &n) && nsh < XLSB_MAXSHEET)
        {
            if (t != BR_BUNDLE_SH) continue;
            if (ParseBundleSh(d, n, &sh[nsh])) nsh++;
        }
    }
    if (nsh <= 0) { OOZipFree(&z); return 0; }

    /* ---- rels：rId → sheetN.bin ---- */
    {
        int rl = 0;
        const char *rels = OOZipText(&z, "xl/_rels/workbook.bin.rels", &rl);
        if (rels && rl > 0)
        {
            for (int i = 0; i < nsh; i++)
            {
                char tgt[80];
                FindTarget(rels, rl, sh[i].rel, tgt, sizeof(tgt));
                if (!tgt[0]) continue;
                if (strncmp(tgt, "worksheets/", 11) != 0)   /* chartsheets/ 等 */
                {
                    sh[i].skip = 1;
                    continue;
                }
                snprintf(sh[i].file, sizeof(sh[i].file), "xl/%s", tgt);
            }
        }
    }
    for (int i = 0; i < nsh; i++)
        if (!sh[i].file[0] && !sh[i].skip)
            snprintf(sh[i].file, sizeof(sh[i].file), "xl/worksheets/sheet%d.bin", i + 1);

    /* ---- 共享字符串 ---- */
    int nsst = 0;
    wchar_t **sst = NULL;
    {
        int sl = 0;
        const char *sb = OOZipText(&z, "xl/sharedStrings.bin", &sl);
        if (sb && sl > 0) sst = LoadSst((const unsigned char *)sb, sl, &nsst);
    }

    /* ---- 4.6：样式表 ---- */
    Stl st;
    memset(&st, 0, sizeof(st));
    {
        int tl = 0;
        const char *tb = OOZipText(&z, "xl/styles.bin", &tl);
        if (tb && tl > 0) LoadStl((const unsigned char *)tb, tl, &st);
    }

    /* ---- 逐表 ---- */
    QRefInit(s);
    int first = 1;
    for (int i = 0; i < nsh; i++)
    {
        if (sh[i].skip) continue;
        int sl = 0;
        const char *sb = OOZipText(&z, sh[i].file, &sl);
        if (!sb || sl <= 0) continue;   /* 图表页等没有 worksheet 流，跳过 */

        Dim dm;
        ScanSheet((const unsigned char *)sb, sl, &dm);

        int rows = dm.maxR + 1;
        int cols = dm.maxC + 1;
        if (rows < 8) rows = 8;
        if (cols < 4) cols = 4;
        if (cols > XLSB_MAXCOLS) cols = XLSB_MAXCOLS;
        if (rows > XLSB_MAXROWS) rows = XLSB_MAXROWS;

        if (first)
        {
            QRefReset(s, rows, cols);
            QRefSheetRename(s, 0, sh[i].name[0] ? sh[i].name : L"Sheet1");
            first = 0;
        }
        else
        {
            int idx = QRefSheetAdd(s, sh[i].name[0] ? sh[i].name : L"Sheet");
            if (idx < 0) continue;
            QRefSheetSelect(s, idx);
            QRefReset(s, rows, cols);
        }
        for (int k = 0; k < cols; k++)
        {
            if (dm.colw[k] > 0)
            {
                int px = (dm.colw[k] * 7 + 128) / 256 + 5;   /* 4.8：1/256 字符 → px，四舍五入，回写后宽度不漂 */
                if (px < 24) px = 24;
                if (px > 400) px = 400;
                s->cw[k] = px;
            }
        }
        FillSheet(s, (const unsigned char *)sb, sl, sst, nsst, &st);
        ok = 1;
    }
    if (ok) { QRefSheetSelect(s, 0); s->dirty = 0; }   /* 3.9：刚打开的文件不该顶着「未保存」 */

    if (sst)
    {
        for (int i = 0; i < nsst; i++) free(sst[i]);
        free(sst);
    }
    OOZipFree(&z);
    return ok;
}

/* ---- 直接从路径读（Windows 传宽字符路径，Linux 传 UTF-8 路径） ---- */
int XlsbLoadPath(QRef *s, XLSB_PATH path)
{
#ifdef _WIN32
    FILE *f = _wfopen(path, L"rb");
#else
    FILE *f = fopen(path, "rb");
#endif
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    long n = ftell(f);
    if (n <= 0) { fclose(f); return 0; }
    rewind(f);
    unsigned char *buf = (unsigned char *)malloc((size_t)n);
    if (!buf) { fclose(f); return 0; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    int ok = (got == (size_t)n) ? XlsbLoad(s, buf, (int)n) : 0;
    free(buf);
    return ok;
}