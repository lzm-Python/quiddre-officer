/*
 * docw.c — Word 97-2003（.doc）写入器（纯 C，零第三方库）。
 *
 * 写出结构（OLE2 复合文档，两条流）：
 *   WordDocument  FIB(0x0000..0x03FF) + 正文 UTF-16LE(0x0400 起)
 *                 + 512 对齐的 CHPX FKP 页 + PAPX FKP 页
 *   1Table        样式表 STSH / 分节 Plcfsed+SEPX / 字体表 STTBFFFN
 *                 / PlcfBteChpx / PlcfBtePapx / DOP / CLX(piece table)
 *
 * 关键约定（MS-DOC）：
 *   · fComplex = 1，文本用 CLX 的单个 piece 描述，fc = 0x0400（UTF-16，bit30 清）
 *   · FKP 必须落在 512 字节整数倍上，pn 就是"流偏移 / 512"
 *   · CHPX 的 fc 是文件偏移而不是 CP；单 piece 时 fc = 0x0400 + cp * 2
 *   · STSH 的 cstd = 1 且 cbStd = 0 表示空样式表，Word 用内置 Normal
 *
 * © 2026 Quiddre (LZM). All Rights Reserved.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "docw.h"
#include "cfbw.h"
#include "qdoc.h"

#ifdef _WIN32
#include <windows.h>
#endif

#define TEXTOFF 0x0400

/* ---------- 字节缓冲 ---------- */
typedef struct { unsigned char *p; int n, cap; } BB;

static void BN(BB *b, int k)
{
    if (b->n + k <= b->cap) return;
    int nc = b->cap ? b->cap * 2 : 1024;
    while (nc < b->n + k) nc *= 2;
    unsigned char *np = (unsigned char *)realloc(b->p, (size_t)nc);
    if (!np) return;
    b->p = np;
    b->cap = nc;
}
static void b8(BB *b, unsigned v) { BN(b, 1); if (b->n < b->cap) b->p[b->n++] = (unsigned char)v; }
static void b16(BB *b, unsigned v)
{
    BN(b, 2);
    if (b->n + 1 < b->cap) { b->p[b->n++] = (unsigned char)v; b->p[b->n++] = (unsigned char)(v >> 8); }
}
static void b32(BB *b, unsigned v)
{
    BN(b, 4);
    if (b->n + 3 < b->cap)
    {
        b->p[b->n++] = (unsigned char)v; b->p[b->n++] = (unsigned char)(v >> 8);
        b->p[b->n++] = (unsigned char)(v >> 16); b->p[b->n++] = (unsigned char)(v >> 24);
    }
}
static void bmem(BB *b, const void *d, int n)
{
    if (n <= 0) return;
    BN(b, n);
    if (b->n + n <= b->cap) { memcpy(b->p + b->n, d, (size_t)n); b->n += n; }
}
static void bz(BB *b, int n) { for (int i = 0; i < n; i++) b8(b, 0); }
static void bpad512(BB *b) { while (b->n % 512) b8(b, 0); }
static void wrepl(BB *b, int off, unsigned v)
{
    if (off < 0 || off + 3 >= b->cap) return;
    b->p[off] = (unsigned char)v; b->p[off + 1] = (unsigned char)(v >> 8);
    b->p[off + 2] = (unsigned char)(v >> 16); b->p[off + 3] = (unsigned char)(v >> 24);
}
static void wrepw(BB *b, int off, unsigned v)
{
    if (off < 0 || off + 1 >= b->cap) return;
    b->p[off] = (unsigned char)v; b->p[off + 1] = (unsigned char)(v >> 8);
}

/* ---------- 字体表 ---------- */
static const wchar_t *FACE_NAME[7] = {
    L"宋体", L"黑体", L"楷体", L"仿宋", L"微软雅黑", L"Arial", L"Times New Roman"
};
static const unsigned char FACE_CHS[7] = { 0x86, 0x86, 0x86, 0x86, 0x86, 0x00, 0x00 };

static int FaceIdx(int face)
{
    if (face < 0) return 0;
    if (face > 6) return 0;
    return face;
}

