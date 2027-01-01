/*
 * odf.c - ODF 三件套（.odt / .ods / .odp）读写（1.1）
 *
 *   ODF 就是 zip 装 XML，和 docx 一个路子，所以直接站在 oozip 上。
 *   读侧不用完整 XML 解析器，按标签扫描（引号感知，跳过注释与 <? >），
 *   和 docx.c 的做法一致；写侧按 store 打包，第一个条目是 mimetype，
 *   ODF 规范要求它不压缩，正好对上。
 *
 *   已映射：
 *     odt 段落 / 标题（按 outline-level 放大）/ 列表 / 粗体 / 下划线 / 字号 / 表格
 *     ods 第一张 sheet、合并单元格、列宽、行高、数值单元格
 *     odp 每页若干文本框架与图片框，坐标按 cm→px 换算
 *
 *   已知不做：样式继承链、页眉页脚、脚注、公式（ODF 里是 math 命名空间）、
 *   图片在 odt 正文里的锚定位置（只保留文字）。
 *
 * © 2026 Quiddre (LZM). All Rights Reserved.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>

#include "odf.h"
#include <stdio.h>
#include "oozip.h"
#include "ooxml.h"

#ifndef CP_UTF8
#define CP_UTF8 65001
#endif

/* ================= 小工具 ================= */

static char *ZipCopy(const OOZip *z, const char *name, int *outLen)
{
    int len = 0;
    const char *p = OOZipText(z, name, &len);
    if (p && len > 0)
    {
        char *b = (char *)malloc((size_t)len + 1);
        if (!b) return NULL;
        memcpy(b, p, (size_t)len);
        b[len] = 0;
        if (outLen) *outLen = len;
        return b;
    }
    unsigned char *q = OOZipGet(z, name, &len);
    if (q && len > 0)
    {
        char *b = (char *)malloc((size_t)len + 1);
        if (!b) { free(q); return NULL; }
        memcpy(b, q, (size_t)len);
        b[len] = 0;
        free(q);
        if (outLen) *outLen = len;
        return b;
    }
    free(q);
    if (outLen) *outLen = 0;
    return NULL;
}

static wchar_t *U8ToW(const char *s, int n, int *wn)
{
    if (!s || n <= 0) { if (wn) *wn = 0; return NULL; }
    int len = MultiByteToWideChar(CP_UTF8, 0, s, n, NULL, 0);
    if (len <= 0) { if (wn) *wn = 0; return NULL; }
    wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(len + 1));
    if (!w) { if (wn) *wn = 0; return NULL; }
    MultiByteToWideChar(CP_UTF8, 0, s, n, w, len);
    w[len] = 0;
    if (wn) *wn = len;
    return w;
}

/* 跳过空白 */
/* 去掉首尾空白：LO 生成的文件里单元格与框内文字常带缩进换行 */
/* AddPage 会塞两个默认占位框，导入别人的文件时不要 */
static void ClearPageBoxes(QSl *d, int pg)
{
    if (!d || pg < 0 || pg >= d->np) return;
    QSlPage *p = &d->p[pg];
    for (int k = 0; k < p->nb; k++)
    {
        free(p->b[k].t);
        free(p->b[k].img);
        free(p->b[k].raw);
    }
    p->nb = 0;
    p->nex = 0;
}

/* 多行文本按行 trim、丢空行：LO 的 XML 缩进会带一堆空白行 */
static void CleanLines(wchar_t *w)
{
    if (!w) return;
    wchar_t *out = w, *p = w;
    int first = 1;
    while (p && *p)
    {
        wchar_t *e = wcschr(p, L'\n');
        int len = e ? (int)(e - p) : (int)wcslen(p);
        int s = 0;
        while (s < len && (p[s] == L' ' || p[s] == L'\t' || p[s] == L'\r')) s++;
        while (len > s && (p[len - 1] == L' ' || p[len - 1] == L'\t' || p[len - 1] == L'\r')) len--;
        if (len > s)
        {
            if (!first) *out++ = L'\n';
            for (int i = s; i < len; i++) *out++ = p[i];
            first = 0;
        }
        p = e ? e + 1 : NULL;
    }
    *out = 0;
}

static int WOnlyWs(const wchar_t *w){while(*w){if(*w!=L' '&&*w!=L'\t'&&*w!=L'\r'&&*w!=L'\n')return 0;w++;}return 1;}

static void TrimW(wchar_t *w)
{
    if (!w) return;
    int n = (int)wcslen(w), i = 0, j;
    while (i < n && (w[i] == L' ' || w[i] == L'\t' || w[i] == L'\r' || w[i] == L'\n')) i++;
    j = n;
    while (j > i && (w[j - 1] == L' ' || w[j - 1] == L'\t' || w[j - 1] == L'\r' || w[j - 1] == L'\n')) j--;
    if (i > 0) wmemmove(w, w + i, (size_t)(j - i));
    w[j - i] = 0;
}

