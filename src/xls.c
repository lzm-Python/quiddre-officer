/*
 * xls.c — Excel 97-2003（.xls / BIFF8）只读。
 *
 * BIFF8 = 一串记录：[type 2B][len 2B][data]。全局区先给出 BOUNDSHEET（每张表的子流偏移）
 * 与 SST（共享字符串池，可能跨 CONTINUE 记录），再逐个工作表子流读单元格记录。
 * 单元格：LABELSST / LABEL / NUMBER / RK / MULRK / FORMULA / BOOLERR；合并区在 MERGEDCELLS。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "xls.h"

#define REC_EOF        0x000A
#define REC_BOF        0x0809
#define REC_BOUNDSHEET 0x0085
#define REC_SST        0x00FC
#define REC_CONTINUE   0x003C
#define REC_LABELSST   0x00FD
#define REC_LABEL      0x0204
#define REC_RSTRING    0x00D6
#define REC_NUMBER     0x0203
#define REC_RK         0x027E
#define REC_MULRK      0x00BD
#define REC_FORMULA    0x0006
#define REC_STRING     0x0207
#define REC_BOOLERR    0x0205
#define REC_MERGED     0x00E5
#define REC_PANE       0x0041   /* 4.2：冻结窗格（x = 冻结列，y = 冻结行） */
#define REC_DIMENSIONS 0x0200
#define REC_COLINFO    0x007D
#define REC_ROW        0x0208
#define REC_OBJ        0x005D   /* 3.9：批注对象（只用来占位，正文在 TXO） */
#define REC_TXO        0x01B6   /* 3.9：批注正文头，字符数在 offset 10 */
#define REC_NOTE       0x001C   /* 3.9：批注落点：单元格 + 写批注的人 */

#define XLS_MAXROWS 20000
#define XLS_MAXCOLS QREF_MAXCOL

static unsigned Rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned Rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static const wchar_t CP1252[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178
};

static wchar_t Cp(unsigned char b)
{
    if (b >= 0x80 && b <= 0x9F) return CP1252[b - 0x80];
    return (wchar_t)b;
}

int XlsProbe(const unsigned char *wb, int len)
{
    if (!wb || len < 32) return 0;
    if (Rd16(wb) != REC_BOF) return 0;
    return Rd16(wb + 4) >= 0x0600;
}

/* ---------- SST 跨 CONTINUE 的字节流 ---------- */
typedef struct {
    const unsigned char *blk[256];
    int bsz[256];
    int nblk;
    int bi, bo;
} Sst;

static int SsNext(Sst *s)
{
    if (s->bi + 1 >= s->nblk) return 0;
    s->bi++;
    s->bo = 0;
    return 1;
}

static int SsByte(Sst *s)
{
    int guard = 0;
    while (s->bo >= s->bsz[s->bi])
    {
        if (guard++ > 300) return -1;
        if (!SsNext(s)) return -1;
    }
    return s->blk[s->bi][s->bo++];
}

static unsigned SsU16(Sst *s)
{
    int a = SsByte(s), b = SsByte(s);
    if (a < 0 || b < 0) return 0xFFFF;
    return (unsigned)a | ((unsigned)b << 8);
}

static unsigned long SsU32(Sst *s)
{
    unsigned long v = 0;
    for (int i = 0; i < 4; i++)
    {
        int b = SsByte(s);
        if (b < 0) return 0xFFFFFFFFul;
        v |= (unsigned long)(unsigned char)b << (i * 8);
    }
    return v;
}

/* 读一个 XLUnicodeRichExtendedString，返回 malloc 的宽字符串 */
static wchar_t *SsString(Sst *s)
{
    unsigned cch = SsU16(s);
    int grbit = SsByte(s);
    if (grbit < 0 || cch == 0xFFFF) return NULL;
    int high = grbit & 1;
    int ext = (grbit >> 2) & 1;
    int rich = (grbit >> 3) & 1;
    unsigned cRun = rich ? SsU16(s) : 0;
    unsigned long cbExt = ext ? SsU32(s) : 0;
    if (cch > 32767) return NULL;

    wchar_t *buf = (wchar_t *)malloc(sizeof(wchar_t) * ((size_t)cch + 1));
    if (!buf) return NULL;

    for (unsigned i = 0; i < cch; i++)
    {
        if (s->bo >= s->bsz[s->bi])
        {
            if (!SsNext(s)) { free(buf); return NULL; }
            int f = SsByte(s);          /* 跨块后第一字节是新的压缩标志 */
            if (f < 0) { free(buf); return NULL; }
            high = f & 1;
        }
        if (high)
        {
            int lo = SsByte(s), hi = SsByte(s);
            if (lo < 0 || hi < 0) { free(buf); return NULL; }
            buf[i] = (wchar_t)((unsigned)lo | ((unsigned)hi << 8));
        }
        else
        {
            int b = SsByte(s);
            if (b < 0) { free(buf); return NULL; }
            buf[i] = Cp((unsigned char)b);
        }
    }
    buf[cch] = 0;

    /* 富文本 run 与扩展段只跳过 */
    for (unsigned long k = 0; k < (unsigned long)cRun * 4; k++) SsByte(s);
    for (unsigned long k = 0; k < cbExt; k++) SsByte(s);
    return buf;
}

