/*
 * pptp.c — PowerPoint 97-2003（.ppt）编辑式回写。
 *
 * 思路：打开时不碰原始字节，只把「每段文字在 PowerPoint Document 流里的位置」
 * 记下来；存回时按位置替换文字，其它字节（母版、图片、色块、位置、字号、
 * 动画、ColorScheme…）一个不动，所以版式天然不丢。
 *
 * 换长度会牵动三类东西，必须一起改：
 *   1. 祖先容器的 len（ClientTextbox / SpContainer / SpgrContainer /
 *      DgContainer / PPDrawing / Slide / Document …）
 *   2. StyleTextPropAtom 头上的 cch（字符数），只改第一个 DWORD
 *   3. 流末尾 PersistDirectoryAtom 里 11 个流内绝对偏移，
 *      以及 UserEditAtom 里的 offsetPersistDirectory
 * 偏移一律用 shift(P) = Σ_{记录在 P 之前的槽的 delta} 换算。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pptp.h"
#include "cfb.h"
#include "cfbw.h"

#define RT_DOCUMENT      1000
#define RT_DOCUMENTATOM  1001
#define RT_SLIDE         1006
#define RT_STYLETEXT     4001
#define RT_TEXTRULER     4010
#define RT_TEXTCHARS     4000
#define RT_TEXTBYTES     4008
#define RT_USEREDIT      4085
#define RT_PERSISTDIR    6002
#define RT_CLIENTTEXTBOX 0xF00D
#define RT_CLIENTANCHOR  0xF010

#define PSL_CAP 512   /* 每个文字槽预留的字符容量 */

static unsigned Rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned long Rd32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8)
         | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}
static void Wr16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void Wr32(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

/* ---------------- 槽表 ---------------- */

static PSlot g_ps[PSL_MAX];
static int g_nps;

void PptSlotFree(void) { g_nps = 0; }
int PptSlotCount(void) { return g_nps; }
const PSlot *PptSlotAt(int i) { return (i >= 0 && i < g_nps) ? &g_ps[i] : NULL; }

static int g_curPage, g_curBox;
static int g_ancStack[PSL_MAXANC], g_ancN;
static int g_pageOff[QSL_MAXPAGE];   /* 1.8：每页 Slide 记录头在流里的偏移 */
static int g_npage;

/* 入栈时同时记进槽的祖先表（s 为空表示这一层不属于某个槽） */
static void AncPush(PSlot *s, int off)
{
    if (g_ancN < PSL_MAXANC) g_ancStack[g_ancN++] = off;
    if (s && s->nanc < PSL_MAXANC) s->anc[s->nanc++] = off;
}
static void AncPop(void) { if (g_ancN > 0) g_ancN--; }

/* 在一个 ClientTextbox 里收原子（递归子容器） */
static void ColAtoms(const unsigned char *base, const unsigned char *b, int len,
                     int depth, PSlot *s)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(b + p) & 0xF;
        unsigned type = Rd16(b + p + 2);
        unsigned long rl = Rd32(b + p + 4);
        if (p + 8 + (long)rl > len) break;

        if (type == RT_TEXTCHARS || type == RT_TEXTBYTES)
        {
            int off = (int)(b + p - base);
            int ch = (type == RT_TEXTCHARS) ? (int)(rl / 2) : (int)rl;
            if (s->kind == 0) { s->off = off; s->kind = (int)type; s->chars = ch; }
            else
            {
                if (s->nExtra < PSL_MAXEXTRA) s->extra[s->nExtra++] = off;
                s->chars += ch;
            }
        }
        else if (type == RT_STYLETEXT)
        {
            s->styOff = (int)(b + p - base);
        }
        else if (type == RT_TEXTRULER)
        {
            s->ruOff = (int)(b + p - base);
        }
        else if (ver == 0xF && depth < 6)
        {
            AncPush(s, (int)(b + p - base));
            ColAtoms(base, b + p + 8, (int)rl, depth + 1, s);
            AncPop();
        }
        p += 8 + (int)rl;
    }
}

static void ColBox(const unsigned char *base, const unsigned char *hdr, int hlen)
{
    if (g_nps >= PSL_MAX) return;
    PSlot s;
    memset(&s, 0, sizeof(s));
    s.styOff = -1;
    s.ruOff = -1;
    s.acOff = -1;
    s.page = g_curPage;
    s.box = g_curBox;
    s.nanc = 0;
    for (int i = 0; i < g_ancN && i < PSL_MAXANC; i++) s.anc[s.nanc++] = g_ancStack[i];

    ColAtoms(base, hdr + 8, hlen - 8, 0, &s);

    /* 1.7：ClientAnchor 挂在 SpContainer 下（ClientTextbox 的兄弟），
       不在 ClientTextbox 里面，所以用祖先链倒数第二层（SpContainer）扫一遍 */
    if (s.nanc >= 2)
    {
        int sp = s.anc[s.nanc - 2];
        if (sp >= 0)
        {
            int spLen = (int)Rd32(base + sp + 4);
            int q = 0;
            while (q + 8 <= spLen)
            {
                int t2 = (int)Rd16(base + sp + 8 + q + 2);
                long l2 = (long)Rd32(base + sp + 8 + q + 4);
                if (q + 8 + l2 > spLen) break;
                if (t2 == RT_CLIENTANCHOR && l2 >= 8)
                {
                    s.acOff = sp + 8 + q;
                    const unsigned char *ap = base + s.acOff + 8;
                    for (int k = 0; k < 4; k++) s.ac[k] = (unsigned short)Rd16(ap + k * 2);
                    break;
                }                q += 8 + (int)l2;
            }
        }
    }

    if (s.kind != 0 && s.chars > 0)
    {
        g_ps[g_nps++] = s;
        g_curBox++;
    }
}

/* 一页里按顺序找 ClientTextbox */
static void ColSlide(const unsigned char *base, const unsigned char *b, int len, int depth)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(b + p) & 0xF;
        unsigned type = Rd16(b + p + 2);
        unsigned long rl = Rd32(b + p + 4);
        if (p + 8 + (long)rl > len) break;

        if (type == RT_CLIENTTEXTBOX)
        {
            AncPush(NULL, (int)(b + p - base));
            ColBox(base, b + p, (int)(8 + rl));
            AncPop();
        }
        else if (ver == 0xF && depth < 8)
        {
            AncPush(NULL, (int)(b + p - base));
            ColSlide(base, b + p + 8, (int)rl, depth + 1);
            AncPop();
        }
        p += 8 + (int)rl;
    }
}

