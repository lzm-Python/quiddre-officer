/*
 * xlsw.c — Excel 97-2003（.xls / BIFF8）写入器（纯 C，零第三方库）。
 *
 * 产出一个 OLE2 容器，里面一条 Workbook 流：
 *   全局子流：BOF(dt=5) CODEPAGE WINDOW1 DATEMODE FONT×n XF×n BOUNDSHEET×表数 SST(+CONTINUE) EOF
 *   工作表子流：BOF(dt=10) DIMENSIONS COLINFO 单元格… MERGEDCELLS EOF
 *
 * 三条硬规矩，错一条 Excel 就报「文件损坏」：
 *   1. 记录长度上限 8224，SST 必须在字符串边界处拆 CONTINUE（不重复 grbit）；
 *   2. BOUNDSHEET 的 lbPlyPos 是各表子流的绝对偏移，得先算总长再回填；
 *   3. 中文字符串必须走 UTF-16（grbit bit0 = 1），8 位压缩只能放 ASCII。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "xlsw.h"
#include "cfbw.h"
#include "xlspg.h"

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
static void B8(B *b, unsigned v)
{
    BNeed(b, 1);
    if (b->n < b->cap) b->p[b->n++] = (unsigned char)v;
}
static void B16(B *b, unsigned v)
{
    BNeed(b, 2);
    if (b->n + 1 < b->cap)
    {
        b->p[b->n++] = (unsigned char)v;
        b->p[b->n++] = (unsigned char)(v >> 8);
    }
}
static void B32(B *b, unsigned v)
{
    BNeed(b, 4);
    if (b->n + 3 < b->cap)
    {
        b->p[b->n++] = (unsigned char)v;
        b->p[b->n++] = (unsigned char)(v >> 8);
        b->p[b->n++] = (unsigned char)(v >> 16);
        b->p[b->n++] = (unsigned char)(v >> 24);
    }
}
static void BMem(B *b, const void *d, int n)
{
    if (n <= 0) return;
    BNeed(b, n);
    if (b->n + n <= b->cap) { memcpy(b->p + b->n, d, (size_t)n); b->n += n; }
}
static void BF8(B *b, double d)
{
    unsigned char t[8];
    memcpy(t, &d, 8);
    BMem(b, t, 8);
}
static int RecBegin(B *b, unsigned type)
{
    int at = b->n;
    B16(b, type);
    B16(b, 0);
    return at;
}
static void RecEnd(B *b, int at)
{
    unsigned len = (unsigned)(b->n - at - 4);
    if (at + 3 >= b->cap) return;
    b->p[at + 2] = (unsigned char)len;
    b->p[at + 3] = (unsigned char)(len >> 8);
}
static int RecLen(B *b, int at) { return b->n - at - 4; }

/* ---- 字体表 ---- */
#define MAXFONT 32
typedef struct {
    int size, bold, italic, under;
    B   rec;
} Font;
typedef struct {
    Font f[MAXFONT];
    int  nf;
} FontTab;

static int FontIdx(FontTab *t, int size, int bold, int italic, int under)
{
    for (int i = 0; i < t->nf; i++)
    {
        Font *k = &t->f[i];
        if (k->size == size && k->bold == bold && k->italic == italic && k->under == under)
            return i;
    }
    if (t->nf >= MAXFONT) return 0;
    Font *k = &t->f[t->nf];
    memset(k, 0, sizeof(*k));
    k->size = size; k->bold = bold; k->italic = italic; k->under = under;
    int at = RecBegin(&k->rec, 0x0031);
    B16(&k->rec, (unsigned)(size * 20));       /* dyHeight：磅 × 20 */
    B16(&k->rec, 0);                            /* grbit */
    B16(&k->rec, 0x7FFF);                       /* icv = 自动 */
    B16(&k->rec, bold ? 700 : 400);             /* bls */
    B16(&k->rec, italic ? 1 : 0);               /* sss：bit1 = 斜体 */
    B8(&k->rec, under ? 1 : 0);                 /* uls */
    B8(&k->rec, 0);                             /* bFamily */
    B8(&k->rec, 0x86);                          /* bCharSet = GB2312 */
    B8(&k->rec, 0);                             /* reserved */
    {
        static const wchar_t face[] = { 0x5B8B, 0x4F53, 0 };   /* 宋体 */
        B8(&k->rec, 2);
        B16(&k->rec, (unsigned)face[0]);
        B16(&k->rec, (unsigned)face[1]);
    }
    RecEnd(&k->rec, at);
    return t->nf++;
}