/* RGB → Word 调色板索引（1..16），0 = 自动 */
static int Ico(unsigned int rgb)
{
    static const unsigned char pal[16][3] = {
        { 0, 0, 0 }, { 0, 0, 255 }, { 0, 255, 255 }, { 0, 255, 0 },
        { 255, 0, 255 }, { 255, 0, 0 }, { 255, 255, 0 }, { 255, 255, 255 },
        { 0, 0, 128 }, { 0, 128, 128 }, { 0, 128, 0 }, { 128, 0, 128 },
        { 128, 0, 0 }, { 128, 128, 0 }, { 128, 128, 128 }, { 192, 192, 192 }
    };
    int r = (int)((rgb >> 16) & 0xFF), g = (int)((rgb >> 8) & 0xFF), bl = (int)(rgb & 0xFF);
    int best = 0, bd = 1 << 30;
    if (rgb == 0) return 1;                       /* 0 当作黑 */
    for (int i = 0; i < 16; i++)
    {
        int dr = r - pal[i][0], dg = g - pal[i][1], db = bl - pal[i][2];
        int d = dr * dr + dg * dg + db * db;
        if (d < bd) { bd = d; best = i; }
    }
    return best + 1;
}

/* ---------- 属性表 ---------- */
typedef struct { int fc; unsigned char *g; int gn; } Grp;
typedef struct { Grp *e; int n, cap; } GrpTab;

static int GrpAdd(GrpTab *t, int fc, const unsigned char *g, int gn)
{
    if (t->n == t->cap)
    {
        int nc = t->cap ? t->cap * 2 : 64;
        Grp *ne = (Grp *)realloc(t->e, sizeof(Grp) * (size_t)nc);
        if (!ne) return 0;
        t->e = ne;
        t->cap = nc;
    }
    t->e[t->n].fc = fc;
    t->e[t->n].gn = gn;
    t->e[t->n].g = NULL;
    if (gn > 0)
    {
        t->e[t->n].g = (unsigned char *)malloc((size_t)gn);
        if (!t->e[t->n].g) { t->e[t->n].gn = 0; }
        else memcpy(t->e[t->n].g, g, (size_t)gn);
    }
    return t->n++;
}

/* 段落/字符属性 grpprl 生成 */
static void ChpOf(BB *g, const QRun *r)
{
    if (r->bold) { b16(g, 0x0835); b8(g, 1); }
    if (r->italic) { b16(g, 0x0836); b8(g, 1); }
    if (r->under) { b16(g, 0x2A3E); b8(g, 1); }
    if (r->size > 0) { b16(g, 0x4A43); b16(g, (unsigned)(r->size * 2)); }
    if (r->vert == 1) { b16(g, 0x2A48); b8(g, 1); }
    else if (r->vert == -1) { b16(g, 0x2A48); b8(g, 2); }
    {
        int f = FaceIdx(r->face);
        if (f != 0) { b16(g, 0x4A4F); b16(g, (unsigned)f); }
    }
    if (r->color) { b16(g, 0x2A42); b8(g, (unsigned)Ico(r->color)); }
}

static void PapOf(BB *g, const QPara *p)
{
    unsigned size = (p->nrun > 0 && p->runs[0].size > 0) ? (unsigned)p->runs[0].size : 12u;
    b16(g, 0);                                    /* istd = Normal */
    if (p->align == 1) { b16(g, 0x2403); b8(g, 1); }
    else if (p->align == 2) { b16(g, 0x2403); b8(g, 2); }
    if (p->indent) { b16(g, 0x8411); b16(g, (unsigned)(size * 40)); }   /* 两字 = 2*size 磅 */
    if (p->line == 1) { b16(g, 0x6412); b16(g, 360); b16(g, 0); }
    else if (p->line == 2) { b16(g, 0x6412); b16(g, 480); b16(g, 0); }
    if (p->sb > 0) { b16(g, 0xA413); b16(g, (unsigned)(p->sb * 20)); }
    if (p->sa > 0) { b16(g, 0xA414); b16(g, (unsigned)(p->sa * 20)); }
}

