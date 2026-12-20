/*
 * doc.c — Word 97-2003（.doc）只读。
 *
 * 走法：WordDocument 流开头是 FIB，FIB 里给 fcClx/lcbClx 指向 Table 流中的 Clx；
 * Clx 末尾的 PlcPcd 把全文字符位置（CP）映射到文件偏移（FC），按段拼出文字。
 * 文字里 0x0D 是段落符，0x07 是表格单元格/行结束符，域代码用 0x13/0x14/0x15 包起来。
 *
 * 1.4：字符格式与段落格式一并读进来。
 *   PlcfBteChpx → CHPX FKP → sprm（粗体/斜体/下划线/字号/颜色/上下标）
 *   PlcfBtePapx → PAPX FKP → sprm（对齐/首行缩进/段前段后）
 * 两张表的 FC 与 piece 的 FC 是同一套坐标：第 k 个字符的 fc = 原始 fc + 2k，
 * 压缩与非压缩 piece 都成立（压缩 piece 的字节偏移是 fc/2）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "doc.h"

static unsigned Rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned Rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

/* CP1252 的 0x80–0x9F 与 Latin-1 不同，其余一一对应 */
static const wchar_t CP1252[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178
};

static wchar_t FromCp1252(unsigned char b)
{
    if (b >= 0x80 && b <= 0x9F) return CP1252[b - 0x80];
    return (wchar_t)b;
}

int DocProbe(const unsigned char *wd, int wdLen)
{
    if (!wd || wdLen < 0x200) return 0;
    if (Rd16(wd) != 0xA5EC) return 0;
    unsigned nfib = Rd16(wd + 2);
    return nfib >= 0x0065;   /* Word 6 及以上；此处只对 97+ 完整支持 */
}

/* ---- FKP 里的格式段 ---- */
typedef struct {
    unsigned fc0, fc1;
    const unsigned char *g;   /* grpprl */
    int glen;
} SprmRange;

#define MAX_RANGE 8192

static int CollectFkp(const unsigned char *wd, int wdLen,
                      const unsigned char *plc, int plclen, int isPapx,
                      SprmRange *out, int max)
{
    if (!plc || plclen < 8) return 0;
    int n = (plclen - 4) / 8;
    int cnt = 0;
    for (int i = 0; i < n && cnt < max; i++)
    {
        unsigned pn = Rd32(plc + (size_t)(n + 1) * 4 + (size_t)i * 4);
        long base = (long)pn * 512;
        if (base < 0 || base + 512 > (long)wdLen) continue;
        const unsigned char *page = wd + base;
        int crun = page[511];
        if (crun <= 0 || crun > 100) continue;
        const unsigned char *bx = page + (size_t)(crun + 1) * 4;

        for (int k = 0; k < crun && cnt < max; k++)
        {
            unsigned fc0 = Rd32(page + (size_t)k * 4);
            unsigned fc1 = Rd32(page + (size_t)(k + 1) * 4);
            if (fc1 <= fc0) continue;

            const unsigned char *g = NULL;
            int glen = 0;
            if (isPapx)
            {
                if ((long)(bx - page) + (long)k * 13 + 1 > 512) continue;
                long off = (long)bx[k * 13] * 2;
                if (off <= 0 || off + 1 >= 512) continue;
                int cb = page[off];
                if (cb != 0)
                {
                    g = page + off + 1;
                    glen = cb;
                }
                else
                {
                    if (off + 2 >= 512) continue;
                    int cb2 = page[off + 1];
                    g = page + off + 2;
                    glen = cb2 * 2;
                }
                /* grpprl 前两个字节是 istd（样式号）；样式表不展开，跳过 */
                if (glen >= 2 && Rd16(g) < 64)
                {
                    g += 2;
                    glen -= 2;
                }
            }
            else
            {
                long off = (long)bx[k] * 2;
                if (off <= 0 || off + 1 >= 512) continue;
                int cb = page[off];
                if (cb <= 0) continue;
                g = page + off + 1;
                glen = cb;
            }
            if (!g || glen <= 0) continue;
            if ((long)(g - wd) + glen > (long)wdLen) glen = (int)((long)wdLen - (long)(g - wd));
            if (glen <= 0) continue;

            out[cnt].fc0 = fc0;
            out[cnt].fc1 = fc1;
            out[cnt].g = g;
            out[cnt].glen = glen;
            cnt++;
        }
    }
    return cnt;
}

