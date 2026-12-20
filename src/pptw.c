/*
 * pptw.c — PowerPoint 97-2003（.ppt）写入器（纯 C，零第三方库）。
 *
 * 记录头：recVer 低 4 位、recInstance 高 12 位；recVer == 0xF 的是容器。
 * 定位靠 persist directory：UserEditAtom 给出 PersistDirectoryAtom 偏移，
 * 后者把 persistId 映射到流内偏移，Document 的 persistId 固定为 1。
 *
 * 1.5 写出结构（persistId 安排）：
 *   1            PowerPoint Document   DocumentAtom + SlideListWithText×3
 *   2            masters 列表
 *   3            slides 列表
 *   4            MainMaster            SlideAtom + 空绘图容器
 *   5 … 4+n      每张 Slide            SlideAtom + 绘图容器 + ClientTextbox
 *
 * 范围：文字与页序完整存回；母版是最小合法版式；形状按 4:3 满版写。
 *
 * © 2026 Quiddre (LZM). All Rights Reserved.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "pptw.h"
#include "cfbw.h"

#ifdef _WIN32
#include <windows.h>
#endif

/* ---- 记录号 ---- */
#define RT_DOCUMENT          1000
#define RT_DOCUMENTATOM      1001
#define RT_SLIDE             1006
#define RT_SLIDEATOM         1007
#define RT_SLIDEPERSISTATOM  1011
#define RT_MAINMASTER        1016
#define RT_PPDRAWING         1036
#define RT_TEXTHEADER        3999
#define RT_TEXTCHARS         4000
#define RT_SLIDELISTWITHTEXT 4080
#define RT_USEREDITATOM      4085
#define RT_PERSISTDIR        6002
#define RT_DGCONTAINER       0xF002
#define RT_SPGRCONTAINER     0xF003
#define RT_SPCONTAINER       0xF004
#define RT_SOLVERCONTAINER   0xF005
#define RT_FDG               0xF008
#define RT_FSPGR             0xF009
#define RT_FSP               0xF00A
#define RT_CLIENTTEXTBOX     0xF00D

/* 4:3 版面：25.4cm × 19.05cm，1cm = 360000 */
#define SIDE_W 9144000
#define SIDE_H 6858000

enum { PID_DOC = 1, PID_MASTERS, PID_SLIDES, PID_MASTER };

typedef struct { unsigned char *p; int n, cap; } QB;

static void QN(QB *b, int k)
{
    if (b->n + k <= b->cap) return;
    int nc = b->cap ? b->cap * 2 : 4096;
    while (nc < b->n + k) nc *= 2;
    unsigned char *np = (unsigned char *)realloc(b->p, (size_t)nc);
    if (!np) return;
    b->p = np;
    b->cap = nc;
}
static void q8(QB *b, unsigned v) { QN(b, 1); if (b->n < b->cap) b->p[b->n++] = (unsigned char)v; }
static void q16(QB *b, unsigned v)
{
    QN(b, 2);
    if (b->n + 1 < b->cap) { b->p[b->n++] = (unsigned char)v; b->p[b->n++] = (unsigned char)(v >> 8); }
}
static void q32(QB *b, unsigned v)
{
    QN(b, 4);
    if (b->n + 3 < b->cap)
    {
        b->p[b->n++] = (unsigned char)v; b->p[b->n++] = (unsigned char)(v >> 8);
        b->p[b->n++] = (unsigned char)(v >> 16); b->p[b->n++] = (unsigned char)(v >> 24);
    }
}

static int RecHead(QB *b, unsigned type, unsigned inst, int ver)
{
    unsigned rh = (unsigned)(((inst & 0x0FFF) << 4) | (ver & 0xF));
    q16(b, rh);
    q16(b, type);
    q32(b, 0);
    return b->n - 4;
}
static void RecEnd(QB *b, int lenAt)
{
    unsigned v = (unsigned)(b->n - lenAt - 4);
    if (lenAt + 3 < b->cap)
    {
        b->p[lenAt] = (unsigned char)v; b->p[lenAt + 1] = (unsigned char)(v >> 8);
        b->p[lenAt + 2] = (unsigned char)(v >> 16); b->p[lenAt + 3] = (unsigned char)(v >> 24);
    }
}