/* ---------- 3.9：批注（NOTE + TXO/CONTINUE） ----------
   一条批注在 BIFF8 里是这样三个记录：
     OBJ      形状对象（这里不用，只要知道有这么个东西）
     TXO      正文头：offset 10 是字符数 cchText，正文在紧随其后的 CONTINUE 里
     NOTE     落点：rw, col, grbit, idObj, cch, [标志字节 + 写批注的人]
   人写在 NOTE 里，正文写在 TXO 的 CONTINUE 里，两者靠记录顺序配在一起。 */

int XlsTxoCch(const unsigned char *d, int n)
{
    if (!d || n < 14) return 0;
    int c = (int)Rd16(d + 10);
    return (c < 0 || c > 32767) ? 0 : c;
}

/* 从一段 CONTINUE 里接着读正文：首字节是压缩标志，之后 high ? UTF-16 : 单字节 */
int XlsTxoChunk(const unsigned char *d, int n, wchar_t *out, int cap)
{
    if (!d || n < 1 || cap <= 0) return 0;
    int high = d[0] & 1;
    int q = 1, got = 0;
    while (q < n && got < cap)
    {
        if (high)
        {
            if (q + 1 >= n) break;
            out[got++] = (wchar_t)Rd16(d + q);
            q += 2;
        }
        else out[got++] = Cp(d[q++]);
    }
    return got;
}

/* NOTE 记录：拿单元格与作者，返回作者字符数（-1 = 记录太短） */
int XlsNoteInfo(const unsigned char *d, int n, int *row, int *col, wchar_t *au, int cap)
{
    if (!d || n < 10) return -1;
    if (row) *row = (int)Rd16(d);
    if (col) *col = (int)Rd16(d + 2);
    int cch = (int)Rd16(d + 8);
    if (cch < 0) cch = 0;
    if (cch > cap - 1) cch = cap - 1;
    int high = (n >= 11) ? (d[10] & 1) : 1;
    int q = 11;
    for (int i = 0; i < cch; i++)
    {
        if (high)
        {
            if (q + 1 >= n) { cch = i; break; }
            au[i] = (wchar_t)Rd16(d + q);
            q += 2;
        }
        else
        {
            if (q >= n) { cch = i; break; }
            au[i] = Cp(d[q++]);
        }
    }
    au[cch] = 0;
    return cch;
}

/* 记录内的 XLUnicodeString（LABEL/STRING，不跨记录） */
static wchar_t *RecString(const unsigned char *d, int len, int at, int *used)
{
    if (at + 3 > len) return NULL;
    unsigned cch = Rd16(d + at);
    int grbit = d[at + 2];
    int high = grbit & 1;
    int ext = (grbit >> 2) & 1;
    int rich = (grbit >> 3) & 1;
    int p = at + 3;
    unsigned cRun = 0;
    unsigned long cbExt = 0;
    if (rich) { if (p + 2 > len) return NULL; cRun = Rd16(d + p); p += 2; }
    if (ext) { if (p + 4 > len) return NULL; cbExt = Rd32(d + p); p += 4; }

    int need = (int)cch * (high ? 2 : 1);
    if (p + need > len) return NULL;
    wchar_t *buf = (wchar_t *)malloc(sizeof(wchar_t) * ((size_t)cch + 1));
    if (!buf) return NULL;
    for (unsigned i = 0; i < cch; i++)
        buf[i] = high ? (wchar_t)Rd16(d + p + i * 2) : Cp(d[p + i]);
    buf[cch] = 0;
    int tail = (int)((unsigned long)cRun * 4 + cbExt);
    if (used) *used = p + need + tail - at;
    return buf;
}