static void ColTop(const unsigned char *base, const unsigned char *b, int len, int depth)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(b + p) & 0xF;
        unsigned type = Rd16(b + p + 2);
        unsigned long rl = Rd32(b + p + 4);
        if (p + 8 + (long)rl > len) break;

        if (type == RT_SLIDE && ver == 0xF)
        {
            g_ancN = 0;
            if (g_curPage < QSL_MAXPAGE) g_pageOff[g_curPage] = (int)(b + p - base);
            AncPush(NULL, (int)(b + p - base));
            g_curBox = 0;
            ColSlide(base, b + p + 8, (int)rl, 0);
            g_ancN = 0;
            g_curPage++;
        }
        else if (ver == 0xF && type == RT_DOCUMENT && depth < 2)
        {
            ColTop(base, b + p + 8, (int)rl, depth + 1);
        }
        p += 8 + (int)rl;
    }
}

int PptSlotScan(const unsigned char *doc, int len)
{
    PptSlotFree();
    g_curPage = 0;
    g_curBox = 0;
    g_ancN = 0;
    g_npage = 0;
    if (!doc || len < 8) return 0;
    ColTop(doc, doc, len, 0);
    g_npage = g_curPage;
    return g_nps;
}

void PptPageSize(const unsigned char *doc, int len, int *cx, int *cy)
{
    *cx = 0; *cy = 0;
    if (!doc || len < 16) return;
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned ver = Rd16(doc + p) & 0xF;
        unsigned type = Rd16(doc + p + 2);
        unsigned long rl = Rd32(doc + p + 4);
        if (p + 8 + (long)rl > len) break;
        if (type == RT_DOCUMENTATOM && rl >= 8)
        {
            *cx = (int)Rd32(doc + p + 8);
            *cy = (int)Rd32(doc + p + 12);
            return;
        }
        if (ver == 0xF && type == RT_DOCUMENT)
        {
            /* 往 Document 里再找一层 */
            const unsigned char *b = doc + p + 8;
            int n = (int)rl, q = 0;
            while (q + 8 <= n)
            {
                unsigned t2 = Rd16(b + q + 2);
                unsigned long l2 = Rd32(b + q + 4);
                if (q + 8 + (long)l2 > n) break;
                if (t2 == RT_DOCUMENTATOM && l2 >= 8)
                {
                    *cx = (int)Rd32(b + q + 8);
                    *cy = (int)Rd32(b + q + 12);
                    return;
                }
                q += 8 + (int)l2;
            }
        }
        p += 8 + (int)rl;
    }
}

/* ---------------- 编辑式回写 ---------------- */

/* 平移换算：原流偏移 P → 新流偏移的增量（槽表必须已按 off 升序） */
static const int  *g_ol;
static const long *g_cum;
static int         g_ns;

static long ShiftOf(long P)
{
    long d = 0;
    for (int i = 0; i < g_ns; i++)
    {
        long end = (long)g_ps[i].off + 8 + (long)g_ol[i];
        if (end <= P) d = g_cum[i + 1];
        else break;
    }
    return d;
}

/* 把模型里某框的文字编成 PPT 的 UTF-16 串：段落间 0x0D，末尾也补一个 */
static int BoxToPpt(const QSl *d, int pg, int bx, int kind, unsigned char **out)
{
    *out = NULL;
    if (pg < 0 || pg >= d->np) return 0;
    if (bx < 0 || bx >= d->p[pg].nb) return 0;
    const wchar_t *t = d->p[pg].b[bx].t;
    int n = QSlBoxLen(d, pg, bx);
    if (!t || n < 0) n = 0;

    /* 段落数 + 末尾一个 0x0D */
    unsigned char *buf = (unsigned char *)malloc((size_t)n * 2 + 8);
    if (!buf) return 0;

    int k = 0;
    for (int i = 0; i < n; i++)
    {
        wchar_t ch = t[i];
        if (ch == L'\r') ch = 0x0D;
        if (ch == L'\n') ch = 0x0D;
        if (ch == 0) continue;
        if (kind == RT_TEXTCHARS)
        {
            buf[k * 2] = (unsigned char)(ch & 0xFF);
            buf[k * 2 + 1] = (unsigned char)((ch >> 8) & 0xFF);
        }
        else
        {
            if (ch > 0xFF) ch = '?';
            buf[k] = (unsigned char)ch;
        }
        k++;
    }
    /* 不补末尾 0x0D：原文什么风格就保持什么风格，这样「只读不改就存回」
       能字节级还原，不会因为多一个段落符把整棵树撑大。 */
    *out = buf;
    return k;
}

/* ---------------- 1.8：给已有页补新的文本框 ----------------
 *
 * 1.7 之前只能改已有框。要在一页里多放一个框，必须往形状组里插一个
 * 完整的 SpContainer，而 Escher 容器对「spid 唯一 + FDGG.spidMax 覆盖
 * 全部形状」是硬约束：复用一个旧 spid，LibreOffice 直接拒开文件。
 * 实测三条同时成立才通过：
 *   · 新块分配未占用的 spid
 *   · 该页 FDGG 的 spidMax 抬到新 spid
 *   · Current User 里 offsetToCurrentEdit 跟着平移（见打包那步）
 * 块内容按模板整块复制，只改 spid 与 ClientAnchor，TextChars 全填段落符，
 * 长度保持不变，所以容器 len 只需加「块长 × 个数」。
 */

typedef struct {
    int slide, ppdraw, dg, fdgg, spgr, spgrLen, tpl, tplLen;
} PInfo;