static const char *SkipWs(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

/* 标签之间只有排版用的空白（含换行）→ 不是正文，跳过。
   flat ODF（.fodt/.fods/.fodp）是缩进排版过的，否则每个格子会灌进一堆空格。 */
static int XmlPad(const char *p, int n)
{
    int nl = 0;
    if (n <= 0) return 0;
    for (int i = 0; i < n; i++)
    {
        char ch = p[i];
        if (ch == '\n') nl = 1;
        else if (ch != ' ' && ch != '\t' && ch != '\r') return 0;
    }
    return nl;
}

/* p 指向 '<'，找这个标签的 '>'，返回其后；失败返回 NULL */
static const char *TagEnd(const char *p, const char *end)
{
    int q = 0;
    for (; p < end; p++)
    {
        if (q) { if (*p == q) q = 0; continue; }
        if (*p == '"' || *p == '\'') { q = *p; continue; }
        if (*p == '>') return p + 1;
    }
    return NULL;
}

/* 取标签内属性值；attr 形如 "style:name="（带等号）。返回值指向内容，*len 给长度 */
static const char *Attr(const char *p, const char *end, const char *attr, int *len)
{
    int al = (int)strlen(attr);
    for (const char *q = p; q + al < end; q++)
    {
        if (strncmp(q, attr, (size_t)al) != 0) continue;
        /* 前面必须是空白，避免 span 命中 pspan */
        if (q > p)
        {
            char b = q[-1];
            if (b != ' ' && b != '\t' && b != '\n' && b != '\r') continue;
        }
        const char *v = q + al;
        char quote = 0;
        if (v < end && (*v == '"' || *v == '\'')) { quote = *v; v++; }
        else continue;
        const char *s = v;
        while (v < end && *v != quote) v++;
        if (v >= end) return NULL;
        if (len) *len = (int)(v - s);
        return s;
    }
    return NULL;
}

static int AttrInt(const char *p, const char *end, const char *attr, int dflt)
{
    int n = 0;
    const char *v = Attr(p, end, attr, &n);
    if (!v || n <= 0) return dflt;
    char buf[32];
    int k = n < 31 ? n : 31;
    memcpy(buf, v, (size_t)k);
    buf[k] = 0;
    return atoi(buf);
}

/* 长度：1cm / 1mm / 1in / 1pt / 1px → px@96dpi */
static double LenPx(const char *p, const char *end, const char *attr)
{
    int n = 0;
    const char *v = Attr(p, end, attr, &n);
    if (!v || n <= 0) return 0;
    char buf[32];
    int k = n < 31 ? n : 31;
    memcpy(buf, v, (size_t)k);
    buf[k] = 0;
    double x = atof(buf);
    if (strstr(buf, "cm")) return x * 96.0 / 2.54;
    if (strstr(buf, "mm")) return x * 96.0 / 25.4;
    if (strstr(buf, "in")) return x * 96.0;
    if (strstr(buf, "pt")) return x * 96.0 / 72.0;
    return x;   /* px 或纯数字 */
}

/* 长度：px → "X.XXXcm" */
static void PxToCm(char *out, int cap, double px)
{
    snprintf(out, (size_t)cap, "%.3fcm", px * 2.54 / 96.0);
}

/* ================= 样式表（automatic-styles 里的字符样式） ================= */

#define STY_MAX 256

typedef struct {
    char name[64];
    int  bold;
    int  under;
    int  size;      /* 0 = 未指定 */
    int  italic;
    int  vert;      /* 1.2：1 上标 -1 下标 */
    int  face;      /* 1.2：字体族 */
    unsigned int color;   /* 1.2 */
} Sty;

typedef struct {
    Sty s[STY_MAX];
    int n;
} StyTab;

static Sty *StyFind(StyTab *t, const char *name, int n)
{
    if (!name || n <= 0) return NULL;
    for (int i = 0; i < t->n; i++)
        if ((int)strlen(t->s[i].name) == n && strncmp(t->s[i].name, name, (size_t)n) == 0)
            return &t->s[i];
    return NULL;
}

/* 扫 <office:automatic-styles> … </office:automatic-styles> */
static void ParseStyles(const char *p, const char *end, StyTab *t)
{
    const char *s = NULL, *e = NULL;
    for (const char *q = p; q + 10 < end; q++)
    {
        if (strncmp(q, "<office:automatic-styles", 24) == 0) { s = q; }
        if (strncmp(q, "</office:automatic-styles", 25) == 0) { e = q; break; }
    }
    if (!s) return;
    if (!e) e = end;

    for (const char *q = s; q < e; q++)
    {
        if (!(q[0] == '<' && strncmp(q, "<style:style", 12) == 0)) continue;
        /* style:family="text" 才关心 */
        int fl = 0;
        const char *fam = Attr(q, e, "style:family=", &fl);
        if (!fam || fl != 4 || strncmp(fam, "text", 4) != 0) { q = TagEnd(q, e); if (!q) return; continue; }

        const char *te = TagEnd(q, e);
        if (!te) return;
        int nl = 0;
        const char *nm = Attr(q, te, "style:name=", &nl);
        if (!nm || nl <= 0 || nl >= 63) { q = te; continue; }

        if (t->n >= STY_MAX) return;
        Sty *st = &t->s[t->n];
        memset(st, 0, sizeof(*st));
        memcpy(st->name, nm, (size_t)nl);
        st->name[nl] = 0;

        /* 找这个 style 的 text-properties（在本段内，可能跨多个标签） */
        const char *close = NULL;
        for (const char *r = te; r + 20 < e; r++)
        {
            if (strncmp(r, "</style:style", 13) == 0) { close = r; break; }
            if (strncmp(r, "<style:style", 12) == 0) break;   /* 嵌套，放弃 */
        }
        const char *lim = close ? close : te;

        for (const char *r = te; r < lim; r++)
        {
            if (strncmp(r, "<style:text-properties", 22) != 0) continue;
            const char *pe = TagEnd(r, lim);
            if (!pe) break;
            int vl = 0;
            const char *v = Attr(r, pe, "fo:font-weight=", &vl);
            if (v && vl == 4 && strncmp(v, "bold", 4) == 0) st->bold = 1;
            v = Attr(r, pe, "fo:font-style=", &vl);
            if (v && vl == 6 && strncmp(v, "italic", 6) == 0) st->italic = 1;
            v = Attr(r, pe, "fo:color=", &vl);
            if (v && vl == 7 && v[0] == '#')
            {
                char hx[8];
                memcpy(hx, v + 1, 6); hx[6] = 0;
                st->color = (unsigned int)strtoul(hx, NULL, 16) & 0xFFFFFFu;
            }
            v = Attr(r, pe, "style:text-position=", &vl);
            if (v && vl >= 3)
            {
                if (!strncmp(v, "super", 5)) st->vert = 1;
                else if (!strncmp(v, "sub", 3)) st->vert = -1;
            }
            v = Attr(r, pe, "style:font-name=", &vl);
            if (!v || vl <= 0) v = Attr(r, pe, "fo:font-family=", &vl);
            if (v && vl > 0)
            {
                char nb[64];
                int k = vl < 63 ? vl : 63;
                memcpy(nb, v, (size_t)k); nb[k] = 0;
                wchar_t wb[64]; int o = 0;
                for (int i2 = 0; i2 < k && o < 63; i2++) wb[o++] = (wchar_t)(unsigned char)nb[i2];
                wb[o] = 0;
                st->face = QDocFaceFromName(wb);
            }
            v = Attr(r, pe, "style:text-underline-style=", &vl);
            if (v && vl > 0 && !(vl == 4 && strncmp(v, "none", 4) == 0)) st->under = 1;
            v = Attr(r, pe, "fo:font-size=", &vl);
            if (v && vl > 0)
            {
                char buf[16];
                int k = vl < 15 ? vl : 15;
                memcpy(buf, v, (size_t)k);
                buf[k] = 0;
                double pt = atof(buf);
                if (strstr(buf, "pt")) st->size = (int)(pt + 0.5);
                else if (strstr(buf, "cm")) st->size = (int)(pt * 72.0 / 2.54 + 0.5);
            }
            r = pe;
        }
        t->n++;
        q = lim;
    }
}

/* ================= ODT 读 ================= */

static void EnsurePara(QDoc *d)
{
    if (d->npar <= 0)
    {
        d->pos = d->anchor = 0;
        QDocSplitPara(d);
    }
}

/* 正文新段落（沿用 docx.c 的做法） */
static void OdtNewPara(QDoc *d, int first)
{
    if (first) { if (d->npar > 0) d->paras[0].align = 0; return; }
    d->pos = d->anchor = QDocTotal(d);
    QDocSplitPara(d);
}

/* 宽字符层解实体：&amp; &lt; &gt; &quot; &apos; &#NNN; &#xHH; */
static int UnescW(wchar_t *w, int n)
{
    int o = 0, i = 0;
    while (i < n)
    {
        if (w[i] == L'&')
        {
            int j = i + 1;
            while (j < n && j - i < 10 && w[j] != L';') j++;
            if (j < n && w[j] == L';')
            {
                int sl = j - i - 1;
                wchar_t ch = 0;
                int ok = 1;
                if (sl == 3 && w[i+1] == L'a' && w[i+2] == L'm' && w[i+3] == L'p') ch = L'&';
                else if (sl == 2 && w[i+1] == L'l' && w[i+2] == L't') ch = L'<';
                else if (sl == 2 && w[i+1] == L'g' && w[i+2] == L't') ch = L'>';
                else if (sl == 4 && w[i+1] == L'q') ch = L'"';
                else if (sl == 4 && w[i+1] == L'a') ch = L'\'';
                else if (sl >= 2 && w[i+1] == L'#')
                {
                    long v = 0;
                    if (w[i+2] == L'x' || w[i+2] == L'X')
                    {
                        for (int k = i + 3; k < j; k++)
                        {
                            wchar_t c = w[k];
                            int d = (c >= L'0' && c <= L'9') ? (int)(c - L'0')
                                  : (c >= L'a' && c <= L'f') ? (int)(c - L'a' + 10)
                                  : (c >= L'A' && c <= L'F') ? (int)(c - L'A' + 10) : -1;
                            if (d < 0) { ok = 0; break; }
                            v = v * 16 + d;
                        }
                    }
                    else
                    {
                        for (int k = i + 2; k < j; k++)
                        {
                            if (w[k] < L'0' || w[k] > L'9') { ok = 0; break; }
                            v = v * 10 + (int)(w[k] - L'0');
                        }
                    }
                    ch = ok ? (wchar_t)v : 0;
                }
                else ok = 0;

                if (ok && ch)
                {
                    w[o++] = ch;
                    i = j + 1;
                    continue;
                }
            }
        }
        w[o++] = w[i++];
    }
    return o;
}


/* 收尾整理：清段首空白、删尾部空段 */
static void TidyParas(QDoc *d)
{
    for (int i = 0; i < d->npar; i++)
    {
        QPara *pa = &d->paras[i];
        for (int r = 0; r < pa->nrun; r++)
        {
            QRun *rn = &pa->runs[r];
            if (rn->kind != 0 || rn->len <= 0) continue;
            int s = 0;
            while (s < rn->len && (rn->text[s] == L' ' || rn->text[s] == L'\n' ||
                                   rn->text[s] == L'\t' || rn->text[s] == L'\r')) s++;
            if (s > 0)
            {
                memmove(rn->text, rn->text + s, sizeof(wchar_t) * (size_t)(rn->len - s));
                rn->len -= s;
                rn->text[rn->len] = 0;
            }
            if (rn->len > 0) break;
        }
    }
    /* 段尾空白与换行也去掉：LO 的 text:p 结尾常带换行，会多出空行 */
    for (int i3 = d->npar - 1; i3 >= 0; i3--)
    {
        QPara *pa3 = &d->paras[i3];
        for (int r3 = pa3->nrun - 1; r3 >= 0; r3--)
        {
            QRun *rn3 = &pa3->runs[r3];
            if (rn3->kind != 0 || rn3->len <= 0) continue;
            int e3 = rn3->len;
            while (e3 > 0 && (rn3->text[e3 - 1] == L' ' || rn3->text[e3 - 1] == L'\n' ||
                              rn3->text[e3 - 1] == L'\t' || rn3->text[e3 - 1] == L'\r')) e3--;
            rn3->len = e3;
            rn3->text[e3] = 0;
            if (e3 > 0) break;
        }
    }
    while (d->npar > 1 && QDocParaLen(d, d->npar - 1) <= 0)
    {
        free(d->paras[d->npar - 1].runs);
        d->npar--;
    }
    for (int i2 = 0; i2 < d->npar; i2++)
    {
        int s2 = 0;
        for (int r2 = 0; r2 < d->paras[i2].nrun; r2++) s2 += d->paras[i2].runs[r2].len;
        d->paras[i2].len = s2;
    }
    d->pos = d->anchor = 0;
}

/* 往当前光标追加一段宽字符，按给定格式 */
static void PutW(QDoc *d, const wchar_t *w, int n)
{
    for (int i = 0; i < n; i++) QDocAppendChar(d, w[i]);
}

typedef struct {
    QDoc *d;
    StyTab sty;
    int firstPara;
    int inTable;
    int tbl;
    int cols, rows, cell;
    int cellSpan[QTBL_MAXCOL];
    int rowSpan[QTBL_MAXCOL];
} OdtCtx;

static void OdtCellSpill(OdtCtx *c, const wchar_t *w, int n, int bold, int under, int size);

/* 当前段落状态 */
typedef struct {
    int bold, under, size;
    int italic, vert, face;   /* 1.2 */
    unsigned int color;
} Fmt;

static void OdtText(OdtCtx *c, const wchar_t *w, int n, Fmt *f)
{
    if (n <= 0) return;
    QDoc *d = c->d;
    if (f->size > 0) d->curSize = f->size;
    d->curBold = f->bold;
    d->curUnder = f->under;
    d->curItalic = f->italic;
    d->curVert = f->vert;
    d->curFace = f->face;
    d->curColor = f->color;
    if (c->inTable) { OdtCellSpill(c, w, n, f->bold, f->under, f->size); return; }
    PutW(d, w, n);
}

/* 表格里：文字拼进当前行缓冲，格与格之间插 QCELL_CH */
static wchar_t g_rowBuf[8192];
static int     g_rowLen;

static void OdtCellSpill(OdtCtx *c, const wchar_t *w, int n, int bold, int under, int size)
{
    (void)c; (void)bold; (void)under; (void)size;
    for (int i = 0; i < n && g_rowLen < 8000; i++) g_rowBuf[g_rowLen++] = w[i];
}

/* 表格开始：分配 QTable */
static void OdtTableStart(OdtCtx *c)
{
    QDoc *d = c->d;
    if (d->ntbl == d->captbl)
    {
        int nc = d->captbl ? d->captbl * 2 : 4;
        QTable *nt = (QTable *)realloc(d->tbls, sizeof(QTable) * (size_t)nc);
        if (!nt) return;
        d->tbls = nt;
        d->captbl = nc;
    }
    int t = d->ntbl++;
    memset(&d->tbls[t], 0, sizeof(QTable));
    d->tbls[t].cols = 1;

    int w = (d->pw > 0 ? d->pw : 794) - d->ml - d->mr;
    d->tbls[t].colw[0] = w > 0 ? w : 600;

    c->tbl = t;
    c->cols = 0;
    c->rows = 0;
    c->cell = 0;
    c->inTable = 1;
    g_rowLen = 0;
}

/* 一行结束：把行缓冲落成一个段落 */
static void OdtRowEnd(OdtCtx *c)
{
    QDoc *d = c->d;
    if (!c->inTable) return;

    d->pos = d->anchor = QDocTotal(d);
    QDocSplitPara(d);
    int par = d->npar - 1;
    QPara *p = &d->paras[par];
    p->inTable = 1;
    p->tbl = c->tbl;
    p->row = c->rows;

    for (int i = 0; i < QTBL_MAXCOL; i++)
    {
        p->cspan[i] = (unsigned char)(c->cellSpan[i] > 0 ? c->cellSpan[i] : 1);
        p->crspan[i] = (unsigned char)(c->rowSpan[i] > 0 ? c->rowSpan[i] : 1);
        c->cellSpan[i] = 0;
        c->rowSpan[i] = 0;
    }

    /* 补必有的分隔符 */
    int need = c->cols > 0 ? c->cols - 1 : 0;
    int sep = 0;
    for (int i = 0; i < g_rowLen; i++) if (g_rowBuf[i] == QCELL_CH) sep++;
    while (sep < need && g_rowLen < 8000) { g_rowBuf[g_rowLen++] = QCELL_CH; sep++; }

    /* 直接写进段落第一个 run */
    if (g_rowLen > 0)
    {
        d->curSize = 12;
        d->curBold = 0;
        d->curUnder = 0;
        PutW(d, g_rowBuf, g_rowLen);
    }
    g_rowLen = 0;
    c->rows++;
    c->cell = 0;

    if (c->cols > d->tbls[c->tbl].cols) d->tbls[c->tbl].cols = c->cols;
}

static void OdtCellStart(OdtCtx *c, const char *tag, const char *end)
{
    if (!c->inTable) return;
    if (c->cell > 0 && g_rowLen < 8000) g_rowBuf[g_rowLen++] = QCELL_CH;

    int rep = AttrInt(tag, end, "table:number-columns-repeated=", 1);
    if (rep < 1) rep = 1;
    if (rep > QTBL_MAXCOL) rep = QTBL_MAXCOL;

    c->cellSpan[c->cell] = AttrInt(tag, end, "table:number-columns-spanned=", 1);
    c->rowSpan[c->cell] = AttrInt(tag, end, "table:number-rows-spanned=", 1);
    c->cell += rep;
    if (c->cell > c->cols) c->cols = c->cell;
    if (c->cell >= QTBL_MAXCOL) c->cell = QTBL_MAXCOL - 1;
}

int OdtLoadBody(QDoc *d, const char *xml, int xmlLen)
{
    OdtCtx c;
    memset(&c, 0, sizeof(c));
    c.d = d;
    c.firstPara = 1;
    ParseStyles(xml, xml + xmlLen, &c.sty);

    const char *p = xml, *end = xml + xmlLen;
    Fmt f = { 0, 0, 12 };
    int inSpanStack[16];
    char spanName[16][64];
    int sp = 0;
    int heading = 0;

    while (p < end)
    {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        if (!lt) break;

        /* 标签之间的文字 */
        if (lt > p && !XmlPad(p, (int)(lt - p)))
        {
            wchar_t *w = U8ToW(p, (int)(lt - p), NULL);
            if (w)
            {
                int n = UnescW(w, (int)wcslen(w));
                OdtText(&c, w, n, &f);
                free(w);
            }
        }

        if (lt + 2 <= end && lt[1] == '!')                     /* 注释 / CDATA */
        {
            const char *e = strstr(lt, "-->");
            p = e ? e + 3 : end;
            continue;
        }
        if (lt + 1 < end && lt[1] == '?') { const char *e = TagEnd(lt, end); p = e ? e : end; continue; }
        if (lt + 1 < end && lt[1] == '/')
        {
            const char *te = TagEnd(lt, end);
            if (!te) break;
            /* 结束标签 */
            if (!strncmp(lt + 2, "text:p", 6) || !strncmp(lt + 2, "text:h", 6))
            {
                p = te;
                continue;   /* 段落结束统一在下一段开始时处理 */
            }
            if (!strncmp(lt + 2, "table:table-row", 15))
            {
                OdtRowEnd(&c);
                p = te;
                continue;
            }
            if (!strncmp(lt + 2, "table:table", 11))
            {
                if (c.inTable) { OdtRowEnd(&c); c.inTable = 0; }
                p = te;
                continue;
            }
            if (!strncmp(lt + 2, "text:span", 9))
            {
                if (sp > 0) sp--;
                f.bold = 0; f.under = 0; f.size = 0;
                f.italic = 0; f.vert = 0; f.face = 0; f.color = 0;
                for (int i = 0; i < sp; i++)
                {
                    Sty *s = StyFind(&c.sty, spanName[i], (int)strlen(spanName[i]));
                    if (!s) continue;
                    if (s->bold) f.bold = 1;
                    if (s->under) f.under = 1;
                    if (s->italic) f.italic = 1;
                    if (s->vert) f.vert = s->vert;
                    if (s->face) f.face = s->face;
                    if (s->color) f.color = s->color;
                    if (s->size) f.size = s->size;
                }
                p = te;
                continue;
            }
            p = te;
            continue;
        }

        const char *te = TagEnd(lt, end);
        if (!te) break;

        if (!strncmp(lt, "<text:p", 7) || !strncmp(lt, "<text:h", 7))
        {
            if (c.inTable)
            {
                /* ODF 表格里每个格子可以有自己的 text:p，这里只当格子文字 */
                if (c.cell > 0 && g_rowLen > 0 && g_rowBuf[g_rowLen - 1] != QCELL_CH)
                {
                    /* 同格内多个段落：换行用空格代替 */
                    if (g_rowLen < 8000) g_rowBuf[g_rowLen++] = L' ';
                }
                p = te;
                continue;
            }
            OdtNewPara(d, c.firstPara);
            c.firstPara = 0;
            f.bold = 0; f.under = 0; f.size = 0;
            f.italic = 0; f.vert = 0; f.face = 0; f.color = 0;
            if (!strncmp(lt, "<text:h", 7))
            {
                int lvl = AttrInt(lt, te, "text:outline-level=", 1);
                int sz[6] = { 0, 22, 18, 16, 14, 13 };
                f.size = (lvl >= 1 && lvl <= 5) ? sz[lvl] : 13;
                heading = 1;
                PutW(d, L"", 0);
                d->paras[d->npar - 1].sb = 12;
                d->paras[d->npar - 1].sa = 6;
            }
            else heading = 0;
            p = te;
            continue;
        }

        if (!strncmp(lt, "<text:span", 10))
        {
            int nl = 0;
            const char *nm = Attr(lt, te, "text:style-name=", &nl);
            if (sp < 16 && nm && nl > 0 && nl < 64)
            {
                memcpy(spanName[sp], nm, (size_t)nl);
                spanName[sp][nl] = 0;
                sp++;
                Sty *s = StyFind(&c.sty, spanName[sp - 1], nl);
                if (s)
                {
                    f.bold = s->bold;
                    f.under = s->under;
                    f.italic = s->italic;
                    f.vert = s->vert;
                    f.face = s->face;
                    f.color = s->color;
                    if (s->size) f.size = s->size;
                }
            }
            p = te;
            continue;
        }

        if (!strncmp(lt, "<text:s", 7))
        {
            int cnt = AttrInt(lt, te, "text:c=", 1);
            if (cnt < 1) cnt = 1;
            if (cnt > 200) cnt = 200;
            for (int i = 0; i < cnt; i++) OdtText(&c, L" ", 1, &f);
            p = te;
            continue;
        }
        if (!strncmp(lt, "<text:tab", 9)) { OdtText(&c, L"\t", 1, &f); p = te; continue; }
        if (!strncmp(lt, "<text:line-break", 16)) { OdtText(&c, L"\n", 1, &f); p = te; continue; }

        if (!strncmp(lt, "<table:table", 12))
        {
            /* table:table-column 之类也在里面，这里只认 table:table 本体和 cell */
            if (!strncmp(lt, "<table:table-cell", 17) || !strncmp(lt, "<table:covered-table-cell", 25))
            {
                OdtCellStart(&c, lt, te);
                p = te;
                continue;
            }
            size_t nl2 = strlen("<table:table");
            int isTable = (lt + nl2 < end) && (lt[nl2] == ' ' || lt[nl2] == '>' || lt[nl2] == '\r' || lt[nl2] == '\n' || lt[nl2] == '/');
            if (isTable && !c.inTable) OdtTableStart(&c);
            p = te;
            continue;
        }
        if (!strncmp(lt, "<table:table-row", 16))
        {
            if (c.inTable)
            {
                int rep = AttrInt(lt, te, "table:number-rows-repeated=", 1);
                (void)rep;   /* 空行重复先按一行处理 */
            }
            p = te;
            continue;
        }
        if (!strncmp(lt, "<table:table-column", 19))
        {
            if (c.inTable)
            {
                int rep = AttrInt(lt, te, "table:number-columns-repeated=", 1);
                if (rep < 1) rep = 1;
                c.cols += rep;
                if (c.cols > QTBL_MAXCOL) c.cols = QTBL_MAXCOL;
                if (c.cols > d->tbls[c.tbl].cols) d->tbls[c.tbl].cols = c.cols;
            }
            p = te;
            continue;
        }
        if (!strncmp(lt, "<office:value-type", 18)) { p = te; continue; }

        /* 数值单元格：office:value-type="float" office:value="123" */
        if (!strncmp(lt, "<text:p", 7)) { p = te; continue; }

        (void)heading;
        p = te;
    }

    if (c.inTable) { OdtRowEnd(&c); c.inTable = 0; }

    /* 末尾多余的空段去掉 */
    while (d->npar > 1)
    {
        QPara *p2 = &d->paras[d->npar - 1];
        if (p2->inTable) break;
        if (QDocParaLen(d, d->npar - 1) > 0) break;
        d->npar--;
    }
    d->pos = d->anchor = 0;
    TidyParas(d);
    return 1;
}

int OdtLoad(QDoc *d, const wchar_t *path)
{
    char p8[1024];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, 1023, NULL, NULL);

    OOZip z;
    if (!OOZipRead(&z, p8)) return 0;

    int len = 0;
    char *xml = ZipCopy(&z, "content.xml", &len);
    if (!xml || len <= 0) { free(xml); OOZipFree(&z); return 0; }

    QDocClear(d);
    int ok = OdtLoadBody(d, xml, len);

    free(xml);
    OOZipFree(&z);
    return ok;
}

