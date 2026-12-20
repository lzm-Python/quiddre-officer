/*
 * ppt.c — PowerPoint 97-2003（.ppt）只读。
 *
 * 整个文件是一个记录树：[ver/inst 2B][type 2B][len 4B]，ver==0xF 的是容器。
 * 一张幻灯片 = 顶层的一个 Slide 容器（type 1006），页里每个形状是 OfficeArt 的
 * SpContainer，形状带文字时里面有个 ClientTextbox 容器（type 0xFBF9=64505? 见下），
 * 文字本体是 TextCharsAtom（UTF-16）或 TextBytesAtom（单字节）。
 * 一条 TextCharsAtom = 一个文本框的文字，段落之间用 0x0D 分隔。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppt.h"

#define RT_DOCUMENT         1000
#define RT_SLIDE            1006
#define RT_TEXTHEADER       3999
#define RT_TEXTCHARS        4000
#define RT_TEXTBYTES        4008
#define RT_SLIDELISTWITHTEXT 4080
#define RT_CLIENTTEXTBOX    0xF00D   /* 61453：形状的文字客户区 */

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

int PptProbe(const unsigned char *doc, int len)
{
    if (!doc || len < 8) return 0;
    unsigned type = Rd16(doc + 2);
    return type == 1000 || type == RT_SLIDE;
}

/* ---------- 一条文本框的文字累积器 ---------- */
typedef struct {
    wchar_t *t;
    int len, cap;
} Txt;

static void TxtAdd(Txt *x, const wchar_t *s, int n)
{
    if (n <= 0) return;
    if (x->len + n + 2 > x->cap)
    {
        int nc = x->cap ? x->cap : 64;
        while (nc < x->len + n + 2) nc *= 2;
        wchar_t *p = (wchar_t *)realloc(x->t, sizeof(wchar_t) * (size_t)nc);
        if (!p) return;
        x->t = p; x->cap = nc;
    }
    if (x->len > 0) x->t[x->len++] = L'\n';
    for (int i = 0; i < n; i++)
    {
        wchar_t ch = s[i];
        if (ch == 0x0B) ch = L'\n';
        if (ch == 0x0D) ch = L'\n';   /* 1.5：段落符要落在模型里，否则整框挤成一行 */
        if (ch == 0x0C) continue;
        if (ch == 0) continue;
        x->t[x->len++] = ch;
    }
    x->t[x->len] = 0;
}

/* 在一个容器里按顺序把 TextChars/TextBytes 收进 Txt */
static void GatherAtoms(const unsigned char *b, int len, Txt *x, int depth)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(b + p) & 0xF;
        unsigned type = Rd16(b + p + 2);
        unsigned long rl = Rd32(b + p + 4);
        if (p + 8 + (long)rl > len) break;
        const unsigned char *d = b + p + 8;

        if (type == RT_TEXTCHARS && rl >= 2)
        {
            int n = (int)(rl / 2);
            wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * ((size_t)n + 1));
            if (w)
            {
                for (int i = 0; i < n; i++) w[i] = (wchar_t)Rd16(d + i * 2);
                w[n] = 0;
                TxtAdd(x, w, n);
                free(w);
            }
        }
        else if (type == RT_TEXTBYTES && rl >= 1)
        {
            int n = (int)rl;
            wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * ((size_t)n + 1));
            if (w)
            {
                for (int i = 0; i < n; i++) w[i] = Cp(d[i]);
                w[n] = 0;
                TxtAdd(x, w, n);
                free(w);
            }
        }
        else if (ver == 0xF && depth < 6)
        {
            GatherAtoms(d, (int)rl, x, depth + 1);
        }
        p += 8 + (int)rl;
    }
}

/* 走一张幻灯片：按 ClientTextbox 收集文本框；一个都没有就全页扫一遍 */
static void WalkSlide(const unsigned char *b, int len, QSl *d, int page, int depth,
                      Txt **out, int *nout, int *cap)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(b + p) & 0xF;
        unsigned type = Rd16(b + p + 2);
        unsigned long rl = Rd32(b + p + 4);
        if (p + 8 + (long)rl > len) break;
        const unsigned char *dd = b + p + 8;

        if (type == RT_CLIENTTEXTBOX)
        {
            Txt x;
            memset(&x, 0, sizeof(x));
            GatherAtoms(dd, (int)rl, &x, 0);
            if (x.len > 0)
            {
                if (*nout >= *cap)
                {
                    int nc = *cap ? *cap * 2 : 8;
                    Txt *t2 = (Txt *)realloc(*out, sizeof(Txt) * (size_t)nc);
                    if (t2) { *out = t2; *cap = nc; }
                }
                if (*nout < *cap) (*out)[(*nout)++] = x;
                else { free(x.t); }
            }
            else free(x.t);
        }
        else if (ver == 0xF && depth < 8)
        {
            WalkSlide(dd, (int)rl, d, page, depth + 1, out, nout, cap);
        }
        p += 8 + (int)rl;
    }
}

/* 兜底：页内没有 ClientTextbox 时，直接在整张幻灯片里找文字原子 */
static void WalkSlideFallback(const unsigned char *b, int len, Txt **out, int *nout, int *cap, int depth)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(b + p) & 0xF;
        unsigned type = Rd16(b + p + 2);
        unsigned long rl = Rd32(b + p + 4);
        if (p + 8 + (long)rl > len) break;
        const unsigned char *dd = b + p + 8;

        if (type == RT_TEXTCHARS || type == RT_TEXTBYTES)
        {
            Txt x;
            memset(&x, 0, sizeof(x));
            GatherAtoms(b + p, (int)(8 + rl), &x, 1);   /* 只取这一条 */
            if (x.len > 0)
            {
                if (*nout >= *cap)
                {
                    int nc = *cap ? *cap * 2 : 8;
                    Txt *t2 = (Txt *)realloc(*out, sizeof(Txt) * (size_t)nc);
                    if (t2) { *out = t2; *cap = nc; }
                }
                if (*nout < *cap) (*out)[(*nout)++] = x;
                else free(x.t);
            }
            else free(x.t);
        }
        else if (ver == 0xF && depth < 8)
        {
            WalkSlideFallback(dd, (int)rl, out, nout, cap, depth + 1);
        }
        p += 8 + (int)rl;
    }
}