static double RkValue(unsigned rk)
{
    double v;
    if (rk & 2)
    {
        int iv = (int)rk >> 2;        /* 有符号 30 位 */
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

static void PutNum(QRef *s, int r, int c, double v)
{
    wchar_t buf[64];
    QCalcNumStr(v, buf, 64);
    QRefSetCell(s, r, c, buf);
}

/* 在 [p,end) 里扫一条子流，求出最大行列，顺带把 COLINFO 列宽记下 */
typedef struct {
    int maxR, maxC;
    int colw[XLS_MAXCOLS + 1];
} Scan;

static void ScanSheet(const unsigned char *b, int len, Scan *sc)
{
    int p = 0;
    while (p + 4 <= len)
    {
        unsigned t = Rd16(b + p);
        unsigned n = Rd16(b + p + 2);
        if (p + 4 + (int)n > len) break;
        const unsigned char *d = b + p + 4;
        if (t == REC_EOF) break;

        int r = -1, c = -1;
        if (t == REC_LABELSST || t == REC_LABEL || t == REC_RSTRING ||
            t == REC_NUMBER || t == REC_RK || t == REC_FORMULA || t == REC_BOOLERR)
        {
            if (n >= 6) { r = (int)Rd16(d); c = (int)Rd16(d + 2); }
        }
        else if (t == REC_MULRK && n >= 6)
        {
            r = (int)Rd16(d);
            int c1 = (int)Rd16(d + 2);
            int c2 = (int)Rd16(d + n - 2);
            c = c2;
            if (c1 > c) c = c1;
        }
        else if (t == REC_DIMENSIONS && n >= 12)
        {
            unsigned rmac = Rd32(d + 4);
            int cmac = (int)Rd16(d + 10);
            if ((int)rmac - 1 > sc->maxR) sc->maxR = (int)rmac - 1;
            if (cmac - 1 > sc->maxC) sc->maxC = cmac - 1;
        }
        else if (t == REC_COLINFO && n >= 8)
        {
            int c0 = (int)Rd16(d), c1 = (int)Rd16(d + 2);
            int w = (int)Rd16(d + 4);
            for (int k = c0; k <= c1 && k <= XLS_MAXCOLS; k++)
                if (k >= 0 && w > 0) sc->colw[k] = w;
        }
        if (r > sc->maxR) sc->maxR = r;
        if (c > sc->maxC) sc->maxC = c;
        p += 4 + (int)n;
    }
    if (sc->maxR >= XLS_MAXROWS) sc->maxR = XLS_MAXROWS - 1;
    if (sc->maxC >= XLS_MAXCOLS) sc->maxC = XLS_MAXCOLS - 1;
}

/* 真填内容 */
static void FillSheet(QRef *s, const unsigned char *b, int len, wchar_t **sst, int nsst)
{
    int p = 0;
    int pendR = -1, pendC = -1;  /* FORMULA 的结果是字符串时，等后面的 STRING 回填 */
    /* 3.9：批注正文（TXO 声明字符数，正文在后面的 CONTINUE 里） */
    wchar_t *txoText = NULL;
    int txoCch = 0, txoGot = 0, txoLive = 0;
    while (p + 4 <= len)
    {
        unsigned t = Rd16(b + p);
        unsigned n = Rd16(b + p + 2);
        if (p + 4 + (int)n > len) break;
        const unsigned char *d = b + p + 4;
        if (t == REC_EOF) break;

        if (t == REC_LABELSST && n >= 10)
        {
            int r = (int)Rd16(d), c = (int)Rd16(d + 2);
            unsigned idx = Rd32(d + 6);
            if (idx < (unsigned)nsst && sst[idx]) QRefSetCell(s, r, c, sst[idx]);
        }
        else if ((t == REC_LABEL || t == REC_RSTRING) && n >= 6)
        {
            int r = (int)Rd16(d), c = (int)Rd16(d + 2);
            wchar_t *w = RecString(d, (int)n, 6, NULL);
            if (w) { QRefSetCell(s, r, c, w); free(w); }
        }
        else if (t == REC_NUMBER && n >= 14)
        {
            int r = (int)Rd16(d), c = (int)Rd16(d + 2);
            double v;
            unsigned long long bits = Rd32(d + 6) | ((unsigned long long)Rd32(d + 10) << 32);
            memcpy(&v, &bits, 8);
            PutNum(s, r, c, v);
        }
        else if (t == REC_RK && n >= 10)
        {
            int r = (int)Rd16(d), c = (int)Rd16(d + 2);
            PutNum(s, r, c, RkValue(Rd32(d + 6)));
        }
        else if (t == REC_MULRK && n >= 6)
        {
            int r = (int)Rd16(d);
            int c0 = (int)Rd16(d + 2);
            int cnt = (int)(n - 6) / 6;
            for (int i = 0; i < cnt; i++)
            {
                unsigned rk = Rd32(d + 4 + i * 6 + 2);
                PutNum(s, r, c0 + i, RkValue(rk));
            }
        }
        else if (t == REC_FORMULA && n >= 14)
        {
            int r = (int)Rd16(d), c = (int)Rd16(d + 2);
            const unsigned char *res = d + 6;
            int special = (res[6] == 0xFF && res[7] == 0xFF);
            if (special)
            {
                int kind = res[0];
                if (kind == 0)
                {
                    pendR = r; pendC = c;
                    p += 4 + (int)n;
                    continue;
                }
                else if (kind == 1) { wchar_t w[8]; w[0] = res[2] ? L'真' : L'假'; w[1] = 0; QRefSetCell(s, r, c, res[2] ? L"TRUE" : L"FALSE"); (void)w; }
                else if (kind == 2) { wchar_t w[16]; swprintf(w, 16, L"#ERR%d", (int)res[2]); QRefSetCell(s, r, c, w); }
                /* kind 3 = 空 */
            }
            else
            {
                double v;
                unsigned long long bits = Rd32(res) | ((unsigned long long)Rd32(res + 4) << 32);
                memcpy(&v, &bits, 8);
                PutNum(s, r, c, v);
            }
        }
        else if (t == REC_TXO)
        {
            txoCch = XlsTxoCch(d, (int)n);
            free(txoText);
            txoText = txoCch > 0 ? (wchar_t *)calloc((size_t)txoCch + 1, sizeof(wchar_t)) : NULL;
            txoGot = 0;
            txoLive = 1;
        }
        else if (t == REC_CONTINUE && txoLive && txoText && txoGot < txoCch)
        {
            txoGot += XlsTxoChunk(d, (int)n, txoText + txoGot, txoCch - txoGot);
        }
        else if (t == REC_NOTE && n >= 10)
        {
            int nr = 0, nc = 0;
            wchar_t au[40];
            au[0] = 0;
            XlsNoteInfo(d, (int)n, &nr, &nc, au, 40);
            if (nr >= 0 && nc >= 0)
                QRefCmtAdd(s, nr, nc, au[0] ? au : L"未署名",
                           (txoText && txoGot > 0) ? txoText : L"");
            txoLive = 0;
            txoGot = 0;
            free(txoText);
            txoText = NULL;
        }
        else if (t == REC_STRING && n >= 3)
        {
            wchar_t *w = RecString(d, (int)n, 0, NULL);
            if (w)
            {
                if (pendR >= 0 && pendC >= 0) QRefSetCell(s, pendR, pendC, w);
                pendR = pendC = -1;
                free(w);
            }
        }
        else if (t == REC_BOOLERR && n >= 8)
        {
            int r = (int)Rd16(d), c = (int)Rd16(d + 2);
            if (d[7]) { wchar_t w[16]; swprintf(w, 16, L"#ERR%d", (int)d[6]); QRefSetCell(s, r, c, w); }
            else QRefSetCell(s, r, c, d[6] ? L"TRUE" : L"FALSE");
        }
        else if (t == REC_ROW && n >= 16)
        {
            /* 4.3：行高（miyRw 以 1/20 点计，换算成 px 交给模型） */
            int rw0 = (int)Rd16(d);
            int miy = (int)Rd16(d + 6);
            if (rw0 >= 0 && rw0 < XLS_MAXROWS && miy > 0)
            {
                int px = miy / 15;
                if (px < QREF_ROWH) px = QREF_ROWH;
                if (px > 600) px = 600;
                QRefSetRowH(s, rw0, px);
            }
        }
        else if (t == REC_PANE && n >= 6)
        {
            /* 4.2：PANE 的 x/y 就是冻结的列数/行数 */
            int fx = (int)Rd16(d), fy = (int)Rd16(d + 2);
            if (fx < 0) fx = 0;
            if (fy < 0) fy = 0;
            if (fx > QREF_MAXCOL) fx = QREF_MAXCOL;
            s->frzR = fy;
            s->frzC = fx;
        }
        else if (t == REC_MERGED && n >= 2)
        {
            int cnt = (int)Rd16(d);
            for (int i = 0; i < cnt; i++)
            {
                int q = 2 + i * 8;
                if (q + 8 > (int)n) break;
                QRefAddMerge(s, (int)Rd16(d + q), (int)Rd16(d + q + 2),
                                (int)Rd16(d + q + 4), (int)Rd16(d + q + 6));
            }
        }
        p += 4 + (int)n;
    }
    free(txoText);
    txoText = NULL;
}

int XlsLoad(QRef *s, const unsigned char *wb, int len)
{
    if (!XlsProbe(wb, len)) return 0;

    /* ---- 全局区：BOUNDSHEET + SST ---- */
    typedef struct { unsigned off; wchar_t name[32]; int hidden; } Bs;
    Bs bs[64];
    int nbs = 0;

    wchar_t **sst = NULL;
    int nsst = 0;

    int p = 0;
    while (p + 4 <= len)
    {
        unsigned t = Rd16(wb + p);
        unsigned n = Rd16(wb + p + 2);
        if (p + 4 + (int)n > len) break;
        const unsigned char *d = wb + p + 4;

        if (t == REC_EOF) break;

        if (t == REC_BOUNDSHEET && n >= 8 && nbs < 64)
        {
            bs[nbs].off = Rd32(d);
            bs[nbs].hidden = d[4] & 3;
            int cch = d[6];
            int high = d[7] & 1;
            int k = 0;
            for (int i = 0; i < cch && k < 31; i++)
                bs[nbs].name[k++] = high ? (wchar_t)Rd16(d + 8 + i * 2) : Cp(d[8 + i]);
            bs[nbs].name[k] = 0;
            nbs++;
        }
        else if (t == REC_SST)
        {
            /* 收集 SST 本体 + 紧跟的 CONTINUE 块 */
            Sst st;
            memset(&st, 0, sizeof(st));
            st.blk[0] = d; st.bsz[0] = (int)n; st.nblk = 1;
            int q = p + 4 + (int)n;
            while (q + 4 <= len && Rd16(wb + q) == REC_CONTINUE && st.nblk < 256)
            {
                unsigned cn = Rd16(wb + q + 2);
                if (q + 4 + (int)cn > len) break;
                st.blk[st.nblk] = wb + q + 4;
                st.bsz[st.nblk] = (int)cn;
                st.nblk++;
                q += 4 + (int)cn;
            }
            /* 头部：总数(4) + 唯一数(4) */
            st.bi = 0; st.bo = 0;
            SsU32(&st); SsU32(&st);
            int uniq = (int)Rd32(d + 4);
            if (uniq < 0) uniq = 0;
            if (uniq > 65535) uniq = 65535;
            sst = (wchar_t **)calloc((size_t)uniq + 1, sizeof(wchar_t *));
            if (sst)
            {
                for (int i = 0; i < uniq; i++)
                {
                    wchar_t *w = SsString(&st);
                    if (!w) break;
                    sst[i] = w;
                    nsst = i + 1;
                }
            }
            p = q;
            continue;
        }
        p += 4 + (int)n;
    }

    if (nbs <= 0) { goto done; }

    /* ---- 逐表 ---- */
    QRefInit(s);
    int firstSheet = 1;

    for (int i = 0; i < nbs; i++)
    {
        if (bs[i].off == 0 || (int)bs[i].off + 4 > len) continue;
        int sl = len - (int)bs[i].off;
        const unsigned char *sb = wb + bs[i].off;
        if (Rd16(sb) != REC_BOF) continue;

        Scan sc;
        memset(&sc, 0, sizeof(sc));
        sc.maxR = 0; sc.maxC = 0;
        ScanSheet(sb, sl, &sc);

        int rows = sc.maxR + 1;
        int cols = sc.maxC + 1;
        if (rows < 8) rows = 8;
        if (cols < 4) cols = 4;
        if (cols > XLS_MAXCOLS) cols = XLS_MAXCOLS;
        if (rows > XLS_MAXROWS) rows = XLS_MAXROWS;

        if (firstSheet)
        {
            QRefReset(s, rows, cols);
            QRefSheetRename(s, 0, bs[i].name[0] ? bs[i].name : L"Sheet1");
            firstSheet = 0;
        }
        else
        {
            int idx = QRefSheetAdd(s, bs[i].name[0] ? bs[i].name : L"Sheet");
            if (idx < 0) continue;
            QRefSheetSelect(s, idx);
            QRefReset(s, rows, cols);
        }
        for (int k = 0; k < cols && k <= XLS_MAXCOLS; k++)
        {
            if (sc.colw[k] > 0)
            {
                int px = sc.colw[k] / 256 * 7 + 5;   /* BIFF 的宽度单位是 1/256 个字符 */
                if (px < 24) px = 24;
                if (px > 400) px = 400;
                s->cw[k] = px;
            }
        }

        FillSheet(s, sb, sl, sst, nsst);
    }

    QRefSheetSelect(s, 0);
    s->cr = s->cc = s->ce = 0;
    s->dirty = 0;   /* 3.9：刚打开的文件不该顶着「未保存」 */

done:
    if (sst)
    {
        for (int i = 0; i < nsst; i++) free(sst[i]);
        free(sst);
    }
    return 1;
}