/* 一页 FKP 里能塞几组（isP apx: PAPX 每项 13 字节 + cb 前缀；CHPX 每项 1 字节） */
static int FitPage(const GrpTab *t, int from, int isPap)
{
    int k = 0, used = 0;
    while (from + k < t->n)
    {
        int per = isPap ? 13 : 1;
        int dat = isPap ? (t->e[from + k].gn + 2) : (t->e[from + k].gn + 2);
        int need = 4 * (k + 2) + per * (k + 1) + 1 + used + dat;
        if (need > 504 && k > 0) break;
        used += dat;
        k++;
    }
    if (k == 0) k = 1;
    return k;
}

/* 写一页 CHPX FKP，返回该页首 fc 与末 fc 由调用方用 t->e[..].fc 取 */
static void WriteChpxPage(BB *wd, const GrpTab *t, int from, int cnt, int fcLim, int *pn)
{
    int i;
    int base;
    bpad512(wd);
    base = wd->n;
    for (i = 0; i <= cnt; i++)
    {
        int fc = (i < cnt) ? t->e[from + i].fc : fcLim;
        b32(wd, (unsigned)fc);
    }
    /* 数据区：rgb 先占位，再写 grpprl，最后回填 rgb */
    {
        int rgbAt = base + 4 * (cnt + 1);
        int datAt = rgbAt + cnt;
        int cursor;
        if (datAt & 1) datAt++;
        /* 补齐到 datAt */
        while (wd->n < datAt) b8(wd, 0);
        cursor = datAt;
        for (i = 0; i < cnt; i++)
        {
            unsigned v = (unsigned)((cursor - base) / 2);
            int gn = t->e[from + i].gn;
            if (v > 255) v = 255;
            wd->p[rgbAt + i] = (unsigned char)v;
            if (gn > 255) gn = 255;
            b8(wd, (unsigned)gn);
            if (gn > 0) bmem(wd, t->e[from + i].g, gn);
            if ((wd->n - base) & 1) b8(wd, 0);      /* 下一项必须落在偶数字节 */
            cursor = wd->n;
        }
    }
    while ((wd->n - base) < 512) b8(wd, 0);
    wd->p[base + 511] = (unsigned char)cnt;    /* crun 在 FKP 最后一字节 */
    *pn = base / 512;
}

static void WritePapxPage(BB *wd, const GrpTab *t, int from, int cnt, int fcLim, int *pn)
{
    int i;
    int base;
    bpad512(wd);
    base = wd->n;
    for (i = 0; i <= cnt; i++)
    {
        int fc = (i < cnt) ? t->e[from + i].fc : fcLim;
        b32(wd, (unsigned)fc);
    }
    {
        int rgbxAt = base + 4 * (cnt + 1);
        int datAt = rgbxAt + 13 * cnt;
        int cursor;
        if (datAt & 1) datAt++;
        while (wd->n < datAt) b8(wd, 0);
        cursor = datAt;
        for (i = 0; i < cnt; i++)
        {
            unsigned v = (unsigned)((cursor - base) / 2);
            if (v > 255) v = 255;
            wd->p[rgbxAt + 13 * i] = (unsigned char)v;
            /* PHE 12 字节保持 0 */
            {
                int gn = t->e[from + i].gn;
                if (gn > 0)
                {
                    if (gn > 255) gn = 255;
                    b8(wd, (unsigned)gn);
                    bmem(wd, t->e[from + i].g, gn);
                }
                else b8(wd, 0);
            }
            if ((wd->n - base) & 1) b8(wd, 0);
            cursor = wd->n;
        }
    }
    while ((wd->n - base) < 512) b8(wd, 0);
    wd->p[base + 511] = (unsigned char)cnt;
    *pn = base / 512;
}

/* 辅助：取 QPara 里第 k 个 run 的首字符大小 */