/* ================= 写侧缓冲 ================= */

typedef struct {
    char *b;
    int   len, cap;
} Buf;

static void BReserve(Buf *x, int n)
{
    if (x->len + n + 1 <= x->cap) return;
    int nc = x->cap ? x->cap : 4096;
    while (nc < x->len + n + 1) nc *= 2;
    char *nb = (char *)realloc(x->b, (size_t)nc);
    if (!nb) return;
    x->b = nb;
    x->cap = nc;
}

static void B(Buf *x, const char *s, int n)
{
    if (n <= 0) return;
    BReserve(x, n);
    if (x->len + n + 1 > x->cap) return;
    memcpy(x->b + x->len, s, (size_t)n);
    x->len += n;
    x->b[x->len] = 0;
}

static void Bs(Buf *x, const char *s) { B(x, s, (int)strlen(s)); }

static void Bf(Buf *x, const char *fmt, ...)
{
    char tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) B(x, tmp, n < (int)sizeof(tmp) ? n : (int)sizeof(tmp) - 1);
}

/* wchar → UTF-8；esc=1 做 XML 转义，并把换行/制表转成 ODF 标签 */
static void Bw(Buf *x, const wchar_t *w, int n, int esc)
{
    if (!w || n <= 0) return;
    for (int i = 0; i < n; i++)
    {
        wchar_t c = w[i];
        if (esc)
        {
            if (c == L'&') { Bs(x, "&amp;"); continue; }
            if (c == L'<') { Bs(x, "&lt;"); continue; }
            if (c == L'>') { Bs(x, "&gt;"); continue; }
            if (c == L'"') { Bs(x, "&quot;"); continue; }
            if (c == L'\n') { Bs(x, "<text:line-break/>"); continue; }
            if (c == L'\t') { Bs(x, "<text:tab/>"); continue; }
        }
        char u8[8];
        int k = WideCharToMultiByte(CP_UTF8, 0, &c, 1, u8, 8, NULL, NULL);
        if (k > 0) B(x, u8, k);
    }
}

/* 1.2：字符样式组合表，八个字段每个一格 */
typedef struct {
    int size, bold, under, italic, vert, face;
    unsigned int color;
} StyKey;
static StyKey g_styKey[96];
static int g_styN;

static int StyIdx(int size, int bold, int under, int italic, int vert, int face, unsigned int color)
{
    for (int i = 0; i < g_styN; i++)
    {
        StyKey *k = &g_styKey[i];
        if (k->size == size && k->bold == bold && k->under == under && k->italic == italic &&
            k->vert == vert && k->face == face && k->color == color) return i + 1;
    }
    if (g_styN >= 95) return 1;
    StyKey *k = &g_styKey[g_styN++];
    k->size = size; k->bold = bold; k->under = under;
    k->italic = italic; k->vert = vert; k->face = face; k->color = color;
    return g_styN;
}

static void StyXml(Buf *x, int idx)
{
    StyKey *k = &g_styKey[idx - 1];
    Bf(x, "<style:style style:name=\"T%d\" style:family=\"text\"><style:text-properties", idx);
    if (k->face && QDocFaceName(k->face)[0])
        Bf(x, " style:font-name=\"%s\"", QDocFaceName(k->face));
    if (k->bold) Bs(x, " fo:font-weight=\"bold\"");
    if (k->italic) Bs(x, " fo:font-style=\"italic\"");
    if (k->color) Bf(x, " fo:color=\"#%06X\"", k->color);
    if (k->under) Bs(x, " style:text-underline-style=\"solid\" style:text-underline-color=\"font-color\"");
    if (k->vert == 1) Bs(x, " style:text-position=\"super 58%\"");
    else if (k->vert == -1) Bs(x, " style:text-position=\"sub 58%\"");
    if (k->size > 0) Bf(x, " fo:font-size=\"%dpt\"", k->size);
    Bs(x, "/></style:style>");
}

/* 一段里按 run 输出；遇到 QCELL_CH 由调用方处理 */
static void RunToXml(Buf *x, const wchar_t *t, int n, int size, int bold, int under)
{
    int si = StyIdx(size, bold, under, 0, 0, 0, 0);
    Bf(x, "<text:span text:style-name=\"T%d\">", si);
    Bw(x, t, n, 1);
    Bs(x, "</text:span>");
}

/* 1.2：带完整字符格式的版本 */
static void RunToXmlFmt(Buf *x, const wchar_t *t, int n, const QRun *r)
{
    int si = StyIdx(r->size, r->bold, r->under, r->italic, r->vert, r->face, r->color);
    Bf(x, "<text:span text:style-name=\"T%d\">", si);
    Bw(x, t, n, 1);
    Bs(x, "</text:span>");
}

/* 空的 ODF 包：mimetype 必须是第一个条目（store），所以顺序不能变 */
/* flat ODF 输出：把整份 document-content 改名成 office:document 直接落盘 */
static int FlatWrite(Buf *c, const char *p8)
{
    if (!c->b) return 0;
    const char *tail = "</office:document-content>";
    int tl = (int)strlen(tail);
    if (c->len >= tl && !strcmp(c->b + c->len - tl, tail))
    {
        c->len -= tl;
        Bs(c, "</office:document>");
    }
    FILE *f = fopen(p8, "wb");
    if (!f) return 0;
    size_t n = c->len > 0 ? fwrite(c->b, 1, (size_t)c->len, f) : 0;
    fclose(f);
    return (int)n == c->len;
}