static const SprmRange *FindRange(const SprmRange *a, int n, unsigned fc)
{
    int lo = 0, hi = n - 1, best = -1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        if (a[mid].fc0 <= fc) { best = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    if (best >= 0 && fc >= a[best].fc0 && fc < a[best].fc1) return &a[best];
    return NULL;
}

/* ---- sprm 解释 ---- */
typedef struct {
    int size;            /* 磅，0 = 未指定 */
    int bold, under, italic, vert;
    unsigned color;      /* 0 = 默认黑 */
} CF;

typedef struct {
    int align;           /* 0 左 1 中 2 右 */
    int indent;          /* 1 = 首行缩进 */
    int sb, sa;          /* 段前段后，磅 */
} PF;

/* Word 的 16 色调色板（1 起） */
static const unsigned ICO[17] = {
    0x000000,
    0x000000, 0x0000FF, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0xFFFF00,
    0xFFFFFF, 0x000080, 0x008080, 0x008000, 0x800080, 0x800000, 0x808000, 0x808080,
    0xC0C0C0
};

/* spra → 操作数长度。spra=6 是变长，首字节给后续字节数 */
static int SprmOperand(unsigned s, const unsigned char *p, int n)
{
    switch ((s >> 13) & 7)
    {
    case 0: case 1: return 1;
    case 2: case 4: case 5: return 2;
    case 3: return 4;
    case 7: return 3;
    default: break;
    }
    if (n < 1) return 0;
    if (s == 0xD608 || s == 0xC615 || s == 0xC60D)   /* 表格/制表位：两字节长度 */
    {
        if (n < 2) return 0;
        return 2 + (int)Rd16(p);
    }
    return 1 + (int)p[0];
}

static void ApplyChp(const unsigned char *g, int glen, CF *f)
{
    int i = 0;
    while (i + 2 <= glen)
    {
        unsigned s = Rd16(g + i);
        i += 2;
        int vl = SprmOperand(s, g + i, glen - i);
        if (vl <= 0 || i + vl > glen) break;
        const unsigned char *op = g + i;

        switch (s)
        {
        case 0x0835:   /* sprmCFBold */
            if (op[0] == 1 || op[0] == 0x81) f->bold = 1;
            else if (op[0] == 0 || op[0] == 0x82) f->bold = 0;
            break;
        case 0x0836:   /* sprmCFItalic */
            if (op[0] == 1 || op[0] == 0x81) f->italic = 1;
            else if (op[0] == 0 || op[0] == 0x82) f->italic = 0;
            break;
        case 0x2A3E:   /* sprmCKul */
            f->under = op[0] ? 1 : 0;
            break;
        case 0x2A42:   /* sprmCIco：调色板索引 */
        {
            int k = op[0];
            if (k == 0) f->color = 0;
            else if (k <= 16) f->color = ICO[k];
            break;
        }
        case 0x6870:   /* sprmCCv：COLORREF（0x00BBGGRR） */
        {
            unsigned c = Rd32(op);
            f->color = ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
            break;
        }
        case 0x4A43:   /* sprmCHps：半点 */
        {
            int hp = (int)Rd16(op);
            if (hp > 0) f->size = (hp + 1) / 2;
            break;
        }
        case 0x2A48:   /* sprmCIss：0 正常 1 上标 2 下标 */
        {
            int k = op[0];
            f->vert = (k == 1) ? 1 : (k == 2 ? -1 : 0);
            break;
        }
        case 0x4845:   /* sprmCHpsPos：位置升降 */
        {
            int v = (short)Rd16(op);
            if (v > 0) f->vert = 1;
            else if (v < 0) f->vert = -1;
            break;
        }
        default:
            break;
        }
        i += vl;
    }
}

static void ApplyPap(const unsigned char *g, int glen, PF *f)
{
    int i = 0;
    while (i + 2 <= glen)
    {
        unsigned s = Rd16(g + i);
        i += 2;
        int vl = SprmOperand(s, g + i, glen - i);
        if (vl <= 0 || i + vl > glen) break;
        const unsigned char *op = g + i;

        switch (s)
        {
        case 0x2403:   /* sprmPJc */
        case 0x2461:   /* sprmPJc80 */
        {
            int k = op[0];
            if (k == 1) f->align = 1;
            else if (k == 2) f->align = 2;
            else f->align = 0;   /* 左 / 两端对齐都按左排 */
            break;
        }
        case 0x8411:   /* sprmPDxaLeft1：首行缩进（twips） */
        case 0x8460:   /* sprmPDxaLeft180：同一属性的 80/81 版本，Word 97+ 常用这个 */
        {
            int v = (short)Rd16(op);
            f->indent = (v > 40) ? 1 : 0;
            break;
        }
        case 0xA413:   /* sprmPDyaBefore */
            f->sb = (int)Rd16(op) / 20;
            break;
        case 0xA414:   /* sprmPDyaAfter */
            f->sa = (int)Rd16(op) / 20;
            break;
        default:
            break;
        }
        i += vl;
    }
}

/* 一段文字按格式切 run，交给文档模型 */
static void ApplyRunFmt(QDoc *d, int base, int len, const unsigned *fcs,
                        const SprmRange *chp, int nchp)
{
    int k = 0;
    while (k < len)
    {
        CF f;
        memset(&f, 0, sizeof(f));
        f.size = 12;
        const SprmRange *r = FindRange(chp, nchp, fcs[k]);
        if (r) ApplyChp(r->g, r->glen, &f);
        if (f.size <= 0) f.size = 12;

        int j = k + 1;
        while (j < len)
        {
            CF g2;
            memset(&g2, 0, sizeof(g2));
            g2.size = 12;
            const SprmRange *r2 = FindRange(chp, nchp, fcs[j]);
            if (r2) ApplyChp(r2->g, r2->glen, &g2);
            if (g2.size <= 0) g2.size = 12;
            if (g2.size != f.size || g2.bold != f.bold || g2.under != f.under ||
                g2.italic != f.italic || g2.vert != f.vert || g2.color != f.color)
                break;
            j++;
        }

        int a = base + k, b = base + j;
        if (b > a)
        {
            if (f.size != 12) QDocSetCharAttr(d, a, b, 0, f.size);
            if (f.bold) QDocSetCharAttr(d, a, b, 1, 1);
            if (f.under) QDocSetCharAttr(d, a, b, 2, 1);
            if (f.italic) QDocSetCharAttr(d, a, b, 3, 1);
            if (f.vert) QDocSetCharAttr(d, a, b, 4, f.vert);
            if (f.color) QDocSetCharColor(d, a, b, f.color);
        }
        k = j;
    }
}

int DocLoad(QDoc *d, const unsigned char *wd, int wdLen,
            const unsigned char *t0, int t0Len,
            const unsigned char *t1, int t1Len)
{
    if (!DocProbe(wd, wdLen)) return 0;

    unsigned nfib = Rd16(wd + 2);
    unsigned flags = Rd16(wd + 0x0A);
    int useT1 = (flags & 0x0200) != 0;

    const unsigned char *tbl = useT1 ? t1 : t0;
    int tblLen = useT1 ? t1Len : t0Len;
    if ((!tbl || tblLen <= 0) && t0 && t0Len > 0) { tbl = t0; tblLen = t0Len; useT1 = 0; }
    if ((!tbl || tblLen <= 0) && t1 && t1Len > 0) { tbl = t1; tblLen = t1Len; useT1 = 1; }
    if (!tbl || tblLen <= 0) return 0;

    if (nfib < 0x00C1) return 0;   /* 6.0/95 的 FIB 布局不同，暂不接 */

    unsigned fcClx = Rd32(wd + 0x01A2);
    unsigned lcbClx = Rd32(wd + 0x01A6);
    if ((int)fcClx <= 0 || (int)lcbClx <= 0) return 0;
    if ((long)fcClx + (long)lcbClx > (long)tblLen) return 0;

    const unsigned char *clx = tbl + fcClx;
    int clxLen = (int)lcbClx;

    /* 跳过前面的 Prc（clxt = 0x01），找到 0x02 的 Pcdt */
    int pos = 0;
    while (pos < clxLen && clx[pos] == 0x01)
    {
        if (pos + 3 > clxLen) return 0;
        unsigned cb = Rd16(clx + pos + 1);
        pos += 3 + (int)cb;
    }
    if (pos >= clxLen || clx[pos] != 0x02) return 0;
    if (pos + 5 > clxLen) return 0;
    unsigned lcb = Rd32(clx + pos + 1);
    const unsigned char *plc = clx + pos + 5;
    if (lcb < 4 || (long)(pos + 5) + (long)lcb > (long)clxLen) return 0;

    int npcd = (int)(lcb - 4) / 12;
    if (npcd <= 0) return 0;
    const unsigned char *cps = plc;
    const unsigned char *pcds = plc + (npcd + 1) * 4;

    unsigned ccpText = Rd32(wd + 0x004C);
    if (ccpText == 0) ccpText = Rd32(wd + 0x0044);

    /* ---- 字符/段落格式表 ---- */
    SprmRange *chp = (SprmRange *)malloc(sizeof(SprmRange) * MAX_RANGE);
    SprmRange *pap = (SprmRange *)malloc(sizeof(SprmRange) * MAX_RANGE);
    int nchp = 0, npap = 0;
    if (chp && pap)
    {
        unsigned fcChpx = Rd32(wd + 0x00FA), lcbChpx = Rd32(wd + 0x00FE);
        unsigned fcPapx = Rd32(wd + 0x0102), lcbPapx = Rd32(wd + 0x0106);
        if (lcbChpx > 8 && (long)fcChpx + (long)lcbChpx <= (long)tblLen)
            nchp = CollectFkp(wd, wdLen, tbl + fcChpx, (int)lcbChpx, 0, chp, MAX_RANGE);
        if (lcbPapx > 8 && (long)fcPapx + (long)lcbPapx <= (long)tblLen)
            npap = CollectFkp(wd, wdLen, tbl + fcPapx, (int)lcbPapx, 1, pap, MAX_RANGE);
    }

    /* ---- 拼正文 ---- */
    int cap = (int)(ccpText ? ccpText : 16384) + 64;
    if (cap > 16 * 1024 * 1024) cap = 16 * 1024 * 1024;
    wchar_t *txt = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)cap);
    unsigned *fcs = (unsigned *)malloc(sizeof(unsigned) * (size_t)cap);
    if (!txt || !fcs)
    {
        free(txt); free(fcs); free(chp); free(pap);
        return 0;
    }
    int n = 0;
    int depth = 0;      /* 域嵌套层数 */
    int inCode = 0;     /* 1 = 在 \x13 与 \x14 之间（域指令，丢弃） */

    for (int i = 0; i < npcd && n < cap - 2; i++)
    {
        unsigned cp0 = Rd32(cps + i * 4);
        unsigned cp1 = Rd32(cps + (i + 1) * 4);
        if (cp1 <= cp0) continue;
        unsigned cnt = cp1 - cp0;
        if (ccpText && cp0 >= ccpText) break;
        if (ccpText && cp1 > ccpText) cnt = ccpText - cp0;

        const unsigned char *pcd = pcds + i * 8;
        unsigned fc = Rd32(pcd + 2);
        int comp = (fc & 0x40000000) != 0;
        unsigned off = fc & 0x3FFFFFFF;
        int bytes;
        if (comp) { off /= 2; bytes = (int)cnt; }
        else bytes = (int)cnt * 2;

        if (off > (unsigned)wdLen || (long)off + bytes > (long)wdLen) continue;

        for (unsigned k = 0; k < cnt && n < cap - 2; k++)
        {
            wchar_t ch;
            if (comp) ch = FromCp1252(wd[off + k]);
            else ch = (wchar_t)Rd16(wd + off + k * 2);

            unsigned fcv = (fc & 0x3FFFFFFF) + 2 * k;   /* 这个字符的 FC 坐标 */

            if (ch == 0x13) { depth++; inCode = 1; continue; }
            if (ch == 0x14) { inCode = 0; continue; }
            if (ch == 0x15) { if (depth > 0) depth--; inCode = 0; continue; }
            if (inCode) continue;

            if (ch == 0x0D || ch == 0x0B || ch == 0x0C) { txt[n] = L'\n'; fcs[n] = fcv; n++; continue; }
            if (ch == 0x07) { txt[n] = L'\t'; fcs[n] = fcv; n++; continue; }
            if (ch == 0x09) { txt[n] = L'\t'; fcs[n] = fcv; n++; continue; }
            if (ch == 0x1E) { txt[n] = L'-'; fcs[n] = fcv; n++; continue; }
            if (ch == 0x01 || ch == 0x02 || ch == 0x03 || ch == 0x04 ||
                ch == 0x05 || ch == 0x08 || ch == 0x1F || ch == 0x00)
                continue;
            txt[n] = ch;
            fcs[n] = fcv;
            n++;
        }
    }
    txt[n] = 0;
    if (n < cap) fcs[n] = 0;

    /* ---- 写进文档模型 ---- */
    QDocClear(d);
    int first = 1;
    int start = 0;
    for (int i = 0; i <= n; i++)
    {
        if (i < n && txt[i] != L'\n') continue;
        int len = i - start;
        if (!first) { d->pos = d->anchor = QDocTotal(d); QDocSplitPara(d); }
        first = 0;
        int base = QDocTotal(d);
        if (len > 0)
        {
            d->curSize = 12; d->curBold = 0; d->curUnder = 0;
            d->curItalic = 0; d->curVert = 0; d->curColor = 0;
            QDocInsert(d, txt + start, len, 12, 0, 0);
            if (nchp > 0) ApplyRunFmt(d, base, len, fcs + start, chp, nchp);

            /* 段落属性按段首字符的 FC 查 PAPX。
               QDocSplitPara 会原样继承上一段，所以每段都要显式写一遍，
               查不到 PAPX 就写默认值（左对齐、无缩进、无段距）。 */
            if (npap > 0)
            {
                PF pf;
                memset(&pf, 0, sizeof(pf));
                const SprmRange *pr = FindRange(pap, npap, fcs[start]);
                if (pr) ApplyPap(pr->g, pr->glen, &pf);
                QDocSetParaAttr(d, base, base + len, 0, pf.align);
                QDocSetParaAttr(d, base, base + len, 2, pf.indent ? 1 : 0);
                QDocSetSpacing(d, base, base + len, pf.sb, pf.sa);
            }
        }
        start = i + 1;
        if (i == n) break;
    }

    /* 末尾空段落去掉（Word 正文最后总有一个段落符） */
    if (d->npar > 1)
    {
        QPara *last = &d->paras[d->npar - 1];
        if (last->len == 0)
        {
            d->npar--;
            d->pos = d->anchor = QDocTotal(d);
        }
    }

    free(txt);
    free(fcs);
    free(chp);
    free(pap);
    return 1;
}