static void FillPage(QSl *d, int page, Txt *out, int nout)
{
    while (d->p[page].nb < 2) QSlAddBox(d, page);
    if (nout <= 0) return;

    /* 第一个框当标题，第二框当正文，多的依次追加到第二框 */
    if (nout == 1 && out[0].t)
    {
        int k = 0;
        while (out[0].t[k] && out[0].t[k] != L'\n') k++;
        if (out[0].t[k] == L'\n')
        {
            /* 1.5：存回后一页只有一条文字槽，首行当标题、其余落正文 */
            wchar_t *t1 = (wchar_t *)malloc(sizeof(wchar_t) * ((size_t)k + 2));
            if (t1)
            {
                for (int i = 0; i < k; i++) t1[i] = out[0].t[i];
                t1[k] = 0;
                QSlSetText(d, page, 0, t1);
                QSlSetText(d, page, 1, out[0].t + k + 1);
                free(t1);
            }
            else QSlSetText(d, page, 0, out[0].t);
        }
        else QSlSetText(d, page, 0, out[0].t);
    }
    else QSlSetText(d, page, 0, out[0].t ? out[0].t : L"");
    if (nout > 1)
    {
        int total = 0;
        for (int i = 1; i < nout; i++) total += out[i].len + 1;
        wchar_t *m = (wchar_t *)malloc(sizeof(wchar_t) * ((size_t)total + 2));
        if (m)
        {
            int k = 0;
            for (int i = 1; i < nout; i++)
            {
                if (i > 1) m[k++] = L'\n';
                for (int j = 0; j < out[i].len; j++) m[k++] = out[i].t[j];
            }
            m[k] = 0;
            QSlSetText(d, page, 1, m);
            free(m);
        }
    }

    QSlBox *b0 = &d->p[page].b[0];
    b0->x = 60; b0->y = 40; b0->w = 840; b0->h = 120;
    b0->pt = 32; b0->bold = 1; b0->align = 1;
    QSlBox *b1 = &d->p[page].b[1];
    b1->x = 60; b1->y = 180; b1->w = 840; b1->h = 320;
    b1->pt = 20; b1->bold = 0; b1->align = 0;
}

/* 一层记录里捡 Slide；遇到 Document 容器就进去继续找（真实 .ppt 都嵌一层） */
static void ScanLevel(QSl *d, const unsigned char *b, int len, int *page, int *found, int depth)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(b + p) & 0xF;
        unsigned type = Rd16(b + p + 2);
        unsigned long rl = Rd32(b + p + 4);
        if (p + 8 + (long)rl > len) break;
        const unsigned char *dd = b + p + 8;

        if (type == RT_SLIDE && ver == 0xF)
        {
            Txt *out = NULL;
            int nout = 0, cap = 0;
            if (*found > 0)
            {
                int np = QSlAddPage(d, d->np - 1);
                if (np >= 0) *page = np;
            }
            WalkSlide(dd, (int)rl, d, *page, 0, &out, &nout, &cap);
            if (nout == 0) WalkSlideFallback(dd, (int)rl, &out, &nout, &cap, 0);
            FillPage(d, *page, out, nout);
            for (int i = 0; i < nout; i++) free(out[i].t);
            free(out);
            (*found)++;
        }
        else if (ver == 0xF && depth < 4
                 && (type == RT_DOCUMENT || type == RT_SLIDELISTWITHTEXT))
        {
            /* Document 容器：进去找 Slide。列表容器不进去，避免重复计数 */
            if (type == RT_DOCUMENT) ScanLevel(d, dd, (int)rl, page, found, depth + 1);
        }
        p += 8 + (int)rl;
    }
}

/* 递归找第一个 SlideListWithText 的文字（兜底用） */
static int FindOutline(const unsigned char *b, int len, Txt *out, int depth)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(b + p) & 0xF;
        unsigned type = Rd16(b + p + 2);
        unsigned long rl = Rd32(b + p + 4);
        if (p + 8 + (long)rl > len) break;
        if (type == RT_SLIDELISTWITHTEXT)
        {
            GatherAtoms(b + p + 8, (int)rl, out, 0);
            if (out->len > 0) return 1;
        }
        else if (ver == 0xF && type == RT_DOCUMENT && depth < 4)
        {
            if (FindOutline(b + p + 8, (int)rl, out, depth + 1)) return 1;
        }
        p += 8 + (int)rl;
    }
    return 0;
}

int PptLoad(QSl *d, const unsigned char *doc, int len)
{
    if (!PptProbe(doc, len)) return 0;

    int page = 0;
    int found = 0;

    ScanLevel(d, doc, len, &page, &found, 0);
    if (found == 1 && page == 0 && d->p[0].nb < 2) QSlAddBox(d, 0);

    /* 老文件可能只留 SlideListWithText 大纲：兜底把大纲文字放第一页 */
    if (found == 0)
    {
        Txt x;
        memset(&x, 0, sizeof(x));
        if (FindOutline(doc, len, &x, 0) && x.len > 0) FillPage(d, 0, &x, 1);
        free(x.t);
    }

    d->cur = 0;
    d->cb = 0;
    d->care = 0;
    return 1;
}