static int OdfZipOut(OOZip *z, const char *mime, Buf *content, Buf *styles, Buf *meta)
{
    Buf mf;
    memset(&mf, 0, sizeof(mf));
    Bs(&mf, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    Bs(&mf, "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.2\">");
    Bf(&mf, "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.2\" manifest:media-type=\"%s\"/>", mime);
    Bs(&mf, "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/>");
    Bs(&mf, "<manifest:file-entry manifest:full-path=\"styles.xml\" manifest:media-type=\"text/xml\"/>");
    Bs(&mf, "<manifest:file-entry manifest:full-path=\"meta.xml\" manifest:media-type=\"text/xml\"/>");
    Bs(&mf, "</manifest:manifest>");

    memset(z, 0, sizeof(*z));
    z->own = 1;
    OOZipSet(z, "mimetype", mime, (int)strlen(mime));
    OOZipSet(z, "META-INF/manifest.xml", mf.b, mf.len);
    OOZipSet(z, "content.xml", content->b, content->len);
    OOZipSet(z, "styles.xml", styles->b, styles->len);
    OOZipSet(z, "meta.xml", meta->b, meta->len);
    free(mf.b);
    return 1;
}

/* flat ODF（.fodt/.fods/.fodp）保存时用：整个文档写成一个 XML，根元素是 office:document */
static int g_flatOut;
static const char *g_flatMime;

static void XmlHead(Buf *x)
{
    Bs(x, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    if (g_flatOut)
    {
        Bf(x, "<office:document office:mimetype=\"%s\"", g_flatMime ? g_flatMime : "application/vnd.oasis.opendocument.text");
    }
    else
    {
        Bs(x, "<office:document-content");
    }
    Bs(x, " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
          " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
          " xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
          " xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\""
          " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
          " xmlns:number=\"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0\""
          " xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\""
          " xmlns:svg=\"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0\""
          " xmlns:dc=\"http://purl.org/dc/elements/1.1/\""
          " xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\""
          " xmlns:xlink=\"http://www.w3.org/1999/xlink\""
          " office:version=\"1.2\">");
}

static void CommonStyles(Buf *x, Buf *sty)
{
    Bs(x, "<office:automatic-styles>");
    if (sty->len > 0) B(x, sty->b, sty->len);
    Bs(x, "</office:automatic-styles>");
}

static void MakeStyles(Buf *st, const char *body)
{
    Bs(st, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    Bs(st, "<office:document-styles xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
           " xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
           " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
           " xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\""
           " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
           " office:version=\"1.2\">");
    Bs(st, "<office:styles>");
    Bs(st, "<style:default-style style:family=\"paragraph\">"
           "<style:paragraph-properties fo:margin-top=\"0pt\" fo:margin-bottom=\"0pt\"/>"
           "<style:text-properties fo:font-size=\"12pt\"/></style:default-style>");
    if (body) Bs(st, body);
    Bs(st, "</office:styles></office:document-styles>");
}

static void MakeMeta(Buf *mt)
{
    Bs(mt, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    Bs(mt, "<office:document-meta xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
           " xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\" office:version=\"1.2\">");
    Bs(mt, "<office:meta><meta:generator>Quiddre Officer 1.1</meta:generator></office:meta>");
    Bs(mt, "</office:document-meta>");
}

/* ================= ODT 保存 ================= */

int OdtSave(const QDoc *d, const wchar_t *path)
{
    char p8[1024];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, 1023, NULL, NULL);

    Buf sty;
    memset(&sty, 0, sizeof(sty));

    /* 先扫一遍：收集字符样式 + 段落样式 */
    g_styN = 0;
    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        for (int r = 0; r < p->nrun; r++)
        {
            const QRun *rn = &p->runs[r];
            if (rn->kind != 0 || rn->len <= 0) continue;
            StyIdx(rn->size, rn->bold, rn->under, rn->italic, rn->vert, rn->face, rn->color);
        }
    }
    for (int i = 1; i <= g_styN; i++) StyXml(&sty, i);

    int nsty = 0;
    for (int i = 0; i < d->npar; i++) if (!d->paras[i].inTable) nsty++;
    for (int i = 1; i <= nsty; i++)
    {
        /* 找第 i 个非表格段落，取它的属性 */
        int k = 0;
        const QPara *p = NULL;
        for (int j = 0; j < d->npar; j++)
        {
            if (d->paras[j].inTable) continue;
            k++;
            if (k == i) { p = &d->paras[j]; break; }
        }
        if (!p) break;
        Bf(&sty, "<style:style style:name=\"P%d\" style:family=\"paragraph\"><style:paragraph-properties", i);
        if (p->align == 1) Bs(&sty, " fo:text-align=\"center\"");
        else if (p->align == 2) Bs(&sty, " fo:text-align=\"end\"");
        if (p->indent) Bs(&sty, " fo:text-indent=\"0.74cm\"");
        if (p->sb > 0) Bf(&sty, " fo:margin-top=\"%dpt\"", p->sb);
        if (p->sa > 0) Bf(&sty, " fo:margin-bottom=\"%dpt\"", p->sa);
        if (p->line == 1) Bs(&sty, " fo:line-height=\"150%\"");
        else if (p->line == 2) Bs(&sty, " fo:line-height=\"200%\"");
        Bs(&sty, "/>");
        if (p->list)
        {
            Bs(&sty, "<style:list-level-properties text:min-label-width=\"0.6cm\"/>");
        }
        Bs(&sty, "</style:style>");
    }

    Buf c;
    memset(&c, 0, sizeof(c));
    XmlHead(&c);
    CommonStyles(&c, &sty);
    Bs(&c, "<office:body><office:text>");

    int pi = 0, curTbl = -1, lastRowPar = -1;
    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];

        if (p->inTable)
        {
            int cols = (p->tbl >= 0 && p->tbl < d->ntbl) ? d->tbls[p->tbl].cols : 1;
            if (cols < 1) cols = 1;

            if (curTbl != p->tbl)
            {
                if (curTbl >= 0) Bs(&c, "</table:table>");
                curTbl = p->tbl;
                Bf(&c, "<table:table table:name=\"Table%d\">", p->tbl + 1);
                for (int k = 0; k < cols; k++)
                {
                    int w = (p->tbl >= 0 && p->tbl < d->ntbl) ? d->tbls[p->tbl].colw[k] : 112;
                    char cm[32];
                    PxToCm(cm, sizeof(cm), (double)w);
                    Bf(&c, "<table:table-column table:style-name=\"co%d\"/>", k + 1);
                    (void)cm;
                }
                Bs(&c, "<table:table-row>");
                Bs(&c, "<table:table-cell office:value-type=\"string\"><text:p>");
            }
            else if (lastRowPar >= 0 && d->paras[lastRowPar].row != p->row)
            {
                Bs(&c, "</table:table-row><table:table-row>");
                Bs(&c, "<table:table-cell office:value-type=\"string\"><text:p>");
            }
            lastRowPar = i;

            /* 逐 run、逐字符输出，遇到分隔符就换格 */
            int cell = 0;
            for (int r = 0; r < p->nrun; r++)
            {
                const QRun *rn = &p->runs[r];
                if (rn->kind != 0) continue;
                int k = 0;
                while (k < rn->len)
                {
                    int s0 = k;
                    while (k < rn->len && rn->text[k] != QCELL_CH) k++;
                    if (k > s0) RunToXmlFmt(&c, rn->text + s0, k - s0, rn);
                    if (k < rn->len && rn->text[k] == QCELL_CH)
                    {
                        Bs(&c, "</text:p></table:table-cell>");
                        cell++;
                        int cs = (cell < QTBL_MAXCOL && p->cspan[cell]) ? p->cspan[cell] : 1;
                        int rs = (cell < QTBL_MAXCOL && p->crspan[cell]) ? p->crspan[cell] : 1;
                        Bs(&c, "<table:table-cell office:value-type=\"string\"");
                        if (cs > 1) Bf(&c, " table:number-columns-spanned=\"%d\"", cs);
                        if (rs > 1) Bf(&c, " table:number-rows-spanned=\"%d\"", rs);
                        Bs(&c, "><text:p>");
                        k++;
                    }
                }
            }
            /* 补空格子到列数 */
            while (cell + 1 < cols)
            {
                Bs(&c, "</text:p></table:table-cell><table:table-cell office:value-type=\"string\"><text:p>");
                cell++;
            }
            Bs(&c, "</text:p></table:table-cell>");

            if (i + 1 >= d->npar || !d->paras[i + 1].inTable || d->paras[i + 1].tbl != p->tbl)
            {
                Bs(&c, "</table:table-row></table:table>");
                curTbl = -1;
                lastRowPar = -1;
            }
            continue;
        }

        if (curTbl >= 0) { Bs(&c, "</table:table-row></table:table>"); curTbl = -1; lastRowPar = -1; }

        pi++;
        Bf(&c, "<text:p text:style-name=\"P%d\">", pi);
        for (int r = 0; r < p->nrun; r++)
        {
            const QRun *rn = &p->runs[r];
            if (rn->kind != 0 || rn->len <= 0) continue;
            RunToXmlFmt(&c, rn->text, rn->len, rn);
        }
        Bs(&c, "</text:p>");
    }
    if (curTbl >= 0) Bs(&c, "</table:table-row></table:table>");
    Bs(&c, "</office:text></office:body></office:document-content>");

    if (g_flatOut)
    {
        int fr = FlatWrite(&c, p8);
        free(c.b); free(sty.b);
        return fr;
    }

    Buf st, mt;
    memset(&st, 0, sizeof(st));
    memset(&mt, 0, sizeof(mt));
    MakeStyles(&st, NULL);
    MakeMeta(&mt);

    OOZip z;
    OdfZipOut(&z, "application/vnd.oasis.opendocument.text", &c, &st, &mt);
    int ok = OOZipWrite(&z, p8);
    OOZipFree(&z);

    free(c.b); free(st.b); free(mt.b); free(sty.b);
    return ok;
}

/* ================= ODS ================= */

#define ODS_MAXROW 4000
#define ODS_MAXCOL 32

/* 4.5：ODS 的数字格式 —— 先收 <number:*式样> 的定义，再把 table-cell 样式指过来 */
static char g_nsName[64][48];
static int  g_nsFmt[64];
static int  g_nsN;

static char g_csName[64][48];
static int  g_csFmt[64];
static int  g_csN;

static void NumStylesScan2(const char *xml, const char *end, int reset)
{
    if (reset) { g_nsN = 0; g_csN = 0; }
    for (const char *p = xml; p < end; )
    {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        if (!lt) break;
        const char *te = TagEnd(lt, end);
        if (!te) break;

        int isPct = !strncmp(lt, "<number:percentage-style", 24);
        int isCur = !strncmp(lt, "<number:currency-style", 22);
        int isNum = !strncmp(lt, "<number:number-style", 20);
        if (isPct || isCur || isNum)
        {
            int nl = 0;
            const char *nmv = Attr(lt, te, "style:name=", &nl);
            if (nmv && nl > 0 && nl < 47 && g_nsN < 64)
            {
                int f = 0;
                if (isPct) f = 3;
                else if (isCur) f = 4;
                else
                {
                    /* 小数位 / 千分位挂在里面的 <number:number …/> 上，不在外层 style 标签上 */
                    const char *in2 = strstr(lt, "<number:number ");
                    const char *ce2 = strstr(lt, "</number:number-style>");
                    const char *at = lt, *ae = te;
                    if (in2 && (!ce2 || in2 < ce2))
                    {
                        const char *ie = memchr(in2, '>', (size_t)(end - in2));
                        if (ie) { at = in2; ae = ie + 1; }
                    }
                    int gl = 0, grp = 0;
                    const char *gv = Attr(at, ae, "number:grouping=", &gl);
                    if (gv && gl > 0 && !strncmp(gv, "true", 4)) grp = 1;   /* 是 true/false，不是数字 */
                    int dp = AttrInt(at, ae, "number:decimal-places=", -1);
                    if (dp < 0) dp = AttrInt(at, ae, "number:min-decimal-places=", -1);
                    if (grp) f = 2;
                    else if (dp > 0) f = 1;
                    else if (dp == 0) f = 5;
                }
                memcpy(g_nsName[g_nsN], nmv, (size_t)nl);
                g_nsName[g_nsN][nl] = 0;
                g_nsFmt[g_nsN] = f;
                g_nsN++;
            }
        }
        else if (!strncmp(lt, "<style:style", 12))
        {
            int fl = 0;
            const char *fam = Attr(lt, te, "style:family=", &fl);
            int dl = 0;
            const char *dsn = Attr(lt, te, "style:data-style-name=", &dl);
            if (fam && fl == 10 && !strncmp(fam, "table-cell", 10) && dsn && dl > 0 && dl < 47 && g_csN < 64)
            {
                int f = 0;
                for (int k = 0; k < g_nsN; k++)
                    if ((int)strlen(g_nsName[k]) == dl && !strncmp(g_nsName[k], dsn, (size_t)dl)) { f = g_nsFmt[k]; break; }
                if (f)
                {
                    int nl2 = 0;
                    const char *snm = Attr(lt, te, "style:name=", &nl2);
                    if (snm && nl2 > 0 && nl2 < 47)
                    {
                        memcpy(g_csName[g_csN], snm, (size_t)nl2);
                        g_csName[g_csN][nl2] = 0;
                        g_csFmt[g_csN] = f;
                        g_csN++;
                    }
                }
            }
        }
        p = te;
    }
}

static void NumStylesScan(const char *xml, const char *end)
{
    NumStylesScan2(xml, end, 1);
}

static int CellStyleFmt(const char *nm, int n)
{
    if (!nm || n <= 0) return 0;
    for (int k = 0; k < g_csN; k++)
        if ((int)strlen(g_csName[k]) == n && !strncmp(g_csName[k], nm, (size_t)n)) return g_csFmt[k];
    return 0;
}

typedef struct {
    wchar_t *t;
    int spanC, spanR, rep;
    int numeric;
    wchar_t *a;      /* 3.6：这格的批注正文（office:annotation） */
    wchar_t *au;     /* 3.6：批注作者 */
    int fmt;         /* 4.5：数字格式（0 常规 / 1 两位小数 / 2 千分位 / 3 百分比 / 4 货币 / 5 整数） */
} OdsCell;

