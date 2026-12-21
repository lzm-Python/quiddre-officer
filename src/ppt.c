/*
 * ppt.c — PowerPoint 97-2003（.ppt）读取。
 *
 * 整个文件是一个记录树：[ver/inst 2B][type 2B][len 4B]，ver==0xF 的是容器。
 * 一张幻灯片 = 顶层的一个 Slide 容器（type 1006），页里每个形状是 OfficeArt 的
 * SpContainer，形状带文字时里面有 ClientTextbox 容器，文字本体是
 * TextCharsAtom（UTF-16）或 TextBytesAtom（单字节），段落之间用 0x0D 分隔。
 *
 * 1.6 起一个 ClientTextbox = 一个框（1.5 是把全页文字挤成标题 + 正文两个框），
 * 框的位置大小取自同一个 SpContainer 的 ClientAnchor（1/576 英寸），
 * 换算成 960 宽的画布坐标，这样存回时能按原位落回去。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppt.h"
#include "pptp.h"

#define RT_DOCUMENT         1000
#define RT_SLIDE            1006
#define RT_TEXTHEADER       3999
#define RT_TEXTCHARS        4000
#define RT_TEXTBYTES        4008
#define RT_SLIDELISTWITHTEXT 4080
#define RT_CLIENTTEXTBOX    0xF00D   /* 61453：形状的文字客户区 */
#define RT_CLIENTANCHOR     0xF010   /* 61456：形状在页面上的位置 */

static unsigned Rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned long Rd32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8)
         | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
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

/* 页面尺寸（1/576 英寸），PptLoad 开头填一次，供坐标换算用 */
static int g_cx, g_cy, g_cw, g_ch;

static int Sx(long v) { return g_cx > 0 ? (int)(v * g_cw / g_cx) : (int)(v / 6); }
static int Sy(long v) { return g_cy > 0 ? (int)(v * g_ch / g_cy) : (int)(v / 6); }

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
        if (ch == 0x0D) ch = L'\n';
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

/* TextHeaderAtom 的 textType → 大致字号（0 标题 / 1 正文 / 其他） */
static int HeaderPt(const unsigned char *b, int len)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(b + p) & 0xF;
        unsigned type = Rd16(b + p + 2);
        unsigned long rl = Rd32(b + p + 4);
        if (p + 8 + (long)rl > len) break;
        if (type == RT_TEXTHEADER && rl >= 4)
        {
            unsigned t = (unsigned)Rd32(b + p + 8);
            if (t == 0) return 40;      /* 标题 */
            if (t == 1) return 24;      /* 正文 */
            if (t == 2) return 32;      /* 中心标题 */
            if (t == 6) return 18;      /* 副标题 */
            return 20;
        }
        if (ver == 0xF && rl > 0)
        {
            int r = HeaderPt(b + p + 8, (int)rl);
            if (r) return r;
        }
        p += 8 + (int)rl;
    }
    return 0;
}

/* 一页里的一个文本框 */
typedef struct {
    Txt x;
    int ax, ay, aw, ah;
    int has;
    int pt;
} PBox;

typedef struct { int x, y, w, h, has; } Anc;

static Anc ParseAnc(const unsigned char *d, int rl, Anc cur)
{
    if (rl < 8) return cur;
    long l = (short)Rd16(d);
    long t = (short)Rd16(d + 2);
    long r = (short)Rd16(d + 4);
    long b2 = (short)Rd16(d + 6);
    cur.x = Sx(l);
    cur.y = Sy(t);
    cur.w = Sx(r) - cur.x;
    cur.h = Sy(b2) - cur.y;
    if (cur.w < 8) cur.w = 8;
    if (cur.h < 8) cur.h = 8;
    cur.has = 1;
    return cur;
}

static void PushBox(PBox **out, int *nout, int *cap, Txt *x, Anc c, int pt)
{
    if (*nout >= *cap)
    {
        int nc = *cap ? *cap * 2 : 8;
        PBox *t2 = (PBox *)realloc(*out, sizeof(PBox) * (size_t)nc);
        if (!t2) { free(x->t); x->t = NULL; x->len = 0; return; }
        *out = t2; *cap = nc;
    }
    PBox *pb = &(*out)[(*nout)++];
    memset(pb, 0, sizeof(*pb));
    pb->x = *x;
    x->t = NULL; x->len = 0; x->cap = 0;
    pb->ax = c.x; pb->ay = c.y; pb->aw = c.w; pb->ah = c.h; pb->has = c.has;
    pb->pt = pt ? pt : 20;
}