/* ---- XF 表：只按「数字格式」去重（模型里格子没有字体字段） ---- */
#define MAXXF 32
typedef struct {
    int ifmt[MAXXF];
    int n;
} XfTab;

static int XfIdx(XfTab *t, int ifmt)
{
    for (int i = 0; i < t->n; i++) if (t->ifmt[i] == ifmt) return i;
    if (t->n >= MAXXF) return 0;
    t->ifmt[t->n] = ifmt;
    return t->n++;
}

static void PutXf(B *g, int ifnt, int ifmt, int alc, int style)
{
    int at = RecBegin(g, 0x00E0);
    B16(g, (unsigned)ifnt);
    B16(g, (unsigned)ifmt);
    B16(g, (unsigned)(style ? 0x0005 : 0x0001));   /* fLocked (+fStyle) */
    B8(g, (unsigned)alc);
    B8(g, 0);
    B8(g, 0);
    B8(g, 0);
    B16(g, 0);
    B32(g, 0);
    B32(g, 0);
    RecEnd(g, at);
}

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
        s->s = ns;
        s->len = nl;
        s->cap = nc;
    }
    s->s[s->n] = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(len + 1));
    if (!s->s[s->n]) return 0;
    wmemcpy(s->s[s->n], t, (size_t)len);
    s->s[s->n][len] = 0;
    s->len[s->n] = len;
    return s->n++;
}

static void WriteSst(B *g, Sst *s)
{
    int at = RecBegin(g, 0x00FC);
    B32(g, (unsigned)s->n);
    B32(g, (unsigned)s->n);
    for (int i = 0; i < s->n; i++)
    {
        int len = s->len[i];
        int need = 3 + len * 2;
        if (RecLen(g, at) + need > 8208)
        {
            RecEnd(g, at);
            at = RecBegin(g, 0x003C);
            if (need > 8208) continue;
        }
        B16(g, (unsigned)len);
        B8(g, 1);                              /* UTF-16LE */
        for (int k = 0; k < len; k++)
        {
            unsigned u = (unsigned)s->s[i][k];
            B16(g, u > 0xFFFF ? 0x3F : u);
        }
    }
    RecEnd(g, at);
}

/* ---- 数字识别 ---- */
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
    char mbuf[48];
    int k = 0;
    for (int i = a; i <= b && k < 46; i++) mbuf[k++] = (char)buf[i];
    mbuf[k] = 0;
    char *end = NULL;
    double v = strtod(mbuf, &end);
    if (!end || *end) return 0;
    *out = v;
    return 1;
}

/* 模型数字格式 → BIFF8 内建格式号 */
static int FmtOf(unsigned char fmt)
{
    switch (fmt)
    {
    case 1: return 2;     /* 0.00 */
    case 2: return 4;     /* #,##0.00 */
    case 3: return 10;    /* 0.00% */
    case 4: return 7;     /* ¥#,##0.00 */
    case 5: return 1;     /* 0 */
    default: return 0;    /* 常规 */
    }
}

/* 每格的中间结果 */
typedef struct {
    int kind;      /* 0 空 1 数字 2 字符串 3 公式 */
    double num;    /* kind 1 是值，kind 3 是公式的缓存结果 */
    int sst;
    int ixfmt;     /* cell XF 下标 */
    unsigned char *ptg;   /* 3.0：kind==3 时的 RPN 记号 */
    int ptgn;
} CI;