int DocWrite(const QDoc *d, DOCW_PATH path)
{
    BB wd, tb;
    GrpTab chps, paps;
    int i, ok = 0;
    int ccpText = 0, textLen = 0;
    unsigned fcMac;
    int *cpOfPar = NULL;
    int pnChpFirst = 0, pnPapFirst = 0, nChpPage = 0, nPapPage = 0;
    int clxOff, stshOff, sttbOff, sepxOff, plcsedOff, dopOff, bteChpOff, btePapOff;

    memset(&wd, 0, sizeof(wd));
    memset(&tb, 0, sizeof(tb));
    memset(&chps, 0, sizeof(chps));
    memset(&paps, 0, sizeof(paps));
    if (!d || d->npar <= 0) return 0;

    /* ---- 1. 正文 + CP 表 ---- */
    cpOfPar = (int *)malloc(sizeof(int) * (size_t)d->npar);
    if (!cpOfPar) return 0;

    /* FIB 区先占位 */
    bz(&wd, TEXTOFF);

    for (i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        int cpc = ccpText;
        cpOfPar[i] = cpc;
        for (int k = 0; k < p->nrun; k++)
        {
            const QRun *r = &p->runs[k];
            BB g;
            int startCp = ccpText;
            memset(&g, 0, sizeof(g));
            if (r->kind == 1) { free(g.p); continue; }     /* 图片：1.5 不落 Data 流 */
            for (int j = 0; j < r->len; j++)
            {
                wchar_t c = r->text[j];
                if (c == QIMG_CH) continue;
                if (c == QCELL_CH) c = L'\t';               /* 表格降级为制表符 */
                if (c == L'\r' || c == L'\n') c = L' ';
                b16(&wd, (unsigned)c);
                ccpText++;
            }
            ChpOf(&g, r);
            if (ccpText > startCp)
                GrpAdd(&chps, TEXTOFF + startCp * 2, g.p, g.n);
            free(g.p);
        }
        /* 段落符 0x0D */
        {
            BB g;
            memset(&g, 0, sizeof(g));
            if (p->nrun > 0) ChpOf(&g, &p->runs[p->nrun - 1]);
            b16(&wd, 0x000D);
            GrpAdd(&chps, TEXTOFF + ccpText * 2, g.p, g.n);
            ccpText++;
            free(g.p);
        }
        /* 段落属性 */
        {
            BB g;
            memset(&g, 0, sizeof(g));
            PapOf(&g, p);
            GrpAdd(&paps, TEXTOFF + cpc * 2, g.p, g.n);
            free(g.p);
        }
    }
    textLen = ccpText * 2;
    fcMac = (unsigned)(TEXTOFF + textLen);

    /* 末尾补一组空 CHPX 覆盖到 fcMac，避免 Word 认为最后一段没属性 */
    {
        unsigned char e[1] = { 0 };
        GrpAdd(&chps, (int)fcMac, e, 0);
    }

    /* ---- 2. FKP 页 ---- */
    {
        int at = 0;
        int pn;
        while (at < chps.n)
        {
            int cnt = FitPage(&chps, at, 0);
            int lim = (at + cnt < chps.n) ? chps.e[at + cnt].fc : (int)fcMac;
            WriteChpxPage(&wd, &chps, at, cnt, lim, &pn);
            if (nChpPage == 0) pnChpFirst = pn;
            nChpPage++;
            at += cnt;
        }
        at = 0;
        while (at < paps.n)
        {
            int cnt = FitPage(&paps, at, 1);
            int lim = (at + cnt < paps.n) ? paps.e[at + cnt].fc : (int)fcMac;
            WritePapxPage(&wd, &paps, at, cnt, lim, &pn);
            if (nPapPage == 0) pnPapFirst = pn;
            nPapPage++;
            at += cnt;
        }
    }

    /* ---- 3. 1Table ---- */
    /* 3.1 样式表：cstd=1，cbStd=0（空样式，Word 用内置 Normal） */
    stshOff = tb.n;
    b16(&tb, 18);                     /* cbStshi */
    b16(&tb, 1);                      /* cstd */
    b16(&tb, 8);                      /* cbSTDBaseInFile */
    b16(&tb, 0x0001);                 /* fStdStylenamesWritten */
    b16(&tb, 0x000F);                 /* stiMaxWhenSaved */
    b16(&tb, 0x000A);                 /* istdMaxFixedWhenSaved */
    b16(&tb, 0x0000);                 /* nVerBuiltInNamesWhenSaved */
    b16(&tb, 0); b16(&tb, 0); b16(&tb, 0);   /* rgftcStandardChpStsh */
    b16(&tb, 0);                      /* 唯一一个 STD：cbStd = 0（空） */

    /* 3.2 字体表 STTBFFFN */
    sttbOff = tb.n;
    {
        b16(&tb, 0xFFFF);             /* fExtend */
        b16(&tb, 7);                  /* cData */
        b16(&tb, 0);                  /* cbExtra */
        for (i = 0; i < 7; i++)
        {
            int nl = (int)wcslen(FACE_NAME[i]);
            b8(&tb, (unsigned)(1 + 1 + 2 + 1 + 1 + 10 + 24 + nl * 2 + 2 - 1));  /* cbFfnM1 */
            b8(&tb, 0x01);            /* fTrueType */
            b16(&tb, 400);            /* wWeight */
            b8(&tb, FACE_CHS[i]);     /* chs */
            b8(&tb, 0);               /* ixchSzAlt */
            bz(&tb, 10);           /* panose */
            bz(&tb, 24);           /* fs */
            for (int j = 0; j < nl; j++) b16(&tb, (unsigned)FACE_NAME[i][j]);
            b16(&tb, 0);
        }
    }

    /* 3.3 SEPX + Plcfsed */
    sepxOff = tb.n;
    {
        int grpStart = tb.n + 2;
        int cbAt = tb.n;
        b16(&tb, 0);                                  /* cb 占位 */
        b16(&tb, 0xB01F); b16(&tb, (unsigned)(d->pw * 15));
        b16(&tb, 0xB020); b16(&tb, (unsigned)(d->ph * 15));
        b16(&tb, 0xB021); b16(&tb, (unsigned)(d->ml * 15));
        b16(&tb, 0xB022); b16(&tb, (unsigned)(d->mr * 15));
        b16(&tb, 0x9023); b16(&tb, (unsigned)(d->mt * 15));
        b16(&tb, 0x9024); b16(&tb, (unsigned)(d->mb * 15));
        wrepw(&tb, cbAt, (unsigned)(tb.n - grpStart));
    }
    plcsedOff = tb.n;
    b32(&tb, 0);                          /* cp[0] */
    b32(&tb, (unsigned)ccpText);          /* cp[1] */
    b16(&tb, 0);                          /* fn */
    b32(&tb, (unsigned)sepxOff);          /* fcSepx */
    b16(&tb, 0);                          /* fnMpr */
    b32(&tb, 0);                          /* fcMpr */

    /* 3.4 DOP：544 字节全 0 */
    dopOff = tb.n;
    bz(&tb, 544);

    /* 3.5 PlcfBteChpx：rgfc[n+1] + aPn[n] */
    bteChpOff = tb.n;
    {
        int at = 0, pg = 0;
        /* 先算各页首 fc */
        int *first = (int *)malloc(sizeof(int) * (size_t)(nChpPage + 1));
        if (!first) goto out1;
        at = 0; pg = 0;
        while (at < chps.n && pg < nChpPage)
        {
            first[pg++] = chps.e[at].fc;
            at += FitPage(&chps, at, 0);
        }
        first[pg] = (int)fcMac;
        for (i = 0; i <= pg; i++) b32(&tb, (unsigned)first[i]);
        for (i = 0; i < pg; i++) { b16(&tb, (unsigned)(pnChpFirst + i)); b16(&tb, 0); }
        free(first);
    }

    /* 3.6 PlcfBtePapx */
    btePapOff = tb.n;
    {
        int at = 0, pg = 0;
        int *first = (int *)malloc(sizeof(int) * (size_t)(nPapPage + 1));
        if (!first) goto out1;
        at = 0; pg = 0;
        while (at < paps.n && pg < nPapPage)
        {
            first[pg++] = paps.e[at].fc;
            at += FitPage(&paps, at, 1);
        }
        first[pg] = (int)fcMac;
        for (i = 0; i <= pg; i++) b32(&tb, (unsigned)first[i]);
        for (i = 0; i < pg; i++) { b16(&tb, (unsigned)(pnPapFirst + i)); b16(&tb, 0); }
        free(first);
    }

    /* 3.7 CLX */
    clxOff = tb.n;
    b8(&tb, 0x02);                        /* clxt = Pcdt */
    b32(&tb, 2 * 4 + 8);                  /* lcb：2 个 CP(8) + 1 个 PCD(8) */
    b32(&tb, 0);
    b32(&tb, (unsigned)ccpText);
    b16(&tb, 0);                          /* PCD flags */
    b32(&tb, TEXTOFF);                    /* fc：UTF-16，bit30 = 0 */
    b16(&tb, 0);                          /* prm */

    /* ---- 4. FIB ---- */
    {
        unsigned long cbMac = (unsigned long)wd.n;
        wrepw(&wd, 0x0000, 0xA5EC);            /* wIdent */
        wrepw(&wd, 0x0002, 0x00C1);            /* nFib = Word 97 */
        wrepw(&wd, 0x0004, 0x204D);            /* nProduct */
        wrepw(&wd, 0x0006, 0x0804);            /* lid 中文 */
        wrepw(&wd, 0x0008, 0x0000);            /* pnNext */
        wrepw(&wd, 0x000A, 0x5204);            /* fComplex|fWhichTblStm|fExtChar|fFarEast */
        wrepw(&wd, 0x000C, 0x00BF);            /* nFibBack */
        wrepw(&wd, 0x0014, 0x0000);            /* chs */
        wrepw(&wd, 0x0016, 0x0000);            /* chsTables */
        wrepl(&wd, 0x0018, TEXTOFF);           /* fcMin */
        wrepl(&wd, 0x001C, (unsigned)fcMac);   /* fcMac */
        wrepw(&wd, 0x0020, 0x000E);            /* csw */
        wrepw(&wd, 0x003E, 0x0016);            /* cslw */
        /* rglw97[0] = cbMac */
        wrepl(&wd, 0x0040, (unsigned)cbMac);
        /* rglw97[3] = ccpText */
        wrepl(&wd, 0x0040 + 12, (unsigned)ccpText);
        wrepw(&wd, 0x0098, 0x005D);            /* cbRgFcLcb */

        {
            int base = 0x009A;
            #define FCL(k, f, l) do { wrepl(&wd, base + (k) * 8, (unsigned)(f)); \
                                      wrepl(&wd, base + (k) * 8 + 4, (unsigned)(l)); } while (0)
            FCL(1, stshOff, 18 + 2 + 2);
            FCL(6, plcsedOff, 4 + 4 + 12);
            FCL(11, 0, 0);
            FCL(12, bteChpOff, 4 * (nChpPage + 1) + 4 * nChpPage);
            FCL(13, btePapOff, 4 * (nPapPage + 1) + 4 * nPapPage);
            FCL(15, sttbOff, tb.n - sttbOff);      /* 会覆盖，下面重算 */
            FCL(31, dopOff, 544);
            FCL(33, clxOff, 1 + 4 + 8 + 8);
            #undef FCL
        }
        /* fcSttbfffn 的 lcb 精确重算 */
        {
            int sttbLen = 6;
            for (i = 0; i < 7; i++)
                sttbLen += 1 + 1 + 2 + 1 + 1 + 10 + 24 + (int)wcslen(FACE_NAME[i]) * 2 + 2;
            wrepl(&wd, 0x009A + 15 * 8 + 4, (unsigned)sttbLen);
        }
        /* CLX 的实际长度 */
        wrepl(&wd, 0x009A + 33 * 8 + 4, 1 + 4 + 8 + 8);

        wrepw(&wd, 0x009A + 93 * 8, 0x0002);   /* cswNew */
        wrepw(&wd, 0x009A + 93 * 8 + 2, 0x00C1); /* nFibNew */
    }

    /* ---- 5. 写 CFB ---- */
    {
        CfbW *cw = CfbWNew();
        if (cw)
        {
            CfbWAdd(cw, L"WordDocument", wd.p, wd.n);
            CfbWAdd(cw, L"1Table", tb.p, tb.n);
            ok = CfbWSave(cw, path);
            CfbWFree(cw);
        }
    }

out1:
    free(wd.p);
    free(tb.p);
    for (i = 0; i < chps.n; i++) free(chps.e[i].g);
    for (i = 0; i < paps.n; i++) free(paps.e[i].g);
    free(chps.e);
    free(paps.e);
    free(cpOfPar);
    return ok;
}