/* 拆开：.ods 与 .fods（flat，整份 XML 一个文件）共用这份解析 */
static int OdsTableInto(QRef *s, const char *xml, int len)
{
    OdsCell *cells = (OdsCell *)calloc((size_t)ODS_MAXROW * ODS_MAXCOL, sizeof(OdsCell));
    if (!cells) return 0;

    const char *p = xml, *end = xml + len;
    int inSheet = 0, done = 0;
    int row = -1, col = 0;
    int maxRow = 0, maxCol = 0;
    int cellActive = 0;
    int curFmt = 0;
    int numLock = 0, tpSeen = 0;
    int curSpanC = 1, curSpanR = 1, curNum = 0, curRep = 1, curRowRep = 1;
    Buf ctext, abuf, aubuf;
    memset(&ctext, 0, sizeof(ctext));
    memset(&abuf, 0, sizeof(abuf));
    memset(&aubuf, 0, sizeof(aubuf));
    int anno = 0, creator = 0;

    while (p < end && !done)
    {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        if (!lt) break;

        /* 文字：只收当前格里 */
        if (lt > p && cellActive && (!numLock || anno) && row >= 0 && col < ODS_MAXCOL &&
            !XmlPad(p, (int)(lt - p)))
        {
            wchar_t *w = U8ToW(p, (int)(lt - p), NULL);
            if (w)
            {
                char u8[4096];
                int k = WideCharToMultiByte(CP_UTF8, 0, w, (int)wcslen(w), u8, 4095, NULL, NULL);
                if (k > 0) B(anno ? (creator ? &aubuf : &abuf) : &ctext, u8, k);
                free(w);
            }
        }

        if (lt + 1 < end && lt[1] == '!') { const char *e = strstr(lt, "-->"); p = e ? e + 3 : end; continue; }
        if (lt + 1 < end && lt[1] == '?') { const char *e = TagEnd(lt, end); p = e ? e : end; continue; }

        if (lt + 1 < end && lt[1] == '/')
        {
            const char *te = TagEnd(lt, end);
            if (!te) break;
            if (!strncmp(lt + 2, "office:annotation", 17))
            {
                anno = 0;
                creator = 0;
                p = te;
                continue;
            }
            if (creator && (!strncmp(lt + 2, "dc:creator", 10) || !strncmp(lt + 2, "meta:creator", 12)))
            {
                creator = 0;
                p = te;
                continue;
            }
            if (!strncmp(lt + 2, "table:table-cell", 16) || !strncmp(lt + 2, "table:covered-table-cell", 24))
            {
                if (cellActive && row >= 0 && col < ODS_MAXCOL && row < ODS_MAXROW)
                {
                    int rep = curRep;
                    int wn = 0;
                    wchar_t *w = U8ToW(ctext.b ? ctext.b : "", ctext.len, &wn);
                    for (int k = 0; k < rep && col + k < ODS_MAXCOL; k++)
                    {
                        int idx = row * ODS_MAXCOL + col + k;
                        cells[idx].spanC = curSpanC;
                        cells[idx].spanR = curSpanR;
                        cells[idx].numeric = curNum;
                        cells[idx].fmt = curFmt;
                        if (w && wn > 0)
                        {
                            cells[idx].t = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(wn + 1));
                            if (cells[idx].t) { memcpy(cells[idx].t, w, sizeof(wchar_t) * (size_t)wn); cells[idx].t[wn] = 0; }
                        }
                    }
                    free(w);
                    if (abuf.len > 0 && row >= 0 && col < ODS_MAXCOL && row < ODS_MAXROW)
                    {
                        int ai = row * ODS_MAXCOL + col;
                        int an = 0;
                        wchar_t *aw = U8ToW(abuf.b ? abuf.b : "", abuf.len, &an);
                        if (aw) cells[ai].a = aw;
                        if (aubuf.len > 0)
                        {
                            int un = 0;
                            wchar_t *uw = U8ToW(aubuf.b ? aubuf.b : "", aubuf.len, &un);
                            if (uw) cells[ai].au = uw;
                        }
                        abuf.len = 0;
                        if (abuf.b) abuf.b[0] = 0;
                        aubuf.len = 0;
                        if (aubuf.b) aubuf.b[0] = 0;
                    }
                    col += rep;
                    if (col > maxCol) maxCol = col;
                }
                cellActive = 0;
                ctext.len = 0;
                if (ctext.b) ctext.b[0] = 0;
            }
            else if (!strncmp(lt + 2, "table:table-row", 15))
            {
                col = 0;   /* 行号在开标签时已经加过 */
                if (curRowRep > 1)   /* 3.6：number-rows-repeated 的空行要按重复数跳过 */
                {
                    row += curRowRep - 1;
                    if (row > maxRow) maxRow = row;
                    curRowRep = 1;
                }
            }
            else if (!strncmp(lt + 2, "table:table", 11))
            {
                done = 1;
            }
            p = te;
            continue;
        }

        const char *te = TagEnd(lt, end);
        if (!te) break;

        if (!strncmp(lt, "<table:table ", 13) || !strncmp(lt, "<table:table>", 13))
        {
            size_t l2 = 12;
            if (lt[l2] == ' ' || lt[l2] == '>') inSheet = 1;
            p = te;
            continue;
        }
        if (!strncmp(lt, "<table:table-row", 16))
        {
            if (inSheet)
            {
                row++;
                col = 0;
                if (row > maxRow) maxRow = row;
                curRowRep = AttrInt(lt, te, "table:number-rows-repeated=", 1);
                if (curRowRep < 1) curRowRep = 1;
                if (curRowRep > 128) curRowRep = 128;
            }
            p = te;
            continue;
        }
        if (!strncmp(lt, "<office:annotation", 18))
        {
            anno = 1;
            creator = 0;
            abuf.len = 0;
            if (abuf.b) abuf.b[0] = 0;
            aubuf.len = 0;
            if (aubuf.b) aubuf.b[0] = 0;
            p = te;
            continue;
        }
        if (anno && (!strncmp(lt, "<dc:creator", 11) || !strncmp(lt, "<meta:creator", 13)))
        {
            creator = 1;
            p = te;
            continue;
        }
        if (!strncmp(lt, "<table:table-cell", 17) || !strncmp(lt, "<table:covered-table-cell", 25))
        {
            if (!inSheet) { p = te; continue; }
            cellActive = 1;
            tpSeen = 0;
            numLock = 0;
            ctext.len = 0;
            if (ctext.b) ctext.b[0] = 0;
            curSpanC = AttrInt(lt, te, "table:number-columns-spanned=", 1);
            curSpanR = AttrInt(lt, te, "table:number-rows-spanned=", 1);
            curRep = AttrInt(lt, te, "table:number-columns-repeated=", 1);
            {
                int sl = 0;
                const char *sv = Attr(lt, te, "table:style-name=", &sl);
                curFmt = sv ? CellStyleFmt(sv, sl) : 0;
            }
            if (curRep < 1) curRep = 1;
            if (curRep > 64) curRep = 64;
            if (curSpanC < 1) curSpanC = 1;
            if (curSpanR < 1) curSpanR = 1;
            int nl2 = 0;
            const char *vt = Attr(lt, te, "office:value-type=", &nl2);
            curNum = (vt && nl2 == 5 && !strncmp(vt, "float", 5)) ? 1 : 0;
            if (curNum)
            {
                numLock = 1;
                /* 数值优先用 office:value，避免显示值带格式 */
                int vl = 0;
                const char *vv = Attr(lt, te, "office:value=", &vl);
                if (vv && vl > 0)
                {
                    char buf[64];
                    int k = vl < 63 ? vl : 63;
                    memcpy(buf, vv, (size_t)k);
                    buf[k] = 0;
                    if (!strchr(buf, 'E') && !strchr(buf, 'e') && strchr(buf, '.'))
                    {
                        int l3 = (int)strlen(buf);
                        while (l3 > 0 && buf[l3 - 1] == '0') buf[--l3] = 0;
                        if (l3 > 0 && buf[l3 - 1] == '.') buf[--l3] = 0;
                    }
                    B(&ctext, buf, (int)strlen(buf));
                }
            }
            /* 自闭合的格（<table:covered-table-cell/>）当场结算 */
            if (te - lt >= 2 && te[-2] == '/' && cellActive && row >= 0 && col < ODS_MAXCOL && row < ODS_MAXROW)
            {
                int rep2 = curRep;
                int wn2 = 0;
                wchar_t *w2 = U8ToW(ctext.b ? ctext.b : "", ctext.len, &wn2);
                for (int k2 = 0; k2 < rep2 && col + k2 < ODS_MAXCOL; k2++)
                {
                    int ix2 = row * ODS_MAXCOL + col + k2;
                    cells[ix2].spanC = curSpanC;
                    cells[ix2].spanR = curSpanR;
                    cells[ix2].numeric = curNum;
                    cells[ix2].fmt = curFmt;
                    if (w2 && wn2 > 0)
                    {
                        cells[ix2].t = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(wn2 + 1));
                        if (cells[ix2].t) { memcpy(cells[ix2].t, w2, sizeof(wchar_t) * (size_t)wn2); cells[ix2].t[wn2] = 0; }
                    }
                }
                free(w2);
                col += rep2;
                if (col > maxCol) maxCol = col;
                cellActive = 0;
                ctext.len = 0;
                if (ctext.b) ctext.b[0] = 0;
            }
            p = te;
            continue;
        }
        if (!strncmp(lt, "<text:p", 7))
        {
            if (cellActive && ctext.len > 0 && tpSeen > 0) B(&ctext, " ", 1);
            tpSeen++;
            p = te;
            continue;
        }
        p = te;
    }

    /* 尾部全空的行列裁掉：ODS 常把 1024 列/上千行声明在标签里，不裁会显示成大片空白 */
    if (maxCol > ODS_MAXCOL) maxCol = ODS_MAXCOL;
#define OdsBlank(cc) ((!(cc)->t || !(cc)->t[0] || WOnlyWs((cc)->t)) && !(cc)->a)
    while (maxCol > 1)
    {
        int c = maxCol - 1, empty = 1;
        for (int r = 0; r <= maxRow && empty; r++)
        {
            OdsCell *cc = &cells[r * ODS_MAXCOL + c];
            if (!OdsBlank(cc) || cc->spanC > 1 || cc->spanR > 1) empty = 0;
        }
        if (!empty) break;
        maxCol--;
    }
    while (maxRow > 0)
    {
        int r = maxRow, empty = 1;
        for (int c = 0; c < maxCol && empty; c++)
        {
            OdsCell *cc = &cells[r * ODS_MAXCOL + c];
            if (!OdsBlank(cc) || cc->spanC > 1 || cc->spanR > 1) empty = 0;
        }
        if (!empty) break;
        maxRow--;
    }

    /* 落进模型 */
    int rows = maxRow + 1, cols = maxCol;
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    if (cols > QREF_MAXCOL) cols = QREF_MAXCOL;
    QRefReset(s, rows, cols);

    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++)
        {
            OdsCell *cc = &cells[r * ODS_MAXCOL + c];
            if (cc->t && cc->t[0]) { TrimW(cc->t); if (cc->t[0]) QRefSetCell(s, r, c, cc->t); }
            if (cc->fmt > 0) QRefSetFmt(s, r, c, cc->fmt);
            if (cc->spanC > 1 || cc->spanR > 1)
                QRefAddMerge(s, r, c, r + cc->spanR - 1, c + cc->spanC - 1);
            if (cc->a)
            {
                wchar_t at[512];
                wcsncpy(at, cc->a, 511);
                at[511] = 0;
                QRefCmtAdd(s, r, c, cc->au && cc->au[0] ? cc->au : L"未署名", at);
            }
        }

    for (int i = 0; i < ODS_MAXROW * ODS_MAXCOL; i++) { free(cells[i].t); free(cells[i].a); free(cells[i].au); }
    free(cells);
    free(ctext.b);
    free(abuf.b);
    free(aubuf.b);
    return 1;
}

/* 3.6：账本表还原，口径与 xlsx 侧一致 */
static void OdsApplyLedger(QRef *s, const QRef *lg, int nsheet)
{
    int curSheet = -1, prevS = -1, prevR = -1, prevC = -1;
#define OdsLI(w) ((w) ? (int)wcstol(w, NULL, 10) : 0)
    for (int r = 0; r < lg->rows; r++)
    {
        const wchar_t *t = QRefCell(lg, r, 0);
        if (!t || (t[0] != L'T' && t[0] != L'R' && t[0] != L'C')) continue;
        int sidx = OdsLI(QRefCell(lg, r, 1)) - 1;
        if (sidx < 0 || sidx >= nsheet) continue;
        if (sidx != curSheet)
        {
            if (!QRefSheetSelect(s, sidx)) continue;
            curSheet = sidx;
        }
        if (t[0] == L'T') { QRefSetTrack(s, OdsLI(QRefCell(lg, r, 4))); continue; }
        int rr = OdsLI(QRefCell(lg, r, 2)), cc = OdsLI(QRefCell(lg, r, 3));
        if (rr <= 0 || cc <= 0) continue;
        rr--;
        cc--;
        if (!QRefEnsure(s, rr + 1, cc + 1)) continue;
        if (t[0] == L'R') { QRefRevMark(s, rr, cc, OdsLI(QRefCell(lg, r, 4))); continue; }
        if (sidx != prevS || rr != prevR || cc != prevC)
        {
            while (QRefCmtDelLast(s, rr, cc) > 0) { }
            prevS = sidx;
            prevR = rr;
            prevC = cc;
        }
        const wchar_t *wa = QRefCell(lg, r, 4), *wv = QRefCell(lg, r, 5), *wt = QRefCell(lg, r, 6);
        int k = QRefCmtAdd(s, rr, cc, wa && wa[0] ? wa : L"未署名", wt ? wt : L"");
        if (k > 0 && OdsLI(wv)) QRefCmtSolve(s, k - 1);
    }
#undef OdsLI
}