/* 4.1：一条批注 = OBJ(0x5D) + TXO(0x1B6) + CONTINUE(0x3C) + NOTE(0x1C)
   OBJ 只是那个「批注形状」的占位（id 与 NOTE 的 idObj 对上）；
   正文在 TXO 声明字符数、紧跟的 CONTINUE 里，首字节 01 = UTF-16LE；
   NOTE 落格并带写批注的人（空作者不写空名字，交给读侧兜「未署名」）。 */
static void PutCmt(B *sh, const QRefCmt *c, int idObj)
{
    int at = RecBegin(sh, 0x005D);              /* OBJ */
    B16(sh, 0x0015);                            /* ftCmo */
    B16(sh, 0x0016);
    B16(sh, 0x0019);                            /* ot = 批注 */
    B16(sh, (unsigned)idObj);
    B16(sh, 0x4011);                            /* grbit */
    for (int i = 0; i < 12; i++) B8(sh, 0);     /* 未用 */
    B32(sh, 0);                                 /* 保留 */
    RecEnd(sh, at);

    const wchar_t *t = c->text ? c->text : L"";
    int cch = (int)wcslen(t);
    if (cch > 32767) cch = 32767;

    at = RecBegin(sh, 0x01B6);                  /* TXO */
    B16(sh, 0x0212);                            /* grbit */
    B16(sh, 0);                                 /* rot */
    for (int i = 0; i < 6; i++) B8(sh, 0);
    B16(sh, (unsigned)cch);                     /* offset 10：字符数 */
    B16(sh, 0);                                 /* cbRuns */
    B32(sh, 0);
    RecEnd(sh, at);

    if (cch > 0)
    {
        int pos = 0;
        do
        {
            int chunk = cch - pos;
            if (chunk > 3000) chunk = 3000;     /* 单条 CONTINUE 不超 8224 字节 */
            at = RecBegin(sh, 0x003C);          /* CONTINUE */
            B8(sh, 1);                          /* 01 = UTF-16LE */
            for (int i = 0; i < chunk; i++) B16(sh, (unsigned)t[pos + i]);
            RecEnd(sh, at);
            pos += chunk;
        } while (pos < cch);
    }

    int ac = 0;
    if (c->author) { ac = (int)wcslen(c->author); if (ac > 54) ac = 54; }

    at = RecBegin(sh, 0x001C);                  /* NOTE */
    B16(sh, (unsigned)c->r);
    B16(sh, (unsigned)c->c);
    B16(sh, 0x0002);                            /* grbit */
    B16(sh, (unsigned)idObj);
    B16(sh, (unsigned)ac);
    B8(sh, 1);                                  /* 01 = UTF-16LE */
    for (int i = 0; i < ac; i++) B16(sh, (unsigned)c->author[i]);
    RecEnd(sh, at);
}