/* 走一张幻灯片：按 ClientTextbox 收文本框，位置取同层的 ClientAnchor */
static void WalkSlide(const unsigned char *b, int len, PBox **out, int *nout, int *cap,
                      int depth, Anc cur)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(b + p) & 0xF;
        unsigned type = Rd16(b + p + 2);
        unsigned long rl = Rd32(b + p + 4);
        if (p + 8 + (long)rl > len) break;
        const unsigned char *dd = b + p + 8;

        if (type == RT_CLIENTANCHOR && rl >= 8)
        {
            cur = ParseAnc(dd, (int)rl, cur);
        }
        else if (type == RT_CLIENTTEXTBOX)
        {
            Txt x;
            memset(&x, 0, sizeof(x));
            GatherAtoms(dd, (int)rl, &x, 0);
            /* 我们保存时会用段落符把容量填满，读回要把末尾空段落去掉 */
            while (x.len > 0 && x.t[x.len - 1] == L'\n') x.t[--x.len] = 0;
            if (x.len > 0) PushBox(out, nout, cap, &x, cur, HeaderPt(dd, (int)rl));
            else free(x.t);
        }
        else if (ver == 0xF && depth < 8)
        {
            WalkSlide(dd, (int)rl, out, nout, cap, depth + 1, cur);
        }
        p += 8 + (int)rl;
    }
}

/* 兜底：页内没有 ClientTextbox 时，直接在整张幻灯片里找文字原子 */
static void WalkSlideFallback(const unsigned char *b, int len, PBox **out, int *nout, int *cap, int depth)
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
            GatherAtoms(b + p, (int)(8 + rl), &x, 1);
            if (x.len > 0)
            {
                Anc c;
                memset(&c, 0, sizeof(c));
                PushBox(out, nout, cap, &x, c, 20);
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

/* 按 ppt 的框重建这一页 */
static void FillPage(QSl *d, int page, PBox *out, int nout)
{
    /* QSlDelBox 不允许删到 0 个，先删到只剩一个再把它清空 */
    while (d->p[page].nb > 1) QSlDelBox(d, page, 0);
    {
        QSlBox *z = &d->p[page].b[0];
        if (z->img) { free(z->img); z->img = NULL; z->imgLen = 0; }
        if (z->raw) { free(z->raw); z->raw = NULL; z->rawLen = 0; }
        QSlSetText(d, page, 0, L"");
        z->kind = 0;
        z->x = 60; z->y = 40; z->w = 840; z->h = 120;
        z->pt = 32; z->bold = 1; z->align = 1;
    }

    for (int i = 0; i < nout; i++)
    {
        int bx = (i == 0) ? 0 : QSlAddBox(d, page);
        if (bx < 0) break;
        QSlSetText(d, page, bx, out[i].x.t ? out[i].x.t : L"");
        QSlBox *b = &d->p[page].b[bx];
        if (out[i].has)
        {
            b->x = out[i].ax; b->y = out[i].ay;
            b->w = out[i].aw; b->h = out[i].ah;
        }
        else
        {
            b->x = 60; b->y = 40 + i * 90; b->w = 840; b->h = 80;
        }
        b->pt = out[i].pt;
        b->bold = out[i].pt >= 32 ? 1 : 0;
        b->align = 0;
    }

    if (nout == 0)
    {
        QSlAddBox(d, page);
        QSlBox *b1 = &d->p[page].b[1];
        b1->x = 60; b1->y = 180; b1->w = 840; b1->h = 320;
        b1->pt = 20; b1->bold = 0; b1->align = 0;
    }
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
            PBox *out = NULL;
            int nout = 0, cap = 0;
            if (*found > 0)
            {
                int np = QSlAddPage(d, d->np - 1);
                if (np >= 0) *page = np;
            }
            Anc c;
            memset(&c, 0, sizeof(c));
            WalkSlide(dd, (int)rl, &out, &nout, &cap, 0, c);
            if (nout == 0) WalkSlideFallback(dd, (int)rl, &out, &nout, &cap, 0);
            FillPage(d, *page, out, nout);
            for (int i = 0; i < nout; i++) free(out[i].x.t);
            free(out);
            (*found)++;
        }
        else if (ver == 0xF && depth < 4 && type == RT_DOCUMENT)
        {
            ScanLevel(d, dd, (int)rl, page, found, depth + 1);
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

    /* 页面尺寸：4:3 给 960×720，16:9 给 960×540，其它按比例 */
    g_cx = g_cy = 0;
    PptPageSize(doc, len, &g_cx, &g_cy);
    g_cw = 960;
    if (g_cx > 0 && g_cy > 0)
    {
        g_ch = (int)((long)960 * g_cy / g_cx);
        if (g_ch < 300 || g_ch > 1400) g_ch = 720;
    }
    else { g_cx = 5760; g_cy = 4320; g_ch = 720; }
    d->w = g_cw;
    d->h = g_ch;

    ScanLevel(d, doc, len, &page, &found, 0);
    if (found == 1 && page == 0 && d->p[0].nb < 2) QSlAddBox(d, 0);

    /* 老文件可能只留 SlideListWithText 大纲：兜底把大纲文字放第一页 */
    if (found == 0)
    {
        Txt x;
        memset(&x, 0, sizeof(x));
        if (FindOutline(doc, len, &x, 0) && x.len > 0)
        {
            PBox pb;
            memset(&pb, 0, sizeof(pb));
            pb.x = x;
            FillPage(d, 0, &pb, 1);
        }
        free(x.t);
    }

    d->cur = 0;
    d->cb = 0;
    d->care = 0;
    return 1;
}