/* 一页的文字：所有文字框串起来，段间 \r */
static int PageText(const QSl *d, int page, wchar_t *out, int cap)
{
    int n = 0;
    const QSlPage *p;
    if (!out || cap < 2) return 0;
    out[0] = 0;
    if (!d || page < 0 || page >= d->np) return 0;
    p = &d->p[page];
    for (int i = 0; i < p->nb && n < cap - 2; i++)
    {
        const QSlBox *b = &p->b[i];
        if (b->kind != 0 || !b->t) continue;
        if (n) out[n++] = L'\r';
        for (int j = 0; j < b->len && n < cap - 2; j++)
        {
            wchar_t c = b->t[j];
            if (c == L'\n') c = L'\r';
            if (c == 0) continue;
            out[n++] = c;
        }
    }
    while (n > 0 && out[n - 1] == L'\r') n--;
    out[n] = 0;
    return n;
}

/* 空绘图容器 */
static void EmptyDrawing(QB *b)
{
    int pp = RecHead(b, RT_PPDRAWING, 0, 0xF);
    int dg = RecHead(b, RT_DGCONTAINER, 0, 0xF);
    int a = RecHead(b, RT_FDG, 0, 0);
    q32(b, 1024);
    q32(b, 1);
    RecEnd(b, a);
    a = RecHead(b, RT_SPGRCONTAINER, 0, 0xF);
    RecEnd(b, a);
    a = RecHead(b, RT_SOLVERCONTAINER, 0, 0xF);
    RecEnd(b, a);
    RecEnd(b, dg);
    RecEnd(b, pp);
}

/* 一个带文字的形状 */
static void TextShape(QB *b, unsigned spid, const wchar_t *t, int n)
{
    int pp = RecHead(b, RT_PPDRAWING, 0, 0xF);
    int dg = RecHead(b, RT_DGCONTAINER, 0, 0xF);
    int a = RecHead(b, RT_FDG, 0, 0);
    q32(b, spid + 1);
    q32(b, 1);
    RecEnd(b, a);

    int gr = RecHead(b, RT_SPGRCONTAINER, 0, 0xF);
    int sp = RecHead(b, RT_SPCONTAINER, 0, 0xF);

    a = RecHead(b, RT_FSPGR, 0, 0);
    q32(b, 457200);
    q32(b, 457200);
    q32(b, (unsigned)(SIDE_W - 457200));
    q32(b, (unsigned)(SIDE_H - 457200));
    RecEnd(b, a);

    a = RecHead(b, RT_FSP, 0, 0);
    q32(b, spid);
    q32(b, 0x000A00A0);
    RecEnd(b, a);

    int ct = RecHead(b, RT_CLIENTTEXTBOX, 0, 0xF);
    a = RecHead(b, RT_TEXTHEADER, 0, 0);
    q32(b, 6);
    RecEnd(b, a);
    if (n > 0)
    {
        a = RecHead(b, RT_TEXTCHARS, 0, 0);
        for (int j = 0; j < n; j++) q16(b, (unsigned)t[j]);
        RecEnd(b, a);
    }
    RecEnd(b, ct);

    RecEnd(b, sp);
    RecEnd(b, gr);
    a = RecHead(b, RT_SOLVERCONTAINER, 0, 0xF);
    RecEnd(b, a);
    RecEnd(b, dg);
    RecEnd(b, pp);
}

static void SlideAtom(QB *b, unsigned master)
{
    int a = RecHead(b, RT_SLIDEATOM, 0, 2);
    q32(b, 0);
    for (int k = 0; k < 8; k++) q8(b, 0);
    q32(b, master);
    q32(b, 0x00000008);
    q32(b, 0);
    RecEnd(b, a);
}