/* 3.6：ODS 一个包里可以有多张表，逐段解析；末位 _qrev 是账本，不占用户表位 */
static int OdsBodyInto(QRef *s, const char *xml, int len, int reset)
{
    /* 4.5：样式定义在这份 XML 的 automatic-styles 里，先整份扫一遍再逐表解析 */
    NumStylesScan2(xml, xml + len, reset);

    const char *p = xml, *end = xml + len;
    const char *led = NULL;
    int ledLen = 0, got = 0;

    while (p + 12 <= end)
    {
        const char *o = NULL;
        for (const char *q = p; q + 13 <= end; q++)
            if (!strncmp(q, "<table:table", 12) && (q[12] == ' ' || q[12] == '>')) { o = q; break; }
        if (!o) break;
        const char *c = NULL;
        for (const char *q = o; q + 14 <= end; q++)
            if (!memcmp(q, "</table:table>", 14)) { c = q; break; }
        if (!c) break;

        int segLen = (int)(c - o) + 14;
        char nm[80];
        nm[0] = 0;
        const char *te = TagEnd(o, c);
        if (te)
        {
            int nl = 0;
            const char *nv = Attr(o, te, "table:name=", &nl);
            if (nv && nl > 0 && nl < 79) { memcpy(nm, nv, (size_t)nl); nm[nl] = 0; }
        }

        if (!strcmp(nm, "_qrev")) { led = o; ledLen = segLen; p = c + 14; continue; }

        if (got == 0)
        {
            if (!OdsTableInto(s, o, segLen)) { fprintf(stderr, "INTO fail seg=%d\n", segLen); break; }
            if (nm[0])
            {
                int wn = 0;
                wchar_t *w0 = U8ToW(nm, (int)strlen(nm), &wn);
                if (w0) { QRefSheetRename(s, 0, w0); free(w0); }
            }
        }
        else
        {
            int wn = 0;
            wchar_t *w = U8ToW(nm[0] ? nm : "Sheet", (int)strlen(nm), &wn);
            if (!w) break;
            int okAdd = QRefSheetAdd(s, w) >= 0;
            free(w);
            if (!okAdd) break;
            if (!OdsTableInto(s, o, segLen)) { QRefSheetDel(s, s->cur); break; }
            w = U8ToW(nm[0] ? nm : "Sheet", (int)strlen(nm), &wn);
            if (w) { QRefSheetRename(s, s->cur, w); free(w); }
        }
        got++;
        p = c + 14;
    }

    if (got == 0) return 0;

    if (led)
    {
        QRef t;
        QRefInit(&t);
        if (OdsTableInto(&t, led, ledLen))
        {
            const wchar_t *h0 = QRefCell(&t, 0, 0), *h6 = QRefCell(&t, 0, 6);
            if (h0 && h6 && !wcscmp(h0, L"类型") && !wcscmp(h6, L"正文"))
                OdsApplyLedger(s, &t, got);
        }
        QRefFree(&t);
    }

    if (got > 1 && s->cur != 0) QRefSheetSelect(s, 0);
    s->dirty = 0;   /* 3.7：刚打开的文件不该顶着「未保存」 */
    return 1;
}

int OdsLoadBody(QRef *s, const char *xml, int len)
{
    return OdsBodyInto(s, xml, len, 1);
}

int OdsLoad(QRef *s, const wchar_t *path)
{
    char p8[1024];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, 1023, NULL, NULL);

    OOZip z;
    if (!OOZipRead(&z, p8)) return 0;

    int len = 0;
    char *xml = ZipCopy(&z, "content.xml", &len);
    if (!xml || len <= 0) { free(xml); OOZipFree(&z); return 0; }

    int slen = 0, hadSty = 0;
    char *sx = ZipCopy(&z, "styles.xml", &slen);
    if (sx && slen > 0) { NumStylesScan2(sx, sx + slen, 1); hadSty = 1; }
    free(sx);

    /* 有 styles.xml 时，content.xml 只补它自己的格子样式，别把表格清空 */
    int ok = OdsBodyInto(s, xml, len, !hadSty);
    free(xml);
    OOZipFree(&z);
    return ok;
}

/* 3.6：取第 i 张表的只读视图（当前表直接复用，其余读槽） */
static void OdsSheetOf(const QRef *s, int i, QRef *out)
{
    memset(out, 0, sizeof(*out));
    if (i == s->cur) { memcpy(out, s, sizeof(QRef)); return; }
    const QRefSheet *sh = &s->slots[i];
    out->rows = sh->rows;
    out->cols = sh->cols;
    out->c = sh->c;
    out->rh = sh->rh;
    memcpy(out->cw, sh->cw, sizeof(out->cw));
    memcpy(out->mg, sh->mg, sizeof(out->mg));
    out->nmg = sh->nmg;
    out->frzR = sh->frzR;
    out->frzC = sh->frzC;
    out->hid = sh->hid;
    out->cmts = sh->cmts;
    out->ncmt = sh->ncmt;
    out->cacmt = sh->cacmt;
    out->track = sh->track;
}

static void OdsCellStr(Buf *c, const wchar_t *t)
{
    if (!t || !t[0]) { Bs(c, "<table:table-cell/>"); return; }
    Bs(c, "<table:table-cell office:value-type=\"string\"><text:p>");
    Bw(c, t, (int)wcslen(t), 1);
    Bs(c, "</text:p></table:table-cell>");
}

/* 3.6：账本要写吗（口径同 xlsx：有修订、开关，或某格不止一条批注） */
static int OdsLedgerNeeded(const QRef *s, int nsheet)
{
    for (int i = 0; i < nsheet; i++)
    {
        const wchar_t *nm = QRefSheetName(s, i);
        if (nm && !wcscmp(nm, L"_qrev")) return 0;
    }
    for (int i = 0; i < nsheet; i++)
    {
        QRef one;
        OdsSheetOf(s, i, &one);
        if (QRefTrack(&one)) return 1;
        int ncm = one.ncmt > 512 ? 512 : one.ncmt;
        for (int k = 0; k < ncm; k++)
            if (QRefCmtCountAt(&one, one.cmts[k].r, one.cmts[k].c) > 1) return 1;
        for (int r = 0; r < one.rows; r++)
            for (int c = 0; c < one.cols; c++)
                if (QRefCellRev(&one, r, c) > 0) return 1;
    }
    return 0;
}

/* 3.6：隐藏账本表 —— table:visibility="collapse" 让它在 LibreOffice 里也是折叠的 */
static void OdsLedgerTable(const QRef *s, int nsheet, Buf *c)
{
    static const wchar_t *hdr[7] = { L"类型", L"表", L"行", L"列", L"作者或类型", L"已处理", L"正文" };
    Bs(c, "<table:table table:name=\"_qrev\" table:style-name=\"qrLed\" "
          "table:visibility=\"collapse\" table:print=\"false\">");
    for (int i = 0; i < 7; i++) Bs(c, "<table:table-column/>");

    Bs(c, "<table:table-row>");
    for (int i = 0; i < 7; i++) OdsCellStr(c, hdr[i]);
    Bs(c, "</table:table-row>");

    for (int i = 0; i < nsheet; i++)
    {
        QRef one;
        OdsSheetOf(s, i, &one);
        wchar_t wsheet[16], wtmp[16];
        swprintf(wsheet, 16, L"%d", i + 1);

        Bs(c, "<table:table-row>");
        OdsCellStr(c, L"T");
        OdsCellStr(c, wsheet);
        OdsCellStr(c, L"");
        OdsCellStr(c, L"");
        swprintf(wtmp, 16, L"%d", QRefTrack(&one));
        OdsCellStr(c, wtmp);
        OdsCellStr(c, L"");
        OdsCellStr(c, L"");
        Bs(c, "</table:table-row>");

        for (int r = 0; r < one.rows; r++)
            for (int k = 0; k < one.cols; k++)
            {
                int rv = QRefCellRev(&one, r, k);
                if (rv <= 0) continue;
                wchar_t wr[16], wc[16], wk[16];
                swprintf(wr, 16, L"%d", r + 1);
                swprintf(wc, 16, L"%d", k + 1);
                swprintf(wk, 16, L"%d", rv);
                Bs(c, "<table:table-row>");
                OdsCellStr(c, L"R");
                OdsCellStr(c, wsheet);
                OdsCellStr(c, wr);
                OdsCellStr(c, wc);
                OdsCellStr(c, wk);
                OdsCellStr(c, L"");
                OdsCellStr(c, L"");
                Bs(c, "</table:table-row>");
            }

        int ncm = one.ncmt > 512 ? 512 : one.ncmt;
        for (int k = 0; k < ncm; k++)
        {
            const QRefCmt *cm = QRefCmtRef(&one, k);
            if (!cm || !cm->text[0]) continue;
            wchar_t wr[16], wc[16], ws[8];
            swprintf(wr, 16, L"%d", cm->r + 1);
            swprintf(wc, 16, L"%d", cm->c + 1);
            swprintf(ws, 8, L"%d", cm->solved ? 1 : 0);
            Bs(c, "<table:table-row>");
            OdsCellStr(c, L"C");
            OdsCellStr(c, wsheet);
            OdsCellStr(c, wr);
            OdsCellStr(c, wc);
            OdsCellStr(c, cm->author);
            OdsCellStr(c, ws);
            OdsCellStr(c, cm->text);
            Bs(c, "</table:table-row>");
        }
    }
    Bs(c, "</table:table>");
}

/* 3.6 自检：造一份「两表 + 一格两条批注 + 修订开关 + 新增/删除」的 ods，导出再读回，
   把六个数字交给外壳打印。和 xlsx 的 --ledger-check 同一口径。 */
int OdsSelfCheck(const wchar_t *path, int *oExp, int *oImp, int *oSheet, int *oCmt2, int *oTrack, int *oRev)
{
    if (oExp) *oExp = 0;
    if (oImp) *oImp = 0;
    if (oSheet) *oSheet = 0;
    if (oCmt2) *oCmt2 = 0;
    if (oTrack) *oTrack = 0;
    if (oRev) *oRev = 0;
    QRef g;
    QRefInit(&g);
    QRefSheetRename(&g, 0, L"主表");
    QRefSetCell(&g, 0, 0, L"货");
    QRefSetCell(&g, 1, 0, L"S24");
    QRefSetCell(&g, 1, 1, L"12 台");
    QRefCmtAdd(&g, 1, 1, L"李工", L"第一次报价");
    QRefCmtAdd(&g, 1, 1, L"王工", L"第二次报价，含税");
    QRefSetTrack(&g, 1);
    QRefRevMark(&g, 2, 1, 1);
    QRefRevMark(&g, 3, 1, 2);
    QRefSheetAdd(&g, L"分店");
    QRefSetCell(&g, 0, 0, L"南山");
    QRefSheetSelect(&g, 0);

    int e = OdsSave(&g, path);
    if (oExp) *oExp = e;
    QRef r;
    QRefInit(&r);
    int m = OdsLoad(&r, path);
    if (oImp) *oImp = m;
    if (!m) { QRefFree(&r); QRefFree(&g); return 0; }
    if (oSheet) *oSheet = QRefSheetCount(&r);
    if (oCmt2) *oCmt2 = QRefCmtCountAt(&r, 1, 1);
    if (oTrack) *oTrack = QRefTrack(&r);
    if (oRev) *oRev = (QRefCellRev(&r, 2, 1) == 1 && QRefCellRev(&r, 3, 1) == 2) ? 1 : 0;
    int ok = (e && m && QRefSheetCount(&r) == 2 && QRefCmtCountAt(&r, 1, 1) == 2 &&
              QRefTrack(&r) == 1 && QRefCellRev(&r, 2, 1) == 1 && QRefCellRev(&r, 3, 1) == 2);
    QRefFree(&r);
    QRefFree(&g);
    return ok;
}

