/*
 * doc.c — Word 97-2003（.doc）只读。
 *
 * 走法：WordDocument 流开头是 FIB，FIB 里给 fcClx/lcbClx 指向 Table 流中的 Clx；
 * Clx 末尾的 PlcPcd 把全文字符位置（CP）映射到文件偏移（FC），按段拼出文字。
 * 文字里 0x0D 是段落符，0x07 是表格单元格/行结束符，域代码用 0x13/0x14/0x15 包起来。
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

    /* ---- 拼正文 ---- */
    int cap = (int)(ccpText ? ccpText : 16384) + 64;
    if (cap > 16 * 1024 * 1024) cap = 16 * 1024 * 1024;
    wchar_t *txt = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)cap);
    if (!txt) return 0;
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

            if (ch == 0x13) { depth++; inCode = 1; continue; }
            if (ch == 0x14) { inCode = 0; continue; }
            if (ch == 0x15) { if (depth > 0) depth--; inCode = 0; continue; }
            if (inCode) continue;

            if (ch == 0x0D || ch == 0x0B || ch == 0x0C) { txt[n++] = L'\n'; continue; }
            if (ch == 0x07) { txt[n++] = L'\t'; continue; }   /* 单元格/行结束 */
            if (ch == 0x09) { txt[n++] = L'\t'; continue; }
            if (ch == 0x1E) { txt[n++] = L'-'; continue; }
            if (ch == 0x01 || ch == 0x02 || ch == 0x03 || ch == 0x04 ||
                ch == 0x05 || ch == 0x08 || ch == 0x1F || ch == 0x00)
                continue;
            txt[n++] = ch;
        }
    }
    txt[n] = 0;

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
        if (len > 0) QDocInsert(d, txt + start, len, 12, 0, 0);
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
    return 1;
}