int XlsWrite(QRef *s, XLSW_PATH path)
{
    if (!s) return 0;

    int nsheet = s->nslots > 0 ? s->nslots : 1;
    if (nsheet > QREF_MAXSHEET) nsheet = QREF_MAXSHEET;
    int ret0 = s->cur;

    wchar_t (*names)[32] = (wchar_t (*)[32])calloc((size_t)nsheet, sizeof(wchar_t[32]));
    int *rows = (int *)calloc((size_t)nsheet, sizeof(int));
    int *cols = (int *)calloc((size_t)nsheet, sizeof(int));
    CI  **ci  = (CI **)calloc((size_t)nsheet, sizeof(CI *));
    int *cw = (int *)calloc((size_t)nsheet * QREF_MAXCOL, sizeof(int));
    QRefMerge **mg = (QRefMerge **)calloc((size_t)nsheet, sizeof(QRefMerge *));
    int *nmg = (int *)calloc((size_t)nsheet, sizeof(int));
    /* 4.1：批注（OBJ + TXO + CONTINUE + NOTE）先按表抄一份，写子流时用 */
    QRefCmt **cm = (QRefCmt **)calloc((size_t)nsheet, sizeof(QRefCmt *));
    int *ncm = (int *)calloc((size_t)nsheet, sizeof(int));
    /* 4.2：冻结窗格（按表抄一份） */
    int *frzR = (int *)calloc((size_t)nsheet, sizeof(int));
    int *frzC = (int *)calloc((size_t)nsheet, sizeof(int));
    /* 4.3：行高（按表抄一份） */
    int **rh = (int **)calloc((size_t)nsheet, sizeof(int *));
    int ok = 0;

    if (!names || !rows || !cols || !ci || !cw || !mg || !nmg || !cm || !ncm || !frzR || !frzC || !rh) goto out;

    Sst sst;
    memset(&sst, 0, sizeof(sst));
    FontTab ft;
    memset(&ft, 0, sizeof(ft));
    XfTab xt;
    memset(&xt, 0, sizeof(xt));

    FontIdx(&ft, 10, 0, 0, 0);
    FontIdx(&ft, 10, 1, 0, 0);
    FontIdx(&ft, 10, 0, 1, 0);
    FontIdx(&ft, 10, 1, 1, 0);

    /* 抓快照 + 建 SST / XF */
    for (int i = 0; i < nsheet; i++)
    {
        QRefSheetSelect(s, i);
        rows[i] = s->rows;
        cols[i] = s->cols;
        if (rows[i] <= 0 || cols[i] <= 0) { rows[i] = cols[i] = 1; }
        ci[i] = (CI *)calloc((size_t)(rows[i] * cols[i]), sizeof(CI));

        mg[i] = (QRefMerge *)calloc((size_t)(s->nmg > 0 ? s->nmg : 1), sizeof(QRefMerge));
        if (!ci[i] || !mg[i]) goto out;
        nmg[i] = s->nmg;
        if (s->nmg > 0) memcpy(mg[i], s->mg, sizeof(QRefMerge) * (size_t)s->nmg);
        ncm[i] = s->ncmt;
        frzR[i] = s->frzR > 0 ? s->frzR : 0;
        frzC[i] = s->frzC > 0 ? s->frzC : 0;
        rh[i] = (int *)malloc((size_t)rows[i] * sizeof(int));
        if (!rh[i]) goto out;
        for (int r0 = 0; r0 < rows[i]; r0++)
            rh[i][r0] = (s->rh && r0 < s->rows) ? s->rh[r0] : QREF_ROWH;
        if (ncm[i] > 0 && s->cmts)
        {
            cm[i] = (QRefCmt *)malloc(sizeof(QRefCmt) * (size_t)ncm[i]);
            if (!cm[i]) { ncm[i] = 0; goto out; }
            memcpy(cm[i], s->cmts, sizeof(QRefCmt) * (size_t)ncm[i]);
        }
        for (int c = 0; c < QREF_MAXCOL; c++)
            cw[i * QREF_MAXCOL + c] = c < s->cols ? s->cw[c] : QREF_DEFCOLW;
        if (s->slots && i < s->nslots) wcsncpy(names[i], s->slots[i].name, 31);
        else wcsncpy(names[i], L"Sheet", 31);

        for (int r = 0; r < rows[i]; r++)
        {
            for (int c = 0; c < cols[i] && c < QREF_MAXCOL; c++)
            {
                QRefCellT *t = &s->c[r * s->cols + c];
                CI *o = &ci[i][r * cols[i] + c];
                if (!t->t || t->len <= 0) { o->kind = 0; continue; }
                if (t->t[0] == L'=')
                {
                    /* 3.0：公式 → FORMULA 记录（真公式 + 缓存结果） */
                    unsigned char pb[1024];
                    int pn = XlsPtg(t->t, pb, (int)sizeof(pb));
                    int kind = 0;
                    double v = QRefCellResult(s, r, c, &kind);
                    if (pn > 0 && kind == 0)
                    {
                        o->ptg = (unsigned char *)malloc((size_t)pn);
                        if (o->ptg)
                        {
                            memcpy(o->ptg, pb, (size_t)pn);
                            o->ptgn = pn;
                            o->kind = 3;
                            o->num = v;
                            o->ixfmt = XfIdx(&xt, FmtOf(t->fmt));
                            continue;
                        }
                    }
                    if (kind == 0)   /* 翻不动 ptg：至少把算好的数写对 */
                    {
                        o->kind = 1;
                        o->num = v;
                        o->ixfmt = XfIdx(&xt, FmtOf(t->fmt));
                        continue;
                    }
                    {
                        wchar_t db[256];
                        const wchar_t *d2 = QRefDisp(s, r, c, db, 256);
                        o->kind = 2;
                        o->sst = SstAdd(&sst, d2, (int)wcslen(d2));
                        o->ixfmt = XfIdx(&xt, FmtOf(t->fmt));
                        continue;
                    }
                }
                double v;
                if (AsNum(t->t, t->len, &v)) { o->kind = 1; o->num = v; }
                else { o->kind = 2; o->sst = SstAdd(&sst, t->t, t->len); }
                o->ixfmt = XfIdx(&xt, FmtOf(t->fmt));
            }
        }
    }
    QRefSheetSelect(s, ret0 >= 0 && ret0 < nsheet ? ret0 : 0);

    /* ---- 全局子流 ---- */
    B g;
    memset(&g, 0, sizeof(g));
    {
        int at = RecBegin(&g, 0x0809);
        B16(&g, 0x0600);
        B16(&g, 0x0005);
        B16(&g, 0x0DBB);
        B16(&g, 0x07CC);
        B32(&g, 0);
        B32(&g, 0);
        RecEnd(&g, at);
    }
    {
        int at = RecBegin(&g, 0x0042);
        B16(&g, 1200);
        RecEnd(&g, at);
    }
    {
        int at = RecBegin(&g, 0x003D);
        B16(&g, 0); B16(&g, 0);
        B16(&g, 0x3FCF); B16(&g, 0x2A4E);
        B16(&g, 0);
        B16(&g, 0); B16(&g, 0);
        B16(&g, 1);
        B16(&g, 600);
        RecEnd(&g, at);
    }
    {
        int at = RecBegin(&g, 0x0022);
        B16(&g, 0);
        RecEnd(&g, at);
    }
    for (int i = 0; i < ft.nf; i++) BMem(&g, ft.f[i].rec.p, ft.f[i].rec.n);
    for (int i = 0; i < 16; i++) PutXf(&g, i < ft.nf ? i : 0, 0, 0, 1);
    for (int i = 0; i < xt.n; i++) PutXf(&g, 0, xt.ifmt[i], 0, 0);

    /* BOUNDSHEET：lbPlyPos 先写 0，最后回填 */
    int *bsPos = (int *)calloc((size_t)nsheet, sizeof(int));
    if (!bsPos) goto out;
    for (int i = 0; i < nsheet; i++)
    {
        int at = RecBegin(&g, 0x0085);
        bsPos[i] = g.n;
        B32(&g, 0);
        B16(&g, 0);
        {
            const wchar_t *nm = names[i][0] ? names[i] : L"Sheet";
            int cch = (int)wcslen(nm);
            if (cch > 31) cch = 31;
            B8(&g, (unsigned)cch);
            B8(&g, 1);                          /* grbitChr bit0=1 → UTF-16 */
            for (int k = 0; k < cch; k++)
            {
                unsigned u = (unsigned)nm[k];
                B16(&g, u > 0xFFFF ? 0x3F : u);
            }
        }
        RecEnd(&g, at);
    }
    WriteSst(&g, &sst);
    {
        int at = RecBegin(&g, 0x000A);
        RecEnd(&g, at);
    }

    /* ---- 表子流 ---- */
    B sh;
    memset(&sh, 0, sizeof(sh));
    int *shOff = (int *)calloc((size_t)nsheet, sizeof(int));
    if (!shOff) { free(bsPos); goto out; }

    for (int i = 0; i < nsheet; i++)
    {
        shOff[i] = sh.n;
        int at = RecBegin(&sh, 0x0809);
        B16(&sh, 0x0600);
        B16(&sh, 0x0010);
        B16(&sh, 0x0DBB);
        B16(&sh, 0x07CC);
        B32(&sh, 0);
        B32(&sh, 0);
        RecEnd(&sh, at);

        {
            int d = RecBegin(&sh, 0x0200);
            B32(&sh, 0);
            B32(&sh, (unsigned)rows[i]);
            B16(&sh, 0);
            B16(&sh, (unsigned)cols[i]);
            B16(&sh, 0);
            RecEnd(&sh, d);
        }
        for (int c = 0; c < cols[i] && c < QREF_MAXCOL; c++)
        {
            int px = cw[i * QREF_MAXCOL + c];
            if (px <= 0) px = QREF_DEFCOLW;
            int coldx = (px - 5) * 256 / 7;
            if (coldx < 700) coldx = 700;
            if (coldx > 14000) coldx = 14000;
            int r2 = RecBegin(&sh, 0x007D);
            B16(&sh, (unsigned)c);
            B16(&sh, (unsigned)c);
            B16(&sh, (unsigned)coldx);
            B16(&sh, 15);
            B16(&sh, 0);
            RecEnd(&sh, r2);
        }

        /* 4.3：改过行高的行各写一条 ROW（16 字节），默认行高的跳过 */
        for (int r = 0; r < rows[i]; r++)
        {
            int hpx = rh[i][r];
            if (hpx == QREF_ROWH) continue;
            int tw = hpx * 15;
            if (tw < 0) tw = 0;
            if (tw > 5460) tw = 5460;
            int rr0 = RecBegin(&sh, 0x0208);
            B16(&sh, (unsigned)r);
            B16(&sh, 0);
            B16(&sh, (unsigned)cols[i]);
            B16(&sh, (unsigned)tw);
            B16(&sh, 0);
            B16(&sh, 0);
            B16(&sh, 0x0140);             /* fUnsynced 一侧，照 LibreOffice 自产文件 */
            B16(&sh, 15);
            RecEnd(&sh, rr0);
        }

        for (int r = 0; r < rows[i]; r++)
        {
            for (int c = 0; c < cols[i] && c < QREF_MAXCOL; c++)
            {
                CI *o = &ci[i][r * cols[i] + c];
                if (o->kind == 0) continue;
                int ix = 16 + o->ixfmt;
                if (o->kind == 3)
                {
                    int n = RecBegin(&sh, 0x0006);      /* FORMULA */
                    B16(&sh, (unsigned)r);
                    B16(&sh, (unsigned)c);
                    B16(&sh, (unsigned)ix);
                    BF8(&sh, o->num);                  /* 缓存结果 */
                    B16(&sh, 0);                       /* grbit */
                    B32(&sh, 0);                       /* chn */
                    B16(&sh, (unsigned)o->ptgn);
                    BMem(&sh, o->ptg, o->ptgn);
                    RecEnd(&sh, n);
                }
                else if (o->kind == 1)
                {
                    int n = RecBegin(&sh, 0x0203);
                    B16(&sh, (unsigned)r);
                    B16(&sh, (unsigned)c);
                    B16(&sh, (unsigned)ix);
                    BF8(&sh, o->num);
                    RecEnd(&sh, n);
                }
                else
                {
                    int n = RecBegin(&sh, 0x00FD);
                    B16(&sh, (unsigned)r);
                    B16(&sh, (unsigned)c);
                    B16(&sh, (unsigned)ix);
                    B32(&sh, (unsigned)o->sst);
                    RecEnd(&sh, n);
                }
            }
        }

        if (nmg[i] > 0)
        {
            int m = RecBegin(&sh, 0x00E5);
            B16(&sh, (unsigned)nmg[i]);
            for (int k = 0; k < nmg[i]; k++)
            {
                B16(&sh, (unsigned)mg[i][k].r1);
                B16(&sh, (unsigned)mg[i][k].r2);
                B16(&sh, (unsigned)mg[i][k].c1);
                B16(&sh, (unsigned)mg[i][k].c2);
            }
            RecEnd(&sh, m);
        }
        if (ncm[i] > 0 && cm[i])
        {
            for (int k = 0; k < ncm[i]; k++)
                PutCmt(&sh, &cm[i][k], k + 1);
        }
        if (frzR[i] > 0 || frzC[i] > 0)
        {
            /* 4.2：PANE 定冻结的行列，WINDOW2 的 grbit bit3 (fFrozen) 标一声 */
            int pn = RecBegin(&sh, 0x0041);
            B16(&sh, (unsigned)frzC[i]);
            B16(&sh, (unsigned)frzR[i]);
            B16(&sh, (unsigned)frzR[i]);
            B16(&sh, (unsigned)frzC[i]);
            B8(&sh, 0);
            RecEnd(&sh, pn);
            int w2 = RecBegin(&sh, 0x023E);
            B16(&sh, 0x0008);                   /* fFrozen */
            B16(&sh, (unsigned)frzR[i]);
            B16(&sh, (unsigned)frzC[i]);
            B16(&sh, 0);
            B16(&sh, 0);
            RecEnd(&sh, w2);
        }
        {
            int e = RecBegin(&sh, 0x000A);
            RecEnd(&sh, e);
        }
    }

    for (int i = 0; i < nsheet; i++)
    {
        unsigned off = (unsigned)g.n + (unsigned)shOff[i];
        g.p[bsPos[i] + 0] = (unsigned char)off;
        g.p[bsPos[i] + 1] = (unsigned char)(off >> 8);
        g.p[bsPos[i] + 2] = (unsigned char)(off >> 16);
        g.p[bsPos[i] + 3] = (unsigned char)(off >> 24);
    }

    {
        B wb;
        memset(&wb, 0, sizeof(wb));
        BMem(&wb, g.p, g.n);
        BMem(&wb, sh.p, sh.n);
        CfbW *w = CfbWNew();
        if (w && wb.n > 0 && CfbWAdd(w, L"Workbook", wb.p, wb.n)) ok = CfbWSave(w, path);
        CfbWFree(w);
        free(wb.p);
    }
    free(shOff);
    free(bsPos);

out:
    if (g.p) free(g.p);
    if (sh.p) free(sh.p);
    if (names && ci && mg)
    {
        for (int i = 0; i < nsheet; i++)
        {
            if (ci[i])
            {
                int nn = rows && i < nsheet ? rows[i] * cols[i] : 0;
                for (int k = 0; k < nn; k++) free(ci[i][k].ptg);
            }
            free(ci[i]);
            free(mg[i]);
            if (cm[i]) free(cm[i]);
        }
    }
    for (int i = 0; i < ft.nf; i++) free(ft.f[i].rec.p);
    for (int i = 0; i < sst.n; i++) free(sst.s[i]);
    free(sst.s);
    free(sst.len);
    free(names); free(rows); free(cols); free(ci); free(cw); free(mg); free(nmg);
    free(cm); free(ncm);
    free(frzR); free(frzC);
    if (rh) { for (int i = 0; i < nsheet; i++) free(rh[i]); free(rh); }
    return ok;
}