int PptWrite(const QSl *d, PPTW_PATH path)
{
    QB doc, cur;
    int nslide, i, ok = 0;
    int nPersist, persistDirOff, userEditOff, lenAt;
    int *offs = NULL;
    static wchar_t buf[16384];

    if (!d) return 0;
    nslide = d->np;
    if (nslide < 1) nslide = 1;

    memset(&doc, 0, sizeof(doc));
    memset(&cur, 0, sizeof(cur));

    lenAt = RecHead(&doc, RT_DOCUMENT, 0, 0xF);
    {
        int a = RecHead(&doc, RT_DOCUMENTATOM, 0, 0);
        q32(&doc, SIDE_W);
        q32(&doc, SIDE_H);
        q32(&doc, SIDE_W);
        q32(&doc, SIDE_H);
        q32(&doc, 0);
        q32(&doc, PID_MASTER);
        q32(&doc, 0);
        q16(&doc, 1);
        q16(&doc, 0);
        q16(&doc, 0);
        q16(&doc, 0);
        q16(&doc, 0);
        q16(&doc, 0);
        RecEnd(&doc, a);

        a = RecHead(&doc, RT_SLIDELISTWITHTEXT, 1, 0xF);
        {
            int b2 = RecHead(&doc, RT_SLIDEPERSISTATOM, 0, 0);
            q32(&doc, PID_MASTER);
            q32(&doc, 0);
            q32(&doc, 0);
            q32(&doc, 257);
            q32(&doc, 0);
            RecEnd(&doc, b2);
        }
        RecEnd(&doc, a);

        a = RecHead(&doc, RT_SLIDELISTWITHTEXT, 2, 0xF);
        RecEnd(&doc, a);

        a = RecHead(&doc, RT_SLIDELISTWITHTEXT, 0, 0xF);
        for (i = 0; i < nslide; i++)
        {
            int cn = PageText(d, i, buf, 16384);
            int b2 = RecHead(&doc, RT_SLIDEPERSISTATOM, 0, 0);
            q32(&doc, (unsigned)(PID_MASTER + 1 + i));
            q32(&doc, 0);
            q32(&doc, cn > 0 ? 1u : 0u);
            q32(&doc, (unsigned)(256 + i));
            q32(&doc, 0);
            RecEnd(&doc, b2);
            if (cn > 0)
            {
                b2 = RecHead(&doc, RT_TEXTHEADER, 0, 0);
                q32(&doc, 6);
                RecEnd(&doc, b2);
                b2 = RecHead(&doc, RT_TEXTCHARS, 0, 0);
                for (int j = 0; j < cn; j++) q16(&doc, (unsigned)buf[j]);
                RecEnd(&doc, b2);
            }
        }
        RecEnd(&doc, a);
    }
    RecEnd(&doc, lenAt);

    lenAt = RecHead(&doc, RT_MAINMASTER, 0, 0xF);
    SlideAtom(&doc, 0);
    EmptyDrawing(&doc);
    RecEnd(&doc, lenAt);

    for (i = 0; i < nslide; i++)
    {
        int cn = PageText(d, i, buf, 16384);
        lenAt = RecHead(&doc, RT_SLIDE, 0, 0xF);
        SlideAtom(&doc, PID_MASTER);
        if (cn > 0) TextShape(&doc, (unsigned)(1024 + i), buf, cn);
        else EmptyDrawing(&doc);
        RecEnd(&doc, lenAt);
    }

    nPersist = PID_MASTER + nslide;
    offs = (int *)calloc((size_t)nPersist + 2, sizeof(int));
    if (!offs) { free(doc.p); free(cur.p); return 0; }
    for (i = 0; i <= nPersist + 1; i++) offs[i] = -1;

    persistDirOff = doc.n;
    {
        int a = RecHead(&doc, RT_PERSISTDIR, 0, 0);
        q32(&doc, 0x00700001);              /* persistId 1（Document 隐含在偏移 0） */
        q32(&doc, 0);                       /* 保留字段，恒 0；项数由记录长度决定 */
        for (i = PID_DOC + 1; i <= nPersist; i++) q32(&doc, 0);
        RecEnd(&doc, a);
    }

    {
        int pos = 0, nSlides = 0, nML = 0, nSL = 0;
        /* 顶层：Document 自己、MainMaster、各页 Slide */
        while (pos + 8 <= doc.n)
        {
            unsigned rh = (unsigned)doc.p[pos] | ((unsigned)doc.p[pos + 1] << 8);
            unsigned type = (unsigned)doc.p[pos + 2] | ((unsigned)doc.p[pos + 3] << 8);
            unsigned len = (unsigned)doc.p[pos + 4] | ((unsigned)doc.p[pos + 5] << 8)
                         | ((unsigned)doc.p[pos + 6] << 16) | ((unsigned)doc.p[pos + 7] << 24);
            unsigned ver = rh & 0xF;
            if (type == RT_DOCUMENT && ver == 0xF) offs[PID_DOC] = pos;
            else if (type == RT_MAINMASTER && ver == 0xF) offs[PID_MASTER] = pos;
            else if (type == RT_SLIDE && ver == 0xF && nSlides < nslide)
            {
                offs[PID_MASTER + 1 + nSlides] = pos;
                nSlides++;
            }
            if (len > (unsigned)doc.n) break;
            pos += 8 + (int)len;
        }
        /* Document 内部：两个 SlideListWithText 的偏移（persist 要指到记录头） */
        if (offs[PID_DOC] >= 0)
        {
            int base = offs[PID_DOC] + 8;
            int end = offs[PID_DOC] + 8 + (int)((unsigned)doc.p[offs[PID_DOC] + 4]
                    | ((unsigned)doc.p[offs[PID_DOC] + 5] << 8)
                    | ((unsigned)doc.p[offs[PID_DOC] + 6] << 16)
                    | ((unsigned)doc.p[offs[PID_DOC] + 7] << 24));
            int q = base;
            while (q + 8 <= end && q + 8 <= doc.n)
            {
                unsigned rh = (unsigned)doc.p[q] | ((unsigned)doc.p[q + 1] << 8);
                unsigned type = (unsigned)doc.p[q + 2] | ((unsigned)doc.p[q + 3] << 8);
                unsigned len = (unsigned)doc.p[q + 4] | ((unsigned)doc.p[q + 5] << 8)
                             | ((unsigned)doc.p[q + 6] << 16) | ((unsigned)doc.p[q + 7] << 24);
                unsigned inst = (rh >> 4) & 0x0FFF;
                if (type == RT_SLIDELISTWITHTEXT && inst == 1 && !nML) { offs[PID_MASTERS] = q; nML = 1; }
                else if (type == RT_SLIDELISTWITHTEXT && inst == 0 && !nSL) { offs[PID_SLIDES] = q; nSL = 1; }
                if (len > (unsigned)doc.n) break;
                q += 8 + (int)len;
            }
        }
        {
            int at = persistDirOff + 8 + 8;
            for (i = PID_DOC + 1; i <= nPersist; i++)
            {
                unsigned v = (unsigned)(offs[i] < 0 ? 0 : offs[i]);
                if (at + 3 < doc.cap)
                {
                    doc.p[at] = (unsigned char)v; doc.p[at + 1] = (unsigned char)(v >> 8);
                    doc.p[at + 2] = (unsigned char)(v >> 16); doc.p[at + 3] = (unsigned char)(v >> 24);
                }
                at += 4;
            }
        }
    }

    userEditOff = doc.n;
    {
        int a = RecHead(&doc, RT_USEREDITATOM, 0, 0);
        q32(&doc, 256);
        q16(&doc, 0);
        q8(&doc, 0);
        q8(&doc, 3);
        q32(&doc, 0);
        q32(&doc, (unsigned)persistDirOff);
        q32(&doc, PID_DOC);
        q32(&doc, (unsigned)(nPersist + 1));
        q16(&doc, 0);
        q16(&doc, 0);
        RecEnd(&doc, a);
    }

    q32(&cur, 0xE391C05F);
    q32(&cur, (unsigned)userEditOff);
    q16(&cur, 0);
    q16(&cur, 0x03F4);
    q8(&cur, 3);
    q8(&cur, 0);
    q16(&cur, 0);

    {
        CfbW *w = CfbWNew();
        if (w)
        {
            CfbWAdd(w, L"PowerPoint Document", doc.p, doc.n);
            CfbWAdd(w, L"Current User", cur.p, cur.n);
            ok = CfbWSave(w, path);
            CfbWFree(w);
        }
    }

    free(offs);
    free(doc.p);
    free(cur.p);
    return ok;
}