int OdsSave(const QRef *s, const wchar_t *path)
{
    char p8[1024];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, 1023, NULL, NULL);

    Buf sty;
    memset(&sty, 0, sizeof(sty));
    g_styN = 0;

    int nsheet = (s->nslots > 0 && s->slots) ? s->nslots : 1;
    if (nsheet > QREF_MAXSHEET) nsheet = QREF_MAXSHEET;

    /* 3.6：每张表自己的列宽 / 行高样式，名字带表号，互不串 */
    for (int i = 0; i < nsheet; i++)
    {
        QRef one;
        OdsSheetOf(s, i, &one);
        for (int k = 0; k < one.cols && k < QREF_MAXCOL; k++)
        {
            int w = (one.cw[k] > 0) ? one.cw[k] : QREF_DEFCOLW;
            char cm[32];
            PxToCm(cm, sizeof(cm), (double)w);
            Bf(&sty, "<style:style style:name=\"co%d_%d\" style:family=\"table-column\">", i + 1, k + 1);
            Bf(&sty, "<style:table-column-properties style:column-width=\"%s\"/></style:style>", cm);
        }
        for (int r = 0; r < one.rows; r++)
        {
            int h = (one.rh && one.rh[r] > 0) ? one.rh[r] : 0;
            if (h <= 0) continue;
            char cm[32];
            PxToCm(cm, sizeof(cm), (double)h);
            Bf(&sty, "<style:style style:name=\"ro%d_%d\" style:family=\"table-row\">", i + 1, r + 1);
            Bf(&sty, "<style:table-row-properties style:row-height=\"%s\"/></style:style>", cm);
        }
    }
    /* 3.6：账本表的隐藏样式 —— ODF 的隐藏工作表就是 table:display="false"，LibreOffice 只认这个 */
    Bs(&sty, "<style:style style:name=\"qrLed\" style:family=\"table\">"
             "<style:table-properties table:display=\"false\" table:print=\"false\"/></style:style>");
    /* 3.6：修订底色，和界面上一模一样的浅绿 / 浅红 */
    Bs(&sty, "<style:style style:name=\"qrNew\" style:family=\"table-cell\">"
             "<style:table-cell-properties fo:background-color=\"#E9F7EC\"/></style:style>");
    Bs(&sty, "<style:style style:name=\"qrDel\" style:family=\"table-cell\">"
             "<style:table-cell-properties fo:background-color=\"#FCF0EF\"/></style:style>");

    /* 4.5：数字格式 —— 五条数据样式 + 对应格子样式（底色与修订叠在一起时各占一条） */
    int hasFmt = 0;
    for (int i = 0; i < nsheet && !hasFmt; i++)
    {
        QRef one;
        OdsSheetOf(s, i, &one);
        for (int r = 0; r < one.rows && !hasFmt; r++)
            for (int k = 0; k < one.cols && k < QREF_MAXCOL; k++)
                if (QRefCellFmt(&one, r, k) > 0) { hasFmt = 1; break; }
    }
    if (hasFmt)
    {
        Bs(&sty, "<number:number-style style:name=\"numF1\">"
                 "<number:number number:decimal-places=\"2\" number:min-integer-digits=\"1\" number:min-decimal-places=\"2\"/>"
                 "</number:number-style>");
        Bs(&sty, "<number:number-style style:name=\"numF2\">"
                 "<number:number number:decimal-places=\"2\" number:min-integer-digits=\"1\" number:min-decimal-places=\"2\" number:grouping=\"true\"/>"
                 "</number:number-style>");
        Bs(&sty, "<number:percentage-style style:name=\"numF3\">"
                 "<number:number number:decimal-places=\"2\" number:min-integer-digits=\"1\" number:min-decimal-places=\"2\"/>"
                 "<number:text>%</number:text></number:percentage-style>");
        Bs(&sty, "<number:currency-style style:name=\"numF4\">"
                 "<number:currency-symbol>\u00a5</number:currency-symbol>"
                 "<number:number number:decimal-places=\"2\" number:min-integer-digits=\"1\" number:min-decimal-places=\"2\" number:grouping=\"true\"/>"
                 "</number:currency-style>");
        Bs(&sty, "<number:number-style style:name=\"numF5\">"
                 "<number:number number:decimal-places=\"0\" number:min-integer-digits=\"1\"/>"
                 "</number:number-style>");
        for (int f = 1; f <= 5; f++)
            for (int rv = 0; rv <= 2; rv++)
            {
                Bf(&sty, "<style:style style:name=\"ce%d_%d\" style:family=\"table-cell\" style:data-style-name=\"numF%d\">", f, rv, f);
                if (rv == 1) Bs(&sty, "<style:table-cell-properties fo:background-color=\"#E9F7EC\"/>");
                else if (rv == 2) Bs(&sty, "<style:table-cell-properties fo:background-color=\"#FCF0EF\"/>");
                Bs(&sty, "</style:style>");
            }
    }

    Buf c;
    memset(&c, 0, sizeof(c));
    XmlHead(&c);
    CommonStyles(&c, &sty);
    Bs(&c, "<office:body><office:spreadsheet>");

    for (int i = 0; i < nsheet; i++)
    {
        QRef one;
        OdsSheetOf(s, i, &one);
        const wchar_t *nm = QRefSheetName(s, i);
        wchar_t defnm[32];
        if (!nm || !nm[0]) { swprintf(defnm, 32, L"Sheet%d", i + 1); nm = defnm; }

        /* 3.6：只写有内容的范围，别把整块 24 行空白也写进去（打印会多出空白页） */
        int maxR = 0, maxC = 0;
        for (int r = 0; r < one.rows; r++)
            for (int k = 0; k < one.cols && k < QREF_MAXCOL; k++)
            {
                const wchar_t *tt = QRefCell(&one, r, k);
                if ((tt && tt[0]) || QRefCellRev(&one, r, k) > 0) { if (r > maxR) maxR = r; if (k > maxC) maxC = k; }
            }
        for (int k = 0; k < one.ncmt && k < 512; k++)
        {
            const QRefCmt *cm = QRefCmtRef(&one, k);
            if (!cm) continue;
            if (cm->r > maxR) maxR = cm->r;
            if (cm->c > maxC) maxC = cm->c;
        }
        for (int k = 0; k < one.nmg && k < QREF_MAXMERGE; k++)
        {
            if (one.mg[k].r2 > maxR) maxR = one.mg[k].r2;
            if (one.mg[k].c2 > maxC) maxC = one.mg[k].c2;
        }
        int nrow = maxR + 1, ncol = maxC + 1;
        if (nrow > one.rows) nrow = one.rows;
        if (ncol > one.cols) ncol = one.cols;
        if (ncol > QREF_MAXCOL) ncol = QREF_MAXCOL;

        Bs(&c, "<table:table table:name=\"");
        Bw(&c, nm, (int)wcslen(nm), 1);
        Bs(&c, "\">");
        for (int k = 0; k < ncol; k++)
            Bf(&c, "<table:table-column table:style-name=\"co%d_%d\"/>", i + 1, k + 1);

        for (int r = 0; r < nrow; r++)
        {
            int rh = (one.rh && one.rh[r] > 0) ? one.rh[r] : 0;
            if (rh > 0) Bf(&c, "<table:table-row table:style-name=\"ro%d_%d\">", i + 1, r + 1);
            else Bs(&c, "<table:table-row>");
            for (int k = 0; k < ncol; k++)
            {
                int r1, c1, r2, c2;
                int isMergeHead = 0;
                if (QRefMergeAt(&one, r, k, &r1, &c1, &r2, &c2) && r1 == r && c1 == k) isMergeHead = 1;
                int covered = 0;
                if (QRefMergeAt(&one, r, k, &r1, &c1, &r2, &c2) && !(r1 == r && c1 == k)) covered = 1;
                if (covered)
                {
                    Bs(&c, "<table:covered-table-cell/>");
                    continue;
                }

                const wchar_t *t = QRefCell(&one, r, k);
                /* 3.6：只有整串真的是一个数才按数字写，否则一律字符串。
                   以前把 "1-3" 这种当成数字写进 office:value，LibreOffice 会把它读成 1，数据直接丢 */
                int num = 0;
                double dv = 0;
                char u8n[256];
                if (t && t[0])
                {
                    int okc = 1;
                    for (const wchar_t *q = t; *q; q++)
                    {
                        if (!((*q >= L'0' && *q <= L'9') || *q == L'.' || *q == L'-' || *q == L'+' || *q == L'e' || *q == L'E')) { okc = 0; break; }
                    }
                    if (okc)
                    {
                        int kn = WideCharToMultiByte(CP_UTF8, 0, t, -1, u8n, 255, NULL, NULL);
                        if (kn > 1)
                        {
                            char *ep = NULL;
                            dv = strtod(u8n, &ep);
                            if (ep && *ep == 0 && ep != u8n) num = 1;
                        }
                    }
                }
                Bs(&c, "<table:table-cell");
                if (isMergeHead)
                {
                    Bf(&c, " table:number-columns-spanned=\"%d\"", c2 - c1 + 1);
                    if (r2 > r1) Bf(&c, " table:number-rows-spanned=\"%d\"", r2 - r1 + 1);
                }
                int rv = QRefCellRev(&one, r, k);
                int cf = QRefCellFmt(&one, r, k);
                if (cf > 0 && cf <= 5) Bf(&c, " table:style-name=\"ce%d_%d\"", cf, rv);
                else if (rv == 1) Bs(&c, " table:style-name=\"qrNew\"");
                else if (rv == 2) Bs(&c, " table:style-name=\"qrDel\"");
                if (num)
                {
                    char nv[64];
                    snprintf(nv, sizeof(nv), "%.17g", dv);
                    Bf(&c, " office:value-type=\"float\" office:value=\"%s\"", nv);
                }
                else Bs(&c, " office:value-type=\"string\"");
                Bs(&c, ">");

                /* 3.6：批注（ODS 一格一条，多条按换行合进去，明细另记在账本表） */
                int nc = QRefCmtCountAt(&one, r, k);
                if (nc > 0)
                {
                    const QRefCmt *cm0 = QRefCmtRef(&one, QRefCmtIdxAt(&one, r, k, 0));
                    Bs(&c, "<office:annotation><dc:creator>");
                    Bw(&c, cm0 && cm0->author[0] ? cm0->author : L"未署名",
                        (int)wcslen(cm0 && cm0->author[0] ? cm0->author : L"未署名"), 1);
                    Bs(&c, "</dc:creator><text:p>");
                    for (int q = 0; q < nc; q++)
                    {
                        const QRefCmt *cm = QRefCmtRef(&one, QRefCmtIdxAt(&one, r, k, q));
                        if (!cm) continue;
                        if (q) Bs(&c, "<text:line-break/>");
                        if (cm->solved) Bs(&c, "[已处理] ");
                        Bw(&c, cm->text, (int)wcslen(cm->text), 1);
                    }
                    Bs(&c, "</text:p></office:annotation>");
                }

                Bs(&c, "<text:p>");
                if (t) Bw(&c, t, (int)wcslen(t), 1);
                Bs(&c, "</text:p></table:table-cell>");
            }
            Bs(&c, "</table:table-row>");
        }
        Bs(&c, "</table:table>");
    }

    if (OdsLedgerNeeded(s, nsheet)) OdsLedgerTable(s, nsheet, &c);

    Bs(&c, "</office:spreadsheet></office:body></office:document-content>");

    if (g_flatOut)
    {
        int fr = FlatWrite(&c, p8);
        free(c.b); free(sty.b);
        return fr;
    }

    Buf st, mt;
    memset(&st, 0, sizeof(st));
    memset(&mt, 0, sizeof(mt));
    MakeStyles(&st, NULL);
    MakeMeta(&mt);

    OOZip z;
    OdfZipOut(&z, "application/vnd.oasis.opendocument.spreadsheet", &c, &st, &mt);
    int ok = OOZipWrite(&z, p8);
    OOZipFree(&z);
    free(c.b); free(st.b); free(mt.b); free(sty.b);
    return ok;
}

/* ================= ODP ================= */