/* 在一页里定位 PPDrawing / DgContainer / FDGG / SpgrContainer / 模板文本框 */
static int ScanPage(const unsigned char *doc, int n, int pg, PInfo *o)
{
    memset(o, 0, sizeof(*o));
    o->slide = o->ppdraw = o->dg = o->fdgg = o->spgr = o->tpl = -1;
    if (pg < 0 || pg >= g_npage) return 0;
    int s = g_pageOff[pg];
    if (s < 0 || s + 8 > n) return 0;
    o->slide = s;
    int sl = (int)Rd32(doc + s + 4);

    int p = s + 8, e = s + 8 + sl;
    while (p + 8 <= e)
    {
        unsigned v = Rd16(doc + p) & 0xF;
        unsigned t = Rd16(doc + p + 2);
        long l = (long)Rd32(doc + p + 4);
        if (p + 8 + l > e) break;
        if (t == 1036 && v == 0xF) { o->ppdraw = p; break; }
        p += 8 + (int)l;
    }
    if (o->ppdraw < 0) return 0;

    int pl = (int)Rd32(doc + o->ppdraw + 4);
    p = o->ppdraw + 8; e = p + pl;
    while (p + 8 <= e)
    {
        unsigned v = Rd16(doc + p) & 0xF;
        unsigned t = Rd16(doc + p + 2);
        long l = (long)Rd32(doc + p + 4);
        if (p + 8 + l > e) break;
        if (t == 0xF002 && v == 0xF) { o->dg = p; break; }
        p += 8 + (int)l;
    }
    if (o->dg < 0) return 0;

    int dl = (int)Rd32(doc + o->dg + 4);
    p = o->dg + 8; e = p + dl;
    while (p + 8 <= e)
    {
        unsigned t = Rd16(doc + p + 2);
        long l = (long)Rd32(doc + p + 4);
        if (p + 8 + l > e) break;
        if (t == 0xF008 && o->fdgg < 0) o->fdgg = p;
        if (t == 0xF003 && o->spgr < 0) { o->spgr = p; o->spgrLen = (int)l; }
        p += 8 + (int)l;
    }
    if (o->spgr < 0) return 0;

    /* 形状组里找模板：第一个含 ClientTextbox 的 SpContainer（跳过组长） */
    p = o->spgr + 8; e = p + o->spgrLen;
    while (p + 8 <= e)
    {
        unsigned t = Rd16(doc + p + 2);
        long l = (long)Rd32(doc + p + 4);
        if (p + 8 + l > e) break;
        if (t == 0xF004)
        {
            int q = p + 8, qe = q + (int)l, has = 0;
            while (q + 8 <= qe)
            {
                unsigned t2 = Rd16(doc + q + 2);
                long l2 = (long)Rd32(doc + q + 4);
                if (q + 8 + l2 > qe) break;
                if (t2 == 0xF00D) { has = 1; break; }
                q += 8 + (int)l2;
            }
            if (has) { o->tpl = p; o->tplLen = (int)l; break; }
        }
        p += 8 + (int)l;
    }
    return (o->tpl >= 0) ? 1 : 0;
}

/* 按模板造一个新文本框：换 spid、换 ClientAnchor、文字全填段落符 */
/* 自由文本框骨架 304 字节：SpContainer 头 + FSP + Opt(256) + ClientAnchor，
   取自 python-pptx 新建文本框转出的 .ppt（没有 ClientData，也就没有母版
   占位符登记）。Opt 里带完整的 fill/line/geometry 默认值。 */