int OdpLoadBody(QSl *d, const char *xml, int len, const void *zv)
{
    /* flat 版（.fodp）没有包，图片取不到，zv 传 NULL 即可 */
    const OOZip *zp = (const OOZip *)zv;
    QSlFree(d);
    QSlInit(d);
    int page = 0;
    ClearPageBoxes(d, 0);

    const char *p = xml, *end = xml + len;
    int inPage = 0, notes = 0, pageSeen = 0;
    int box = -1;
    int bx = 0, by = 0, bw = 0, bh = 0, boxKind = 0;
    Buf btext;
    memset(&btext, 0, sizeof(btext));
    char imgHref[256];
    imgHref[0] = 0;

    while (p < end)
    {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        if (!lt) break;

        if (lt > p && box >= 0 && boxKind == 0)
        {
            wchar_t *w = U8ToW(p, (int)(lt - p), NULL);
            if (w)
            {
                char u8[4096];
                int k = WideCharToMultiByte(CP_UTF8, 0, w, (int)wcslen(w), u8, 4095, NULL, NULL);
                if (k > 0) B(&btext, u8, k);
                free(w);
            }
        }

        if (lt + 1 < end && lt[1] == '!') { const char *e = strstr(lt, "-->"); p = e ? e + 3 : end; continue; }
        if (lt + 1 < end && lt[1] == '?') { const char *e = TagEnd(lt, end); p = e ? e : end; continue; }

        if (lt + 1 < end && lt[1] == '/')
        {
            const char *te = TagEnd(lt, end);
            if (!te) break;
            if (!strncmp(lt + 2, "draw:page", 9))
            {
                inPage = 0;
            }
            else if (!strncmp(lt + 2, "draw:frame", 10) || !strncmp(lt + 2, "draw:g", 6))
            {
                /* 框结束：把收集到的内容落进模型 */
                if (box >= 0 && inPage && page < d->np)
                {
                    if (boxKind == 1 && imgHref[0])
                    {
                        int ilen = 0;
                        unsigned char *ib = zp ? OOZipGet(zp, imgHref, &ilen) : NULL;
                        if (ib && ilen > 0)
                        {
                            int bi = QSlAddImageBox(d, page, ib, ilen, bx, by, bw > 0 ? bw : 200, bh > 0 ? bh : 150);
                            (void)bi;
                        }
                        free(ib);
                    }
                    else if (btext.len > 0)
                    {
                        int wn = 0;
                        wchar_t *w = U8ToW(btext.b, btext.len, &wn);
                        if (w) CleanLines(w);
                        if (w && w[0])
                        {
                            int bi = QSlAddBox(d, page);
                            if (bi >= 0)
                            {
                                QSlBox *bb = &d->p[page].b[bi];
                                bb->x = bx; bb->y = by;
                                bb->w = bw > 0 ? bw : 600;
                                bb->h = bh > 0 ? bh : 80;
                                bb->pt = 18;
                                QSlSetText(d, page, bi, w);
                            }
                            free(w);
                        }
                    }
                }
                box = -1;
                boxKind = 0;
                btext.len = 0;
                if (btext.b) btext.b[0] = 0;
                imgHref[0] = 0;
            }
            p = te;
            continue;
        }

        const char *te = TagEnd(lt, end);
        if (!te) break;

        if (!strncmp(lt, "<draw:page", 10) && (lt[10] == ' ' || lt[10] == '>' || lt[10] == '\t' || lt[10] == '\r' || lt[10] == '\n'))
        {
            /* inPage 会在 </draw:page> 复位，所以另用 pageSeen 记住"已经开过页" */
            if (pageSeen)
            {
                int np2 = QSlAddPage(d, d->np - 1);
                if (np2 < 0) break;
                page = np2;
                ClearPageBoxes(d, page);
            }
            pageSeen = 1;
            inPage = 1;
            notes = 0;
            p = te;
            continue;
        }
        /* 备注页里的框不算正文框 */
        if (!strncmp(lt, "<presentation:notes", 19)) { notes = 1; p = te; continue; }
        if (!strncmp(lt, "</presentation:notes", 20)) { notes = 0; p = te; continue; }
        if (!strncmp(lt, "<draw:frame", 11) || !strncmp(lt, "<draw:g", 7) ||
            !strncmp(lt, "<draw:custom-shape", 18))
        {
            if (notes) { p = te; continue; }
            bx = (int)LenPx(lt, te, "svg:x=");
            by = (int)LenPx(lt, te, "svg:y=");
            bw = (int)LenPx(lt, te, "svg:width=");
            bh = (int)LenPx(lt, te, "svg:height=");
            box = 0;
            boxKind = 0;
            btext.len = 0;
            if (btext.b) btext.b[0] = 0;
            p = te;
            continue;
        }
        if (!strncmp(lt, "<draw:image", 11))
        {
            int nl = 0;
            const char *h = Attr(lt, te, "xlink:href=", &nl);
            if (h && nl > 0 && nl < 255)
            {
                memcpy(imgHref, h, (size_t)nl);
                imgHref[nl] = 0;
                boxKind = 1;
            }
            p = te;
            continue;
        }
        if (!strncmp(lt, "<text:p", 7))
        {
            if (box >= 0 && btext.len > 0) B(&btext, "\n", 1);
            p = te;
            continue;
        }
        p = te;
    }

    if (d->np == 0) QSlAddPage(d, 0);
    d->cur = 0;
    d->dirty = 0;
    free(btext.b);
    return 1;
}

int OdpLoad(QSl *d, const wchar_t *path)
{
    char p8[1024];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, 1023, NULL, NULL);

    OOZip z;
    if (!OOZipRead(&z, p8)) return 0;

    int len = 0;
    char *xml = ZipCopy(&z, "content.xml", &len);
    if (!xml || len <= 0) { free(xml); OOZipFree(&z); return 0; }

    int ok = OdpLoadBody(d, xml, len, &z);
    free(xml);
    OOZipFree(&z);
    return ok;
}

int OdpSave(const QSl *d, const wchar_t *path)
{
    char p8[1024];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, 1023, NULL, NULL);

    Buf c;
    memset(&c, 0, sizeof(c));
    XmlHead(&c);
    g_styN = 0;
    Buf sty;
    memset(&sty, 0, sizeof(sty));
    /* 页面里的文本框样式 */
    Bs(&sty, "<style:style style:name=\"gr1\" style:family=\"graphic\">"
             "<style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/></style:style>");
    Bs(&sty, "<style:style style:name=\"pr1\" style:family=\"presentation\">"
             "<style:paragraph-properties fo:text-align=\"start\"/></style:style>");
    CommonStyles(&c, &sty);
    Bs(&c, "<office:body><office:presentation>");

    OOZip z;
    memset(&z, 0, sizeof(z));
    z.own = 1;
    int imgNo = 0;

    for (int pi = 0; pi < d->np; pi++)
    {
        Bf(&c, "<draw:page draw:name=\"page%d\" draw:master-page-name=\"Default\">", pi + 1);
        for (int bi = 0; bi < d->p[pi].nb; bi++)
        {
            const QSlBox *b = &d->p[pi].b[bi];
            char cx[32], cy[32], cw[32], chh[32];
            PxToCm(cx, sizeof(cx), (double)b->x);
            PxToCm(cy, sizeof(cy), (double)b->y);
            PxToCm(cw, sizeof(cw), (double)b->w);
            PxToCm(chh, sizeof(chh), (double)b->h);

            Bf(&c, "<draw:frame draw:style-name=\"gr1\" svg:x=\"%s\" svg:y=\"%s\" svg:width=\"%s\" svg:height=\"%s\"",
               cx, cy, cw, chh);
            if (b->kind == 1 && b->img && b->imgLen > 0)
            {
                int ext = OOImgExt(b->img, b->imgLen);
                const char *suffix = OOImgSuffix(ext);
                if (!suffix) suffix = "png";
                char name[64];
                imgNo++;
                snprintf(name, sizeof(name), "Pictures/img%d.%s", imgNo, suffix);
                OOZipSet(&z, name, b->img, b->imgLen);
                Bf(&c, "><draw:image xlink:href=\"%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/></draw:frame>", name);
            }
            else
            {
                Bs(&c, "><draw:text-box>");
                const wchar_t *t = QSlBoxText(d, pi, bi);
                if (t && t[0])
                {
                    /* 框内换行拆成多个 text:p */
                    int n = (int)wcslen(t);
                    int s0 = 0;
                    for (int k = 0; k <= n; k++)
                    {
                        if (k == n || t[k] == L'\n')
                        {
                            Bs(&c, "<text:p text:style-name=\"pr1\">");
                            if (b->pt != 18 || b->bold)
                            {
                                int key = ((b->pt & 0xFF) << 16) | (b->bold ? 2 : 0);
                                int si = StyIdx(b->pt, b->bold, 0, 0, 0, 0, 0);
                                (void)key;
                                Bf(&c, "<text:span text:style-name=\"T%d\">", si);
                                Bw(&c, t + s0, k - s0, 1);
                                Bs(&c, "</text:span>");
                            }
                            else
                            {
                                Bw(&c, t + s0, k - s0, 1);
                            }
                            Bs(&c, "</text:p>");
                            s0 = k + 1;
                        }
                    }
                }
                Bs(&c, "<text:p text:style-name=\"pr1\"/></draw:text-box></draw:frame>");
            }
        }
        Bs(&c, "</draw:page>");
    }
    Bs(&c, "</office:presentation></office:body></office:document-content>");

    /* 样式里补上字符样式（上面用到的 T1..Tn） */
    if (g_styN > 0)
    {
        Buf all;
        memset(&all, 0, sizeof(all));
        for (int i = 1; i <= g_styN; i++) StyXml(&all, i);
        B(&all, sty.b, sty.len);
        free(sty.b);
        sty.b = all.b;
        sty.len = all.len;
        sty.cap = all.cap;
        /* 重新生成一遍 content，把样式拼进去 */
        free(c.b);
        memset(&c, 0, sizeof(c));
        XmlHead(&c);
        CommonStyles(&c, &sty);
        Bs(&c, "<office:body><office:presentation>");
        imgNo = 0;
        for (int pi = 0; pi < d->np; pi++)
        {
            Bf(&c, "<draw:page draw:name=\"page%d\" draw:master-page-name=\"Default\">", pi + 1);
            for (int bi = 0; bi < d->p[pi].nb; bi++)
            {
                const QSlBox *b = &d->p[pi].b[bi];
                char cx[32], cy[32], cw[32], chh[32];
                PxToCm(cx, sizeof(cx), (double)b->x);
                PxToCm(cy, sizeof(cy), (double)b->y);
                PxToCm(cw, sizeof(cw), (double)b->w);
                PxToCm(chh, sizeof(chh), (double)b->h);
                Bf(&c, "<draw:frame draw:style-name=\"gr1\" svg:x=\"%s\" svg:y=\"%s\" svg:width=\"%s\" svg:height=\"%s\"",
                   cx, cy, cw, chh);
                if (b->kind == 1 && b->img && b->imgLen > 0)
                {
                    int ext = OOImgExt(b->img, b->imgLen);
                    const char *suffix = OOImgSuffix(ext);
                    if (!suffix) suffix = "png";
                    char name[64];
                    imgNo++;
                    snprintf(name, sizeof(name), "Pictures/img%d.%s", imgNo, suffix);
                    OOZipSet(&z, name, b->img, b->imgLen);
                    Bf(&c, "><draw:image xlink:href=\"%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/></draw:frame>", name);
                }
                else
                {
                    Bs(&c, "><draw:text-box>");
                    const wchar_t *t = QSlBoxText(d, pi, bi);
                    int n = t ? (int)wcslen(t) : 0;
                    int s0 = 0;
                    for (int k = 0; k <= n; k++)
                    {
                        if (k == n || t[k] == L'\n')
                        {
                            Bs(&c, "<text:p text:style-name=\"pr1\">");
                            int si = StyIdx(b->pt, b->bold, 0, 0, 0, 0, 0);
                            Bf(&c, "<text:span text:style-name=\"T%d\">", si);
                            Bw(&c, t + s0, k - s0, 1);
                            Bs(&c, "</text:span></text:p>");
                            s0 = k + 1;
                        }
                    }
                    Bs(&c, "</draw:text-box></draw:frame>");
                }
            }
            Bs(&c, "</draw:page>");
        }
        Bs(&c, "</office:presentation></office:body></office:document-content>");
    }

    if (g_flatOut)
    {
        int fr = FlatWrite(&c, p8);
        free(c.b); free(sty.b);
        return fr;
    }

    Buf st, mt;
    memset(&st, 0, sizeof(st));
    memset(&mt, 0, sizeof(mt));
    MakeStyles(&st, "<style:page-layout style:name=\"pm1\"><style:page-layout-properties "
                    "fo:page-width=\"25.400cm\" fo:page-height=\"14.288cm\" style:print-orientation=\"landscape\"/>"
                    "</style:page-layout>"
                    "<style:master-page style:name=\"Default\" style:page-layout-name=\"pm1\"/>");
    MakeMeta(&mt);

    OdfZipOut(&z, "application/vnd.oasis.opendocument.presentation", &c, &st, &mt);
    int ok = OOZipWrite(&z, p8);
    OOZipFree(&z);
    free(c.b); free(st.b); free(mt.b); free(sty.b);
    return ok;
}

/* flat ODF（.fodt/.fods/.fodp）：同一套正文构建，落成单文件 XML */
int OdtSaveFlat(const QDoc *d, const wchar_t *path)
{
    g_flatOut = 1;
    g_flatMime = "application/vnd.oasis.opendocument.text";
    int r = OdtSave(d, path);
    g_flatOut = 0;
    g_flatMime = NULL;
    return r;
}

int OdsSaveFlat(const QRef *s, const wchar_t *path)
{
    g_flatOut = 1;
    g_flatMime = "application/vnd.oasis.opendocument.spreadsheet";
    int r = OdsSave(s, path);
    g_flatOut = 0;
    g_flatMime = NULL;
    return r;
}

int OdpSaveFlat(const QSl *d, const wchar_t *path)
{
    g_flatOut = 1;
    g_flatMime = "application/vnd.oasis.opendocument.presentation";
    int r = OdpSave(d, path);
    g_flatOut = 0;
    g_flatMime = NULL;
    return r;
}