static const unsigned char kFreeBoxHdr[328] = {
    0x0F, 0x00, 0x04, 0xF0, 0xA6, 0x01, 0x00, 0x00, 0x12, 0x00, 0x0A, 0xF0, 0x08, 0x00, 0x00, 0x00,
    0x02, 0x1C, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x83, 0x01, 0x0B, 0xF0, 0x00, 0x01, 0x00, 0x00,
    0x80, 0x00, 0xA4, 0x40, 0x7A, 0x00, 0x81, 0x00, 0x90, 0x5F, 0x01, 0x00, 0x82, 0x00, 0xC8, 0xAF,
    0x00, 0x00, 0x83, 0x00, 0x90, 0x5F, 0x01, 0x00, 0x84, 0x00, 0xC8, 0xAF, 0x00, 0x00, 0x85, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x87, 0x00, 0x00, 0x00, 0x00, 0x00, 0xBF, 0x00, 0x06, 0x00, 0x06, 0x00,
    0x40, 0x01, 0x00, 0x00, 0x00, 0x00, 0x41, 0x01, 0x00, 0x00, 0x00, 0x00, 0x42, 0x01, 0x00, 0x00,
    0x00, 0x00, 0x43, 0x01, 0x00, 0x00, 0x00, 0x00, 0x45, 0xC1, 0x20, 0x00, 0x00, 0x00, 0x46, 0x81,
    0x08, 0x00, 0x00, 0x00, 0x56, 0xC1, 0x20, 0x00, 0x00, 0x00, 0x57, 0xC1, 0x10, 0x00, 0x00, 0x00,
    0xBF, 0x01, 0x00, 0x00, 0x10, 0x00, 0xC0, 0x01, 0x34, 0x65, 0xA4, 0x00, 0xC1, 0x01, 0x00, 0x00,
    0x01, 0x00, 0xC2, 0x01, 0xCB, 0x9A, 0x5B, 0x00, 0xD6, 0x01, 0x02, 0x00, 0x00, 0x00, 0xD7, 0x01,
    0x02, 0x00, 0x00, 0x00, 0xFF, 0x01, 0x00, 0x00, 0x09, 0x00, 0x3F, 0x02, 0x00, 0x00, 0x02, 0x00,
    0x04, 0x00, 0x04, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00,
    0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x80, 0x02, 0x00, 0x00, 0x80, 0x00, 0x00,
    0x00, 0x00, 0x02, 0x00, 0x00, 0x80, 0x04, 0x00, 0x04, 0x00, 0x02, 0x00, 0x00, 0x40, 0x03, 0x00,
    0x01, 0x60, 0x00, 0x80, 0x04, 0x00, 0x04, 0x00, 0x08, 0x00, 0x01, 0x00, 0x5F, 0x0E, 0x01, 0x00,
    0x02, 0x00, 0x01, 0x00, 0xF4, 0x03, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0xF4, 0x03, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x5F, 0x0E, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x10, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x80, 0x02, 0x00, 0x00, 0x80,
    0x00, 0x00, 0x10, 0xF0, 0x08, 0x00, 0x00, 0x00, 0xB3, 0x02, 0x1F, 0x05, 0x61, 0x08, 0x98, 0x03,
    /* ClientData：有它 LO 才把框当普通绘图对象，位置才认 ClientAnchor */
    0x00, 0x00, 0x11, 0xF0, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/* 在已有页新增文本框：自由框骨架 + 自拼文字槽（TextHeader + TextChars）。 */
static unsigned char *MakeBox(const unsigned char *doc, const PInfo *pi,
                              unsigned spid, const QSlBox *bx, int *outLen)
{
    (void)doc; (void)pi;
    int n = 0;
    if (bx && bx->t && bx->len > 0) { n = bx->len; if (n > 200) n = 200; }

    int ctbLen = 12 + (n > 0 ? 8 + n * 2 : 0);
    /* kFreeBoxHdr 自带 8 字节 SpContainer 头，记录长度 = 骨架 + 文字块 - 8 */
    int bl = 328 - 8 + 8 + ctbLen;
    unsigned char *b = (unsigned char *)malloc((size_t)bl + 8);
    if (!b) return NULL;
    memcpy(b, kFreeBoxHdr, 328);
    *outLen = bl;

    Wr32(b + 4, (unsigned)bl);
    Wr32(b + 16, spid);

    Wr16(b + 328, 0x000F);
    Wr16(b + 330, RT_CLIENTTEXTBOX);
    Wr32(b + 332, (unsigned)ctbLen);
    Wr16(b + 336, 0x0000);
    Wr16(b + 338, 3999);
    Wr32(b + 340, 4);
    Wr32(b + 344, 6);
    if (n > 0)
    {
        Wr16(b + 348, 0x0000);
        Wr16(b + 350, RT_TEXTCHARS);
        Wr32(b + 352, (unsigned)(n * 2));
        for (int j = 0; j < n; j++)
        {
            unsigned c = (unsigned)bx->t[j];
            if (c == '\n' || c == '\r') c = 0x0D;
            Wr16(b + 356 + j * 2, c);
        }
    }

    if (bx)
    {
        /* 实测：这类 .ppt 的 ClientAnchor 四项依次是
           (纵座标, 横座标, 纵下沿, 横右沿)，横纵是交叉的。 */
        long l = (long)bx->y * 6, t = (long)bx->x * 6;
        long r = (long)(bx->y + bx->h) * 6, bo = (long)(bx->x + bx->w) * 6;
        if (l < 0) l = 0;
        if (t < 0) t = 0;
        if (r < l) r = l;
        if (bo < t) bo = t;
        if (l > 65535) l = 65535;
        if (t > 65535) t = 65535;
        if (r > 65535) r = 65535;
        if (bo > 65535) bo = 65535;
        Wr16(b + 296, (unsigned)l);
        Wr16(b + 298, (unsigned)t);
        Wr16(b + 300, (unsigned)r);
        Wr16(b + 302, (unsigned)bo);
    }
    return b;
}
/* 文档级 OfficeArtFDGGBlock（0xF006）里的 spidMax：全文档 spid 的发行上限。
   母版、备注页的 spid 都在这个空间里，新形状必须从这里往上发，否则撞号。 */
static int FindDggIn(const unsigned char *doc, int base, int off, int len, int *found)
{
    int p = 0;
    while (p + 8 <= len)
    {
        unsigned v = Rd16(doc + base + off + p);
        unsigned t = Rd16(doc + base + off + p + 2);
        long l = (long)Rd32(doc + base + off + p + 4);
        if (p + 8 + l > len) break;

        if (t == 1035)                     /* PPDrawingGroup */
        {
            int q = off + p + 8, e = q + (int)l, b2 = base;
            int r = 0;
            while (r + 8 <= (int)l)
            {
                unsigned t2 = Rd16(doc + b2 + q + r + 2);
                long l2 = (long)Rd32(doc + b2 + q + r + 4);
                if (r + 8 + l2 > (int)l) break;
                if (t2 == 0xF000)          /* OfficeArtDggContainer */
                {
                    int s2 = q + r + 8, e2 = s2 + (int)l2, z = 0;
                    while (z + 8 <= (int)l2)
                    {
                        unsigned t3 = Rd16(doc + b2 + s2 + z + 2);
                        long l3 = (long)Rd32(doc + b2 + s2 + z + 4);
                        if (z + 8 + l3 > (int)l2) break;
                        if (t3 == 0xF006 && l3 >= 8)
                        {
                            *found = s2 + z;
                            return (int)Rd32(doc + b2 + s2 + z + 8);
                        }
                        z += 8 + (int)l3;
                    }
                }
                r += 8 + (int)l2;
            }
            (void)e;
        }
        if ((v & 0xF) == 0xF)
        {
            int r2 = FindDggIn(doc, base, off + p + 8, (int)l, found);
            if (r2 > 0) return r2;
        }
        p += 8 + (int)l;
    }
    return 0;
}

/* 文档级 OfficeArtFDGGBlock（0xF006）里的 spidMax：全文档 spid 的发行上限。
   母版、备注页的 spid 都在这个空间里，新形状必须从这里往上发，否则撞号。 */
static int FindDocSpid(const unsigned char *doc, int n, int *off)
{
    *off = -1;
    return FindDggIn(doc, 0, 0, n, off);
}

typedef struct { int off, len, pg; unsigned char *b; } GIns;

static int g_gInsAt[QSL_MAXPAGE], g_gInsLen[QSL_MAXPAGE], g_gInsN;

/* 旧偏移 → 新偏移：把 grow 插进去的字节算上（Current User 里存的是旧偏移） */
static long GMapOld(long P)
{
    long d = 0;
    for (int i = 0; i < g_gInsN; i++) if ((long)g_gInsAt[i] <= P) d += g_gInsLen[i];
    return P + d;
}

static long GShift(const GIns *a, int ni, long P)
{
    long d = 0;
    for (int i = 0; i < ni; i++) if ((long)a[i].off <= P) d += a[i].len;
    return d;
}

/* 返回新流（调用方 free 旧的），失败给 NULL */
static unsigned char *PptGrowStream(const unsigned char *doc, int n, const QSl *d, int *outN)
{
    *outN = 0;
    if (g_npage <= 0) return NULL;

    GIns ins[QSL_MAXPAGE];
    int ni = 0;
    unsigned pageMax[QSL_MAXPAGE], pageHas[QSL_MAXPAGE], pageCnt[QSL_MAXPAGE];
    memset(pageMax, 0, sizeof(pageMax));
    memset(pageHas, 0, sizeof(pageHas));
    memset(pageCnt, 0, sizeof(pageCnt));

    /* 全局 spid 从文档级 spidMax 往上发；各页 FDGG 的 spidMax 只作兜底 */
    int docSpidOff = -1;
    unsigned nextSpid = (unsigned)FindDocSpid(doc, n, &docSpidOff);
    for (int pg = 0; pg < g_npage; pg++)
    {
        PInfo pi;
        if (!ScanPage(doc, n, pg, &pi) || pi.fdgg < 0) continue;
        unsigned sm = (unsigned)Rd32(doc + pi.fdgg + 8);
        if (sm > nextSpid) nextSpid = sm;
    }

    long total = 0;
    for (int pg = 0; pg < d->np && pg < g_npage; pg++)
    {
        int cnt = 0;
        for (int i = 0; i < g_nps; i++) if (g_ps[i].page == pg) cnt++;
        int need = d->p[pg].nb - cnt;
        if (need <= 0) continue;

        PInfo pi;
        if (!ScanPage(doc, n, pg, &pi)) goto bad;
        /* 0xF008 payload = spidFirst(csp 在 +8、spidFirst 在 +12)：散落形状的 spid
               必须接在 spidFirst 之后，写成小号会被第三方解析器直接丢弃。 */
        unsigned need0 = pi.fdgg >= 0 ? (unsigned)Rd32(doc + pi.fdgg + 8) : 0;
        int at = pi.spgr + 8 + pi.spgrLen;                  /* 形状组末尾 */
        /* 新框比模板框可能长得多（骨架 + 最长 200 字），按上限给够，别压坏堆 */
        int add = need * (pi.tplLen + 8 + 900);
        unsigned char *blk = (unsigned char *)malloc((size_t)add);
        if (!blk) goto bad;

        int q = 0;
        for (int k = 0; k < need; k++)
        {
            int bl = 0;
            /* spid 用「本页形状数 + 序号」，与同页既有形状连号；
               取全局大号反而与 spidFirst 不匹配，第三方解析器直接拒开 */
            unsigned id = (unsigned)need0 + 1u + (unsigned)k;
            unsigned char *one = MakeBox(doc, &pi, id, &d->p[pg].b[cnt + k], &bl);
            if (!one) { free(blk); goto bad; }
            memcpy(blk + q, one, (size_t)bl + 8);
            q += bl + 8;
            free(one);
            if (id > pageMax[pg]) pageMax[pg] = id;
            pageHas[pg] = 1;
        }
        pageCnt[pg] = (unsigned)need;
        ins[ni].off = at; ins[ni].len = q; ins[ni].pg = pg; ins[ni].b = blk;
        ni++;
        total += q;
    }
    if (ni == 0) return NULL;

    for (int i = 1; i < ni; i++)
        for (int j = i; j > 0 && ins[j - 1].off > ins[j].off; j--)
        { GIns t = ins[j - 1]; ins[j - 1] = ins[j]; ins[j] = t; }

    long cap = (long)n + total;
    unsigned char *out = (unsigned char *)malloc((size_t)cap);
    if (!out) goto bad;

    {
        long p = 0, q2 = 0;
        for (int i = 0; i < ni; i++)
        {
            if (ins[i].off < p || ins[i].off > n) { free(out); goto bad; }
            memcpy(out + q2, doc + p, (size_t)(ins[i].off - p));
            q2 += ins[i].off - p;
            p = ins[i].off;
            memcpy(out + q2, ins[i].b, (size_t)ins[i].len);
            q2 += ins[i].len;
        }
        if (p < n) { memcpy(out + q2, doc + p, (size_t)(n - p)); q2 += n - p; }

        /* 祖先容器 len（由内到外：SpgrContainer → DgContainer → PPDrawing → Slide） */
        for (int i = 0; i < ni; i++)
        {
            PInfo pi;
            if (!ScanPage(doc, n, ins[i].pg, &pi)) continue;
            long ch[4];
            /* 新形状插在 SpgrContainer 之后（组外散落形状），所以绝不能加长组本身：
               组长度一涨，新形状就被包进组里，坐标按组内相对算、又被版式重排。 */
            ch[0] = pi.spgr; ch[1] = pi.dg; ch[2] = pi.ppdraw; ch[3] = pi.slide;
            for (int c = 0; c < 4; c++)
            {
                if (ch[c] < 0) continue;
                long no = ch[c] + GShift(ins, ni, ch[c]);
                if (no < 0 || no + 8 > cap) continue;
                Wr32(out + no + 4, Rd32(doc + ch[c] + 4) + (unsigned long)ins[i].len);
            }
        }

        /* 页级 0xF008 是 FSPGroup（spidFirst + csp），csp 是本容器形状数，
           新增几个形状就加几，绝不能写成 spid。 */
        /* 组外散落形状只被认第一个（实测 LO 直接丢弃其余），所以退回组内插入；
           页级 0xF008 的 csp 是本容器形状数，新增几个就加几。 */
        for (int pg = 0; pg < g_npage; pg++)
        {
            if (!pageHas[pg] || pageCnt[pg] == 0) continue;
            PInfo pi;
            if (!ScanPage(doc, n, pg, &pi) || pi.fdgg < 0) continue;
            long no = pi.fdgg + GShift(ins, ni, pi.fdgg);
            if (no >= 0 && no + 8 <= cap)
                Wr32(out + no + 8, Rd32(doc + pi.fdgg + 8) + (unsigned long)pageCnt[pg]);
        }

        /* 文档级 spidMax 抬到本次发到的最大值 */
        if (docSpidOff >= 0)
        {
            long no = (long)docSpidOff + GShift(ins, ni, docSpidOff);
            if (no >= 0 && no + 8 <= cap) Wr32(out + no + 8, nextSpid);
        }

        /* PersistDirectoryAtom / UserEditAtom 的绝对偏移 */
        int pdOld = -1, ueOld = -1, p3 = 0;
        while (p3 + 8 <= n)
        {
            unsigned t3 = Rd16(doc + p3 + 2);
            long l3 = (long)Rd32(doc + p3 + 4);
            if (p3 + 8 + l3 > n) break;
            if (t3 == RT_PERSISTDIR) pdOld = p3;
            if (t3 == RT_USEREDIT) ueOld = p3;
            p3 += 8 + (int)l3;
        }
        if (pdOld >= 0)
        {
            long pdn = (long)pdOld + GShift(ins, ni, pdOld);
            if (pdn >= 0 && pdn + 8 <= cap)
            {
                unsigned long l3 = Rd32(out + pdn + 4);
                if (l3 >= 4)
                {
                    int c3 = (int)(Rd32(out + pdn + 8) >> 20);
                    for (int k = 0; k < c3; k++)
                    {
                        long op = pdn + 12 + k * 4;
                        if (op + 4 > cap) break;
                        long ov = (long)Rd32(out + op);
                        Wr32(out + op, (unsigned long)(ov + GShift(ins, ni, ov)));
                    }
                }
            }
        }
        if (ueOld >= 0)
        {
            long uen = (long)ueOld + GShift(ins, ni, ueOld);
            if (uen >= 0 && uen + 8 + 16 <= cap)
            {
                long op = uen + 8 + 12;
                long ov = (long)Rd32(out + op);
                Wr32(out + op, (unsigned long)(ov + GShift(ins, ni, ov)));
            }
        }
        *outN = (int)q2;
    }

    g_gInsN = 0;
    for (int j = 0; j < ni; j++)
    {
        g_gInsAt[g_gInsN] = ins[j].off;
        g_gInsLen[g_gInsN] = ins[j].len;
        g_gInsN++;
    }

    for (int j = 0; j < ni; j++) free(ins[j].b);
    return out;

bad:
    for (int j = 0; j < ni; j++) free(ins[j].b);
    return NULL;
}

static int g_origN = 0;   /* 增长前文档流长度：>= 它的槽都是本次新插入的框 */

int PptPatchSave(PPTP_PATH path, const QSl *d)
{
    Cfb *c = CfbOpen(path);
    if (!c) return 0;

    int n = 0;
    unsigned char *doc = CfbStreamByName(c, L"PowerPoint Document", &n);
    if (!doc || n < 32) { if (doc) free(doc); CfbClose(c); return 0; }

    g_gInsN = 0;
    PptSlotScan(doc, n);

    /* 1.8：模型里多出来的框，先往页里补出空文本框，再走原来的替换流程 */
    {
        int need = 0;
        if (d->np > g_npage) need = 2;             /* 加页暂不支持，交给全量重建 */
        else
            for (int pg = 0; pg < d->np; pg++)
            {
                int cnt = 0;
                for (int i = 0; i < g_nps; i++) if (g_ps[i].page == pg) cnt++;
                if (d->p[pg].nb > cnt) need = 1;
            }
        g_origN = n;
        if (need == 2) { free(doc); CfbClose(c); return 0; }
        if (need == 1)
        {
            int n2 = 0;
            unsigned char *doc2 = PptGrowStream(doc, n, d, &n2);
            if (!doc2 || n2 <= 0) { if (doc2) free(doc2); free(doc); CfbClose(c); return 0; }
            free(doc);
            doc = doc2;
            n = n2;
            PptSlotScan(doc, n);
        }
    }

    int ns = g_nps;
    if (ns <= 0) { free(doc); CfbClose(c); return 0; }

    /* 页数、每页框数必须和模型一一对上，否则交给全量重建 */
    if (g_curPage != d->np) { free(doc); CfbClose(c); return 0; }
    for (int i = 0; i < ns; i++)
    {
        if (g_ps[i].page >= d->np) { free(doc); CfbClose(c); return 0; }
    }
    for (int pg = 0; pg < d->np; pg++)
    {
        int cnt = 0;
        for (int i = 0; i < ns; i++) if (g_ps[i].page == pg) cnt++;
        if (cnt != d->p[pg].nb) { free(doc); CfbClose(c); return 0; }
    }

    /* 1) 每个槽的新长度与 delta
       关键：PowerPoint 的记录流里，文字块「小幅度变长」会让后面按 4 字节
       走位的记录错位（LibreOffice 直接拒开），但「一次扩容到位」反而完全
       正常。所以这里统一给每个文字槽留够容量：
         · 已有容量装得下 → 原样等长覆盖（delta 0，最稳）
         · 装不下 → 一次扩到 512 字符（或按需 64 的倍数），差额是 4 的倍数
       之后每次保存都在容量内等长改写，文件结构永远不变。 */
    int *newLen = (int *)calloc((size_t)ns, sizeof(int));
    int *oldLen = (int *)calloc((size_t)ns, sizeof(int));
    unsigned char **newBuf = (unsigned char **)calloc((size_t)ns, sizeof(void *));
    long totalDelta = 0;
    int grow = 0;
    if (!newLen || !oldLen || !newBuf) { free(newLen); free(oldLen); free(newBuf); free(doc); CfbClose(c); return 0; }

    for (int i = 0; i < ns; i++)
    {
        const PSlot *s = &g_ps[i];
        oldLen[i] = (int)Rd32(doc + s->off + 4);
        int k = BoxToPpt(d, s->page, s->box, s->kind, &newBuf[i]);
        if (k <= 0) k = 0;

        int cap = k;                             /* 只写实际文字，不预留空段落 */
        if (cap < 1) cap = 1;
        if (s->kind == RT_TEXTCHARS && ((cap * 2 - oldLen[i]) % 4) != 0) cap++;

        int bytes = (s->kind == RT_TEXTCHARS) ? cap * 2 : cap;
        unsigned char *buf = (unsigned char *)malloc((size_t)bytes + 8);
        if (!buf) { free(newBuf[i]); newBuf[i] = NULL; goto fail; }
        memset(buf, 0, (size_t)bytes + 8);

        if (s->kind == RT_TEXTCHARS)
        {
            for (int j = 0; j < cap; j++)
            {
                unsigned short ch = 0x000D;
                if (j < k && newBuf[i])
                    ch = (unsigned short)((newBuf[i][j * 2]) | (newBuf[i][j * 2 + 1] << 8));
                buf[j * 2] = (unsigned char)(ch & 0xFF);
                buf[j * 2 + 1] = (unsigned char)((ch >> 8) & 0xFF);
            }
        }
        else
        {
            for (int j = 0; j < cap; j++)
                buf[j] = (j < k && newBuf[i]) ? newBuf[i][j] : 0x0D;
        }
        free(newBuf[i]);
        newBuf[i] = buf;
        newLen[i] = bytes;
        if (newLen[i] > oldLen[i]) grow = 1;   /* 有框变长：PowerPoint 的流按 4 字节走位，实测多框同时变长会被拒开 */
        totalDelta += (long)newLen[i] - (long)oldLen[i];
        /* 同框多余原子清空 */
        for (int e = 0; e < s->nExtra; e++)
        {
            int exOff = s->extra[e];
            int exOld = (int)Rd32(doc + exOff + 4);
            totalDelta -= exOld;
        }
    }

    /* 1.7：变长编辑不再降级。
       早先判定「变长必被拒开」是误判——真因是 CurrentUserAtom 里
       offsetToCurrentEdit 这条绝对偏移没跟着平移（见第 7 步）。
       修好之后单框变长、多框同时变长都由 LibreOffice 正常载入。 */
    (void)grow;

    long outCap = (long)n + totalDelta;
    if (outCap <= 0 || outCap > 64L * 1024 * 1024) { goto fail; }
    unsigned char *out = (unsigned char *)malloc((size_t)outCap);
    if (!out) goto fail;

    /* 2) 重建流：槽按偏移升序（扫描就是升序） */
    {
        long p = 0, q = 0;
        for (int i = 0; i < ns; i++)
        {
            const PSlot *s = &g_ps[i];
            if (s->off < p) { free(out); goto fail; }        /* 重叠，不干 */
            if (s->off > p)
            {
                memcpy(out + q, doc + p, (size_t)(s->off - p));
                q += s->off - p;
                p = s->off;
            }
            /* 记录头：保留原 ver/inst 与 type，换 len */
            unsigned short vi = (unsigned short)Rd16(doc + p);
            unsigned short ty = (unsigned short)Rd16(doc + p + 2);
            Wr16(out + q, vi);
            Wr16(out + q + 2, ty);
            Wr32(out + q + 4, (unsigned long)newLen[i]);
            memcpy(out + q + 8, newBuf[i], (size_t)newLen[i]);
            q += 8 + newLen[i];
            p += 8 + oldLen[i];
            /* 同框多余原子：记录头留 len=0 */
            for (int e = 0; e < s->nExtra; e++)
            {
                int exOff = s->extra[e];
                int exOld = (int)Rd32(doc + exOff + 4);
                if (exOff < p) { free(out); goto fail; }
                if (exOff > p)
                {
                    memcpy(out + q, doc + p, (size_t)(exOff - p));
                    q += exOff - p;
                    p = exOff;
                }
                Wr16(out + q, (unsigned short)Rd16(doc + p));
                Wr16(out + q + 2, (unsigned short)Rd16(doc + p + 2));
                Wr32(out + q + 4, 0);
                q += 8;
                p += 8 + exOld;
            }
        }
        if (p < n)
        {
            memcpy(out + q, doc + p, (size_t)(n - p));
            q += n - p;
        }

        /* 3) 先算每个槽的累计 delta，供 shift() 用 */
        long *cum = (long *)malloc(sizeof(long) * ((size_t)ns + 1));
        if (!cum) { free(out); goto fail; }
        cum[0] = 0;
        for (int i = 0; i < ns; i++)
        {
            long dlt = (long)newLen[i] - (long)oldLen[i];
            for (int e = 0; e < g_ps[i].nExtra; e++)
                dlt -= (long)Rd32(doc + g_ps[i].extra[e] + 4);
            cum[i + 1] = cum[i] + dlt;
        }
        g_ol = oldLen; g_cum = cum; g_ns = ns;
        if (getenv("PPTP_DBG")) {
            for (int i = 0; i < ns; i++)
                fprintf(stderr, "slot%d p%d b%d off=%d old=%d new=%d dlt=%ld cum=%ld\n",
                        i, g_ps[i].page, g_ps[i].box, g_ps[i].off, oldLen[i], newLen[i],
                        (long)newLen[i]-oldLen[i], cum[i+1]);
            fprintf(stderr, "total q expect=%ld\n", (long)n + cum[ns]);
        }

        const char *dbgSkip = getenv("PPTP_SKIP");
        int skipA = dbgSkip && strchr(dbgSkip, 'A');
        int skipC = dbgSkip && strchr(dbgSkip, 'C');
        int skipP = dbgSkip && strchr(dbgSkip, 'P');

        /* 4) 祖先容器 len */
        if (skipA) goto skip_anc;
        for (int i = 0; i < ns; i++)
        {
            for (int a = 0; a < g_ps[i].nanc; a++)
            {
                int ao = g_ps[i].anc[a];
                long na = (long)ao + ShiftOf(ao);
                if (na < 0 || na + 8 > outCap) continue;
                unsigned long ol = Rd32(doc + ao + 4);
                long nl = (long)ol;
                for (int j = 0; j < ns; j++)
                {
                    long so = (long)g_ps[j].off;
                    if (so > (long)ao && so < (long)ao + 8 + (long)ol)
                        nl += (long)newLen[j] - (long)oldLen[j];
                    for (int e = 0; e < g_ps[j].nExtra; e++)
                    {
                        long eo = (long)g_ps[j].extra[e];
                        if (eo > (long)ao && eo < (long)ao + 8 + (long)ol)
                            nl -= (long)Rd32(doc + eo + 4);
                    }
                }
                Wr32(out + na + 4, (unsigned long)nl);
            }
        }

        skip_anc:
        /* 4.5) ClientAnchor：位置大小按模型写回（定长 8 字节，越界不可能）
               v = px * 6（1/576 英寸）；换算后与原值相同就一个字节都不碰，
               保证「只改文字」时不产生任何位置差异。 */
        for (int i = 0; i < ns; i++)
        {
            const PSlot *s = &g_ps[i];
            if (s->acOff < 0) continue;
            if (s->page >= d->np) continue;
            if (s->box >= d->p[s->page].nb) continue;
            const QSlBox *bx = &d->p[s->page].b[s->box];
            if (bx->kind != 0) continue;                 /* 图片框位置另说，先不动 */
            long an = (long)s->acOff + ShiftOf(s->acOff);
            if (an < 0 || an + 16 > outCap) continue;
            /* 原有形状第 1 项是横座标；本次新插入的框在文件里是第 1 项纵座标。 */
            int isNew = (g_origN > 0 && s->off >= g_origN);
            long v0 = (isNew ? (long)bx->y : (long)bx->x) * 6;
            long v1 = (isNew ? (long)bx->x : (long)bx->y) * 6;
            long v2 = (isNew ? (long)(bx->y + bx->h) : (long)(bx->x + bx->w)) * 6;
            long v3 = (isNew ? (long)(bx->x + bx->w) : (long)(bx->y + bx->h)) * 6;
            if (v0 < 0) v0 = 0;
            if (v1 < 0) v1 = 0;
            if (v2 < v0) v2 = v0;
            if (v3 < v1) v3 = v1;
            if (v0 > 65535) v0 = 65535;
            if (v1 > 65535) v1 = 65535;
            if (v2 > 65535) v2 = 65535;
            if (v3 > 65535) v3 = 65535;
            /* 原值比较：四个都相同 → 跳过 */
            if ((unsigned short)v0 == s->ac[0] && (unsigned short)v1 == s->ac[1] &&
                (unsigned short)v2 == s->ac[2] && (unsigned short)v3 == s->ac[3]) continue;
            unsigned char *ap = out + an + 8;
            Wr16(ap, (unsigned)v0);
            Wr16(ap + 2, (unsigned)v1);
            Wr16(ap + 4, (unsigned)v2);
            Wr16(ap + 6, (unsigned)v3);
        }

        /* 5) StyleTextPropAtom 的 cch（只动第一个 DWORD，且值对得上才动） */
        if (skipC) goto skip_cch;
        for (int i = 0; i < ns; i++)
        {
            const PSlot *s = &g_ps[i];
            if (s->styOff < 0) continue;
            long sn = (long)s->styOff + ShiftOf(s->styOff);
            if (sn < 0 || sn + 8 > outCap) continue;
            if (Rd32(out + sn + 4) < 4) continue;
            unsigned long v = Rd32(out + sn + 8);
            int nch = (s->kind == RT_TEXTCHARS) ? newLen[i] / 2 : newLen[i];
            /* 有些生成器写的 cch 比实际字符数多 1（末尾段落符），按差值跟,
               不要硬套成字符数，否则整份文件自己就不一致了 */
            long d2 = (long)nch - (long)s->chars;
            Wr32(out + sn + 8, (unsigned long)((long)v + d2));
        }

        /* TextRulerAtom 首 DWORD 也是 cch，同步 */
        for (int i = 0; i < ns; i++)
        {
            const PSlot *s = &g_ps[i];
            if (s->ruOff < 0) continue;
            long sn = (long)s->ruOff + ShiftOf(s->ruOff);
            if (sn < 0 || sn + 12 > outCap) continue;
            if (Rd32(out + sn + 4) < 4) continue;
            unsigned long v = Rd32(out + sn + 8);
            int nch = (s->kind == RT_TEXTCHARS) ? newLen[i] / 2 : newLen[i];
            long d2 = (long)nch - (long)s->chars;
            Wr32(out + sn + 8, (unsigned long)((long)v + d2));
        }

        skip_cch:
        /* 6) 流末尾 PersistDirectoryAtom（6002）与 UserEditAtom（4085） */
        if (skipP) goto skip_pd;
        {
            int pdOld = -1, ueOld = -1;
            int p2 = 0;
            while (p2 + 8 <= n)
            {
                unsigned v2 = Rd16(doc + p2) & 0xF;
                unsigned t2 = Rd16(doc + p2 + 2);
                unsigned long l2 = Rd32(doc + p2 + 4);
                if (p2 + 8 + (long)l2 > n) break;
                if (t2 == RT_PERSISTDIR) pdOld = p2;
                if (t2 == RT_USEREDIT) ueOld = p2;
                p2 += 8 + (int)l2;
                (void)v2;
            }

            if (pdOld >= 0)
            {
                long pdNew = (long)pdOld + ShiftOf(pdOld);
                if (pdNew >= 0 && pdNew + 8 <= outCap)
                {
                    unsigned long l2 = Rd32(out + pdNew + 4);
                    if (l2 >= 4)
                    {
                        unsigned long hdr = Rd32(out + pdNew + 8);
                        int cnt = (int)(hdr >> 20);
                        if (cnt > 0)
                        {
                            for (int k = 0; k < cnt; k++)
                            {
                                long op = pdNew + 12 + k * 4;
                                if (op + 4 > outCap) break;
                                long ov = (long)Rd32(out + op);
                                Wr32(out + op, (unsigned long)(ov + ShiftOf(ov)));
                            }
                        }
                    }
                }
            }

            if (ueOld >= 0)
            {
                long ueNew = (long)ueOld + ShiftOf(ueOld);
                if (ueNew >= 0 && ueNew + 24 <= outCap && pdOld >= 0)
                {
                    long op = ueNew + 8 + 12;      /* payload + 12 = offsetPersistDirectory */
                    long ov = (long)Rd32(out + op);
                    long nv = ov + ShiftOf(ov);
                    Wr32(out + op, (unsigned long)nv);
                }
            }
        }

        skip_pd:

        /* 7) 打包：把原来所有流原样搬过去，只换 PowerPoint Document；
              Current User 里的 offsetToCurrentEdit 同步平移 */
        CfbW *w = CfbWNew();
        if (!w) { free(out); goto fail; }
        int cnt = CfbCount(c);
        for (int i = 0; i < cnt; i++)
        {
            const wchar_t *nm = CfbName(c, i);
            if (!nm) continue;
            int sl = 0;
            unsigned char *sd = CfbStream(c, i, &sl);
            if (!sd) continue;
            if (wcscmp(nm, L"PowerPoint Document") == 0)
            {
                CfbWAdd(w, nm, out, (int)(q > 0 ? q : 0));
            }
            else if (wcscmp(nm, L"Current User") == 0 && sl >= 20)
            {
                /* CurrentUserAtom：payload+8（流内偏移 16）= offsetToCurrentEdit，
                   存的是文档流的绝对偏移，流一变长就必须一起平移，否则
                   LibreOffice / PowerPoint 一律报 source file could not be loaded */
                long ov = (long)Rd32(sd + 16);
                if (ov > 0 && ov <= (long)n)
                {
                    long nv = GMapOld(ov);
                    Wr32(sd + 16, (unsigned long)(nv + ShiftOf(nv)));
                }
                CfbWAdd(w, nm, sd, sl);
            }
            else
            {
                CfbWAdd(w, nm, sd, sl);
            }
            free(sd);
        }
        /* 万一原文件里没有 PowerPoint Document 这条流（不该发生） */
        if (!CfbHas(c, L"PowerPoint Document"))
            CfbWAdd(w, L"PowerPoint Document", out, (int)q);

        int ok = CfbWSave(w, path);
        CfbWFree(w);
        free(out);
        free(cum);
        if (!ok) goto fail;
    }

    for (int i = 0; i < ns; i++) free(newBuf[i]);
    free(newBuf); free(newLen); free(oldLen);
    free(doc);
    CfbClose(c);
    return 1;

fail:
    for (int i = 0; i < ns; i++) if (newBuf) free(newBuf[i]);
    free(newBuf); free(newLen); free(oldLen);
    free(doc);
    CfbClose(c);
    return 0;
}
