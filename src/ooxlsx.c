/*
 * ooxlsx.c - XLSX ↔ QRef 双向
 *
 *   读：workbook.xml 里的全部 worksheet + sharedStrings，行列、列宽、行高搬进 QRef 的工作表槽。
 *   写：QRef 写回 sheet1.xml（inlineStr，避免共享字符串表）；
 *       base 非空时保留原包其它部件，只换工作表。
 *   不支持：公式、样式、图表、合并单元格、单元格图片（本版只搬文字/数字/宽高）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "ooxml.h"

#define MAXROW 2000

/* ---------------- 小工具 ---------------- */

static int ColOfRef(const char *r)
{
    int c = 0;
    while (*r >= 'A' && *r <= 'Z') { c = c * 26 + (*r - 'A' + 1); r++; }
    while (*r >= 'a' && *r <= 'z') { c = c * 26 + (*r - 'a' + 1); r++; }
    return c - 1;
}

static int AttrI(const char *tag, const char *name, int *out)
{
    size_t nl = strlen(name);
    if (nl && name[nl - 1] == '=') nl--;    /* 允许调用方把等号一起传进来 */
    const char *p = tag;
    while ((p = strstr(p, name)) != NULL)
    {
        if (p[nl] == '=' && (p == tag || p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\n' || p[-1] == '\r'))
        {
            char q = p[nl + 1];
            if (q != '"' && q != '\'') { p += nl; continue; }
            *out = atoi(p + nl + 2);
            return 1;
        }
        p += nl;
    }
    return 0;
}

/* 取属性字符串（返回传入缓冲） */
static const char *AttrS(const char *tag, const char *name, char *buf, int cap)
{
    size_t nl = strlen(name);
    if (nl && name[nl - 1] == '=') nl--;
    const char *p = tag;
    buf[0] = 0;
    while ((p = strstr(p, name)) != NULL)
    {
        if (p[nl] == '=' && (p == tag || p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\n' || p[-1] == '\r'))
        {
            char q = p[nl + 1];
            if (q != '"' && q != '\'') { p += nl; continue; }
            const char *s = p + nl + 2;
            const char *e = strchr(s, q);
            int n = e ? (int)(e - s) : 0;
            if (n > cap - 1) n = cap - 1;
            memcpy(buf, s, (size_t)n);
            buf[n] = 0;
            return buf;
        }
        p += nl;
    }
    return buf;
}

/* UTF-8 → wchar（宽字符平台自适应） */
static void U8ToW(const char *s, wchar_t *out, int cap)
{
    int oi = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && oi < cap - 1)
    {
        unsigned cp;
        if (p[0] < 0x80) { cp = p[0]; p += 1; }
        else if ((p[0] & 0xE0) == 0xC0) { cp = ((unsigned)(p[0] & 0x1F) << 6) | (p[1] & 0x3F); p += 2; }
        else if ((p[0] & 0xF0) == 0xE0) { cp = ((unsigned)(p[0] & 0x0F) << 12) | ((unsigned)(p[1] & 0x3F) << 6) | (p[2] & 0x3F); p += 3; }
        else { cp = ((unsigned)(p[0] & 0x07) << 18) | ((unsigned)(p[1] & 0x3F) << 12) | ((unsigned)(p[2] & 0x3F) << 6) | (p[3] & 0x3F); p += 4; }
#ifdef _WIN32
        if (cp >= 0x10000)
        {
            cp -= 0x10000;
            if (oi < cap - 2) { out[oi++] = (wchar_t)(0xD800 + (cp >> 10)); out[oi++] = (wchar_t)(0xDC00 + (cp & 0x3FF)); }
        }
        else out[oi++] = (wchar_t)cp;
#else
        out[oi++] = (wchar_t)cp;
#endif
    }
    out[oi] = 0;
}

/* 取 <t>...</t> 之间的文本并反转义核心实体 */
static void TextBetween(const char *s, const char *end, char *out, int cap)
{
    int oi = 0;
    for (const char *p = s; p < end && oi < cap - 6; p++)
    {
        if (*p == '&')
        {
            if (strncmp(p, "&lt;", 4) == 0) { out[oi++] = '<'; p += 3; continue; }
            if (strncmp(p, "&gt;", 4) == 0) { out[oi++] = '>'; p += 3; continue; }
            if (strncmp(p, "&amp;", 5) == 0) { out[oi++] = '&'; p += 4; continue; }
            if (strncmp(p, "&quot;", 6) == 0) { out[oi++] = '"'; p += 5; continue; }
            if (strncmp(p, "&apos;", 6) == 0) { out[oi++] = '\''; p += 5; continue; }
            if (strncmp(p, "&#10;", 5) == 0) { out[oi++] = '\n'; p += 4; continue; }
            if (strncmp(p, "&#13;", 5) == 0) { out[oi++] = ' '; p += 4; continue; }
            if (p[1] == '#')
            {
                const char *q = p + 2;
                int v = 0;
                while (*q >= '0' && *q <= '9') { v = v * 10 + (*q - '0'); q++; }
                if (*q == ';' && v > 0 && v < 0x10000) { out[oi++] = (char)((v < 128) ? v : '?'); p = q; continue; }
            }
        }
        out[oi++] = *p;
    }
    out[oi] = 0;
}

/* ---------------- 读 ---------------- */

static const char *PickSheet(const OOZip *z)
{
    static const char *def = "xl/worksheets/sheet1.xml";
    if (OOZipFind(z, def) >= 0) return def;
    for (int i = 0; i < z->n; i++)
        if (z->e[i].name && strncmp(z->e[i].name, "xl/worksheets/", 14) == 0 &&
            strstr(z->e[i].name, ".xml") && strstr(z->e[i].name, "_rels") == NULL)
            return z->e[i].name;
    return NULL;
}

static void ResolvePart(const char *baseDir, const char *target, char *out, int cap);

/* 3.4：属性值反转义（TextBetween 会解 &amp; 一类实体） */
static void UnAttr(const char *seg, const char *name, char *buf, int cap)
{
    char raw[600];
    raw[0] = 0;
    AttrS(seg, name, raw, sizeof(raw));
    buf[0] = 0;
    if (raw[0]) TextBetween(raw, raw + strlen(raw), buf, cap);
}

typedef struct { char nm[80]; char part[400]; } WSheetT;

/* 3.4：从 workbook.xml + 它的 rels 取全部工作表的「名字 → 部件路径」 */
static int LoadSheetList(const OOZip *z, WSheetT *out, int cap)
{
    int wn = 0, rn = 0;
    const char *wb = OOZipText(z, "xl/workbook.xml", &wn);
    if (!wb || wn <= 0) return 0;
    const char *rels = OOZipText(z, "xl/_rels/workbook.xml.rels", &rn);

    int n = 0;
    const char *p = wb;
    while (n < cap && (p = strstr(p, "<sheet ")) != NULL)
    {
        const char *e = strstr(p, "/>");
        if (!e) break;
        char seg[700];
        int sl = (int)(e - p);
        if (sl <= 0 || sl >= (int)sizeof(seg)) { p = e + 2; continue; }
        memcpy(seg, p, (size_t)sl);
        seg[sl] = 0;

        char nm[160], rid[64], tgt[400];
        nm[0] = rid[0] = tgt[0] = 0;
        UnAttr(seg, "name=", nm, sizeof(nm));
        AttrS(seg, "r:id=", rid, sizeof(rid));

        if (nm[0] && rels && rid[0])
        {
            for (const char *q = rels; (q = strstr(q, "<Relationship ")) != NULL; q += 14)
            {
                const char *qe = strstr(q, "/>");
                if (!qe) break;
                char b[900];
                int bl = (int)(qe - q);
                if (bl <= 0 || bl >= (int)sizeof(b)) continue;
                memcpy(b, q, (size_t)bl);
                b[bl] = 0;
                char id[64], t[300];
                id[0] = t[0] = 0;
                AttrS(b, "Id=", id, sizeof(id));
                AttrS(b, "Target=", t, sizeof(t));
                if (strcmp(id, rid) != 0 || !t[0]) continue;
                ResolvePart("xl", t, tgt, sizeof(tgt));
                break;
            }
        }
        if (!nm[0]) { p = e + 2; continue; }
        snprintf(out[n].nm, sizeof(out[n].nm), "%s", nm);
        if (tgt[0]) snprintf(out[n].part, sizeof(out[n].part), "%s", tgt);
        else snprintf(out[n].part, sizeof(out[n].part), "xl/worksheets/sheet%d.xml", n + 1);
        n++;
        p = e + 2;
    }
    return n;
}

/* sharedStrings：把每个 <si> 的 <t> 文本收进数组 */
static int LoadShared(const OOZip *z, char ***out)
{
    *out = NULL;
    int xn = 0;
    const char *xml = OOZipText(z, "xl/sharedStrings.xml", &xn);
    if (!xml || xn <= 0) return 0;

    int cap = 16, n = 0;
    char **arr = (char **)calloc((size_t)cap, sizeof(char *));
    if (!arr) return 0;

    const char *p = xml;
    while ((p = strstr(p, "<si")) != NULL)
    {
        const char *e = strstr(p, "</si>");
        if (!e) break;
        /* si 里可能有多个 t（富文本），把它们拼起来 */
        char buf[4096];
        int bi = 0;
        buf[0] = 0;
        const char *q = p;
        while ((q = strstr(q, "<t")) != NULL && q < e)
        {
            const char *gt = strchr(q, '>');
            if (!gt || gt > e) break;
            if (gt[-1] == '/') { q = gt + 1; continue; }
            const char *te = strstr(gt + 1, "</t>");
            if (!te || te > e) break;
            char tmp[2048];
            TextBetween(gt + 1, te, tmp, sizeof(tmp));
            int tl = (int)strlen(tmp);
            if (bi + tl < (int)sizeof(buf) - 1) { memcpy(buf + bi, tmp, (size_t)tl); bi += tl; buf[bi] = 0; }
            q = te + 4;
        }
        if (n + 1 > cap)
        {
            cap *= 2;
            char **na = (char **)realloc(arr, sizeof(char *) * (size_t)cap);
            if (!na) break;
            arr = na;
        }
        arr[n] = (char *)malloc((size_t)bi + 1);
        if (!arr[n]) break;
        memcpy(arr[n], buf, (size_t)bi + 1);
        n++;
        p = e + 5;
    }
    *out = arr;
    return n;
}

/* 相对 target 解析成包内部件路径（处理 ../） */
static void ResolvePart(const char *baseDir, const char *target, char *out, int cap)
{
    if (target[0] == '/') { snprintf(out, (size_t)cap, "%s", target + 1); return; }
    char seg[24][80];
    int np = 0;
    char buf[600];
    snprintf(buf, sizeof(buf), "%s/%s", baseDir, target);
    char *p = buf;
    while (*p && np < 24)
    {
        char *q = p;
        while (*q && *q != '/') q++;
        int n = (int)(q - p);
        if (n == 0) { p = (*q) ? q + 1 : q; continue; }
        if (n == 2 && p[0] == '.' && p[1] == '.') { if (np > 0) np--; }
        else if (!(n == 1 && p[0] == '.'))
        {
            if (n > 79) n = 79;
            memcpy(seg[np], p, (size_t)n);
            seg[np][n] = 0;
            np++;
        }
        p = (*q) ? q + 1 : q;
    }
    out[0] = 0;
    for (int i = 0; i < np; i++)
    {
        if (i) strncat(out, "/", (size_t)cap - strlen(out) - 1);
        strncat(out, seg[i], (size_t)cap - strlen(out) - 1);
    }
}

static int XmlChildInt(const char *s, const char *end, const char *tag)
{
    char open[40];
    /* 前缀 xdr: 有与无两种写法都要认 */
    snprintf(open, sizeof(open), "<xdr:%s>", tag);
    const char *p = strstr(s, open);
    if (!p || (end && p >= end)) snprintf(open, sizeof(open), "<%s>", tag);
    else return atoi(p + strlen(open));
    p = strstr(s, open);
    if (!p || (end && p >= end)) return -1;
    return atoi(p + strlen(open));
}

/* 读 sheet 的 drawing 部件，把图挂到对应格 */
static void XlsxReadImages(QRef *s, const OOZip *z, const char *sheetName)
{
    if (!sheetName || !*sheetName) return;

    char dir[200];
    snprintf(dir, sizeof(dir), "%s", sheetName);
    char *slash = strrchr(dir, '/');
    if (!slash) return;
    *slash = 0;                        /* dir = xl/worksheets */
    const char *leaf = slash + 1;

    char relPath[400];
    snprintf(relPath, sizeof(relPath), "%s/_rels/%s.rels", dir, leaf);
    int rn = 0;
    const char *rels = OOZipText(z, relPath, &rn);
    if (!rels) return;

    for (const char *p = rels; (p = strstr(p, "<Relationship ")) != NULL; p += 14)
    {
        const char *e = strstr(p, "/>");
        if (!e) break;
        char body[900];
        int bl = (int)(e - p);
        if (bl <= 0 || bl >= (int)sizeof(body)) continue;
        memcpy(body, p, (size_t)bl);
        body[bl] = 0;
        char typ[400], tgt[300];
        typ[0] = tgt[0] = 0;
        AttrS(body, "Type=", typ, sizeof(typ));
        AttrS(body, "Target=", tgt, sizeof(tgt));
        const char *tail = strrchr(typ, '/');
        if (!tail || strcmp(tail + 1, "drawing") != 0 || !tgt[0]) continue;

        char dpart[400];
        ResolvePart(dir, tgt, dpart, sizeof(dpart));
        int dn = 0;
        const char *dxml = OOZipText(z, dpart, &dn);
        if (!dxml) continue;

        /* drawing 自己的 rels */
        char ddir[300], dleaf[120];
        snprintf(ddir, sizeof(ddir), "%s", dpart);
        char *ds = strrchr(ddir, '/');
        if (!ds) continue;
        *ds = 0;
        snprintf(dleaf, sizeof(dleaf), "%s", ds + 1);
        char drelPath[500];
        snprintf(drelPath, sizeof(drelPath), "%s/_rels/%s.rels", ddir, dleaf);
        int drn = 0;
        const char *drels = OOZipText(z, drelPath, &drn);
        if (!drels) continue;

        /* 逐个 anchor：from 的 col/row + blip 的 r:embed */
        const char *a = dxml;
        while ((a = strstr(a, "Anchor>")) != NULL)
        {
            /* 回退到 anchor 起点 */
            const char *start = a;
            while (start > dxml && start[-1] != '<') start--;
            const char *end = strstr(a, "</xdr:oneCellAnchor>");
            const char *end2 = strstr(a, "</xdr:twoCellAnchor>");
            if (!end || (end2 && end2 < end)) end = end2;
            end2 = strstr(a, "</oneCellAnchor>");
            if (!end || (end2 && end2 < end)) end = end2;
            end2 = strstr(a, "</twoCellAnchor>");
            if (!end || (end2 && end2 < end)) end = end2;
            if (!end) { a = a + 7; continue; }

            int col = XmlChildInt(start, end, "col");
            int row = XmlChildInt(start, end, "row");
            const char *bl2 = strstr(start, "<a:blip");
            if (col >= 0 && row >= 0 && bl2 && bl2 < end)
            {
                char rid[64];
                rid[0] = 0;
                const char *bg = strchr(bl2, '>');
                char btag[400];
                int btl = bg ? (int)(bg - bl2) : 0;
                if (btl > 0 && btl < (int)sizeof(btag))
                {
                    memcpy(btag, bl2, (size_t)btl);
                    btag[btl] = 0;
                    AttrS(btag, "r:embed=", rid, sizeof(rid));
                }
                if (rid[0])
                {
                    /* 在 drawing rels 里找 target */
                    for (const char *q = drels; (q = strstr(q, "<Relationship ")) != NULL; q += 14)
                    {
                        const char *qe = strstr(q, "/>");
                        if (!qe) break;
                        char b2[900];
                        int l2 = (int)(qe - q);
                        if (l2 <= 0 || l2 >= (int)sizeof(b2)) continue;
                        memcpy(b2, q, (size_t)l2);
                        b2[l2] = 0;
                        char idv[64], tv[300];
                        idv[0] = 0;
                        AttrS(b2, "Id=", idv, sizeof(idv));
                        if (strcmp(idv, rid) != 0) continue;
                        AttrS(b2, "Target=", tv, sizeof(tv));
                        if (!tv[0]) break;
                        char mpart[400];
                        ResolvePart(ddir, tv, mpart, sizeof(mpart));
                        int mn = 0;
                        unsigned char *mb = OOZipGet(z, mpart, &mn);
                        if (mb && mn > 0 && row < s->rows && col < s->cols)
                            QRefSetCellImage(s, row, col, mb, mn);
                        free(mb);
                        break;
                    }
                }
            }
            a = end + 1;
        }
        break;   /* 只认第一个 drawing */
    }
}


/* 4.0：取一段 XML 里的正文 —— 优先把 <text> 里所有 <t>…</t> 拼起来，没有就取 <text> 原文。
   以前的写法从 <comment 起直接找 "<t"，第一个命中的是 <text> 自己，于是 Excel / 本程序
   写出的「<text><r>…<t>正文</t></r></text>」结构会被当成空正文丢掉。 */
static void XmlText(const char *p, const char *end, char *out, int cap)
{
    out[0] = 0;
    if (!p || !end || p >= end) return;
    const char *tx = strstr(p, "<text>");
    if (!tx || tx >= end) return;
    const char *txe = strstr(tx, "</text>");
    if (!txe || txe > end) return;

    int n = 0;
    const char *q = tx + 6;
    while (q < txe)
    {
        const char *t = strstr(q, "<t");
        if (!t || t >= txe) break;
        const char *gt = strchr(t, '>');
        if (!gt || gt >= txe) break;
        const char *te = strstr(gt + 1, "</t>");
        if (!te || te > txe) break;
        char one[512];
        TextBetween(gt + 1, te, one, sizeof(one));
        int l = (int)strlen(one);
        if (n + l < cap - 1)
        {
            memcpy(out + n, one, (size_t)l);
            n += l;
            out[n] = 0;
        }
        q = te + 4;
    }
    if (!out[0]) TextBetween(tx + 6, txe, out, cap);
}

/* 3.4：批注按工作表走 —— 从 sheet 的 rels 找它自己的 comments 部件 */
static void XlsxReadComments(QRef *s, const OOZip *z, const char *sheetPart, int skipOccupied)
{
    if (!sheetPart || !*sheetPart) return;

    char dir[200];
    snprintf(dir, sizeof(dir), "%s", sheetPart);
    char *slash = strrchr(dir, '/');
    if (!slash) return;
    *slash = 0;
    const char *leaf = slash + 1;

    char relPath[400];
    snprintf(relPath, sizeof(relPath), "%s/_rels/%s.rels", dir, leaf);
    int rn = 0;
    const char *rels = OOZipText(z, relPath, &rn);
    if (!rels) return;

    char partBuf[400];
    const char *part = NULL;
    for (const char *p = rels; (p = strstr(p, "<Relationship ")) != NULL; p += 14)
    {
        const char *e = strstr(p, "/>");
        if (!e) break;
        char body[900];
        int bl = (int)(e - p);
        if (bl <= 0 || bl >= (int)sizeof(body)) continue;
        memcpy(body, p, (size_t)bl);
        body[bl] = 0;
        char typ[400], tgt[300];
        typ[0] = tgt[0] = 0;
        AttrS(body, "Type=", typ, sizeof(typ));
        AttrS(body, "Target=", tgt, sizeof(tgt));
        const char *tail = strrchr(typ, '/');
        if (!tail || strcmp(tail + 1, "comments") != 0 || !tgt[0]) continue;
        ResolvePart(dir, tgt, partBuf, sizeof(partBuf));
        part = partBuf;
        break;
    }
    if (!part) return;

    int n = 0;
    const char *raw = OOZipText(z, part, &n);
    if (!raw || n <= 0) return;
    char *x = (char *)malloc((size_t)n + 1);
    if (!x) return;
    memcpy(x, raw, (size_t)n);
    x[n] = 0;

    char authors[16][64];
    int nauth = 0;
    for (const char *p = x; (p = strstr(p, "<author>")) != NULL && nauth < 16; p += 8)
    {
        const char *e = strstr(p + 8, "</author>");
        if (!e) break;
        TextBetween(p + 8, e, authors[nauth], sizeof(authors[nauth]));
        nauth++;
    }

    wchar_t wt[1024];
    for (const char *p = x; (p = strstr(p, "<comment ")) != NULL; p += 9)
    {
        const char *end = strstr(p, "</comment>");
        if (!end) break;
        char ref[40];
        int aid = 0;
        AttrS(p, "ref=", ref, sizeof(ref));
        AttrI(p, "authorId=", &aid);
        int r = 0;
        const char *d = ref;
        while (*d && (*d < '0' || *d > '9')) d++;
        r = atoi(d);
        int c = ColOfRef(ref);
        if (r < 1 || c < 0 || r > s->rows || c >= s->cols) continue;

        char txt[1024];
        XmlText(p, end, txt, sizeof(txt));
        if (!txt[0]) continue;
        if (skipOccupied && QRefCmtCountAt(s, r - 1, c) > 0) continue;   /* 4.0：同一格已经有线程批注了 */
        U8ToW(txt, wt, 1024);
        wchar_t wa[64];
        U8ToW(aid >= 0 && aid < nauth ? authors[aid] : "Quiddre", wa, 64);
        QRefCmtAdd(s, r - 1, c, wa, wt);
    }
    free(x);
}

/* 4.0：Excel 365 的线程批注（xl/threadedComments/threadedCommentN.xml + xl/persons/person.xml）
   一条线程在文件里是一串同 ref 的 <threadedComment>：第一条是提问，后面是回复，各带 personId。
   本软件没有线程结构，就按「每条一个普通批注」摊平，作者取 persons 里的 displayName。 */
static int XlsxReadThreaded(QRef *s, const OOZip *z, const char *sheetPart)
{
    if (!s || !z || !sheetPart || !*sheetPart) return 0;

    char dir[200];
    snprintf(dir, sizeof(dir), "%s", sheetPart);
    char *slash = strrchr(dir, '/');
    if (!slash) return 0;
    *slash = 0;
    const char *leaf = slash + 1;

    char relPath[400], partBuf[400];
    snprintf(relPath, sizeof(relPath), "%s/_rels/%s.rels", dir, leaf);
    int rn = 0;
    const char *rels = OOZipText(z, relPath, &rn);
    if (!rels) return 0;

    const char *part = NULL;
    for (const char *p = rels; (p = strstr(p, "<Relationship ")) != NULL; p += 14)
    {
        const char *e = strstr(p, "/>");
        if (!e) break;
        char body[900];
        int bl = (int)(e - p);
        if (bl <= 0 || bl >= (int)sizeof(body)) continue;
        memcpy(body, p, (size_t)bl);
        body[bl] = 0;
        char typ[400], tgt[300];
        typ[0] = tgt[0] = 0;
        AttrS(body, "Type=", typ, sizeof(typ));
        AttrS(body, "Target=", tgt, sizeof(tgt));
        const char *tail = strrchr(typ, '/');
        if (!tail || strcmp(tail + 1, "threadedComment") != 0 || !tgt[0]) continue;
        ResolvePart(dir, tgt, partBuf, sizeof(partBuf));
        part = partBuf;
        break;
    }
    if (!part) return 0;

    int n = 0;
    const char *raw = OOZipText(z, part, &n);
    if (!raw || n <= 0) return 0;
    char *x = (char *)malloc((size_t)n + 1);
    if (!x) return 0;
    memcpy(x, raw, (size_t)n);
    x[n] = 0;

    /* 人名表 */
    char pid[24][80], pnm[24][64];
    int np = 0;
    for (int i = 0; i < z->n && np < 24; i++)
    {
        if (!z->e[i].name || strncmp(z->e[i].name, "xl/persons/", 11) != 0) continue;
        int pn = 0;
        const char *px = OOZipText(z, z->e[i].name, &pn);
        if (!px) continue;
        char *pb = (char *)malloc((size_t)pn + 1);
        if (!pb) continue;
        memcpy(pb, px, (size_t)pn);
        pb[pn] = 0;
        for (const char *q = pb; (q = strstr(q, "<person ")) != NULL && np < 24; q += 9)
        {
            char id[80], nm[64];
            id[0] = nm[0] = 0;
            UnAttr(q, "id=", id, sizeof(id));
            UnAttr(q, "displayName=", nm, sizeof(nm));
            if (!id[0]) continue;
            snprintf(pid[np], sizeof(pid[np]), "%s", id);
            snprintf(pnm[np], sizeof(pnm[np]), "%s", nm);
            np++;
        }
        free(pb);
    }

    int added = 0;
    wchar_t wt[1024], wa[64];
    for (const char *p = x; (p = strstr(p, "<threadedComment ")) != NULL; p += 17)
    {
        const char *end = strstr(p, "</threadedComment>");
        if (!end) break;
        char ref[40], person[80];
        ref[0] = person[0] = 0;
        AttrS(p, "ref=", ref, sizeof(ref));
        UnAttr(p, "personId=", person, sizeof(person));
        int r = 0;
        {
            const char *d = ref;
            while (*d && (*d < '0' || *d > '9')) d++;
            r = atoi(d);
        }
        int c = ColOfRef(ref);
        if (r < 1 || c < 0 || r > s->rows || c >= s->cols) { p = end; continue; }

        char txt[1024];
        XmlText(p, end, txt, sizeof(txt));
        if (!txt[0]) { p = end; continue; }

        U8ToW(txt, wt, 1024);
        const char *nm = NULL;
        for (int i = 0; i < np; i++) if (!strcmp(pid[i], person)) { nm = pnm[i]; break; }
        if (nm && nm[0]) U8ToW(nm, wa, 64);
        else { wa[0] = L'未'; wa[1] = L'署'; wa[2] = L'名'; wa[3] = 0; }
        QRefCmtAdd(s, r - 1, c, wa, wt);
        added++;
        p = end;
    }
    free(x);
    return added;
}

/* 3.4：修订随 xlsx 走 —— 本程序写出的表在 worksheet 的 extLst 里带一份 qr:revs */
static void XlsxReadRevs(QRef *s, const char *xml)
{
    const char *p = strstr(xml, "<qr:revs>");
    if (p)
    {
        const char *e = strstr(p, "</qr:revs>");
        if (e)
        {
            const char *q = p + 9;
            while (q < e)
            {
                int r = 0, c = 0, k = 0;
                if (sscanf(q, "%d,%d,%d;", &r, &c, &k) != 3) break;
                if (k > 0) QRefRevMark(s, r, c, k);
                const char *semi = strchr(q, ';');
                if (!semi || semi >= e) break;
                q = semi + 1;
            }
        }
    }
    const char *t = strstr(xml, "<qr:track>");
    if (t)
    {
        const char *gt = strchr(t, '>');
        if (gt) QRefSetTrack(s, atoi(gt + 1));
    }
}

/* 3.4：单个 worksheet 部件读进当前表 */
/* 4.4：xlsx 的数字格式 —— styles.xml 的 cellXfs 按序记 numFmtId，单元格用 s 指过来 */
static int g_nf[64];      /* cellXfs 下标 → 我方格式号 */
static int g_nfn;

static int g_nfcId[64];   /* <numFmts> 里的自定义 numFmtId */
static int g_nfcFmt[64];
static int g_nfcN;

static int FmtOfNfId(int id)
{
    switch (id)
    {
    case 1: return 5;
    case 2: return 1;
    case 4: return 2;
    case 7: return 4;
    case 10: return 3;
    default: return 0;
    }
}

/* 认格式串：#,##0.00 千分位 / 0.00% 百分比 / 0 整数 / 0.00 两位小数 / $ ¥ 货币 */
static int CodeFmt(const char *c, int n)
{
    int cur = 0, pct = 0, grp = 0, dec = 0, zero = 0, i;
    for (i = 0; i < n && c[i]; i++)
    {
        char ch = c[i];
        if (ch == '%') pct = 1;
        else if (ch == ',' && i + 1 < n && (c[i + 1] == '#' || c[i + 1] == '0')) grp = 1;
        else if (ch == '.' && i + 1 < n && (c[i + 1] == '0' || c[i + 1] == '#')) dec = 1;
        else if (ch == '0') zero = 1;
        else if (ch == '$' || ch == '\\' || (unsigned char)ch >= 0x80) cur = 1;
    }
    if (i == 0) return 0;
    if (cur) return 4;
    if (pct) return 3;
    if (grp) return 2;
    if (dec) return 1;
    if (zero) return 5;
    return 0;
}

static void LoadStylesMap(const char *st)
{
    g_nfn = 0;
    g_nfcN = 0;
    if (!st) return;

    {
        const char *p = strstr(st, "<numFmts");
        const char *e = p ? strstr(p, "</numFmts>") : NULL;
        const char *q = p;
        while (p && q && e && (q = strstr(q, "<numFmt ")) != NULL && q < e)
        {
            int id = 0;
            if (AttrI(q, "numFmtId=", &id))
            {
                const char *fc = strstr(q, "formatCode=");
                if (fc && fc < e)
                {
                    char ch = fc[11];
                    const char *b = (ch == '"' || ch == '\'') ? fc + 12 : NULL;
                    if (b)
                    {
                        const char *en = strchr(b, ch);
                        if (en && g_nfcN < 64)
                        {
                            g_nfcId[g_nfcN] = id;
                            g_nfcFmt[g_nfcN] = CodeFmt(b, (int)(en - b));
                            g_nfcN++;
                        }
                    }
                }
            }
            q += 7;
        }
    }

    {
        const char *p = strstr(st, "<cellXfs");
        if (!p) return;
        const char *e = strstr(p, "</cellXfs>");
        if (!e) e = p + strlen(p);
        const char *q = p;
        while ((q = strstr(q, "<xf ")) != NULL && q < e)
        {
            int id = 0, f = 0, k;
            if (AttrI(q, "numFmtId=", &id)) f = FmtOfNfId(id);
            if (!f)
                for (k = 0; k < g_nfcN; k++)
                    if (g_nfcId[k] == id) { f = g_nfcFmt[k]; break; }
            if (g_nfn < 64) g_nf[g_nfn++] = f;
            q += 4;
        }
    }
}

static int ReadOneSheet(QRef *s, const OOZip *z, const char *part, char **shared, int nshared)
{
    int xn = 0;
    const char *xml = OOZipText(z, part, &xn);
    if (!xml) return 0;

    /* 先量尺寸：最大行号、最大列号 */
    int maxRow = 0, maxCol = 0;
    for (const char *p = xml; (p = strstr(p, "<row ")) != NULL; p += 5)
    {
        int r = 0;
        if (AttrI(p, "r=", &r) && r > maxRow) maxRow = r;
        const char *rowEnd = strstr(p, "</row>");
        if (!rowEnd) rowEnd = p + strlen(p);
        for (const char *c = p; (c = strstr(c, "<c ")) != NULL && c < rowEnd; c += 3)
        {
            char ref[32];
            AttrS(c, "r=", ref, sizeof(ref));
            int ci = ColOfRef(ref);
            if (ci > maxCol) maxCol = ci;
        }
    }
    if (maxRow < 1) maxRow = 24;
    if (maxCol < 0) maxCol = 7;
    if (maxRow > MAXROW) maxRow = MAXROW;
    if (maxCol >= QREF_MAXCOL) maxCol = QREF_MAXCOL - 1;
    if (maxCol < QREF_MINCOL - 1) maxCol = QREF_MINCOL - 1;

    QRefReset(s, maxRow, maxCol + 1);
    for (int c = 0; c <= maxCol; c++) s->cw[c] = QREF_DEFCOLW;

    /* 列宽 */
    for (const char *p = xml; (p = strstr(p, "<col ")) != NULL; p += 5)
    {
        int mn = 0, mx = 0, w = 0;
        AttrI(p, "min=", &mn);
        AttrI(p, "max=", &mx);
        if (!AttrI(p, "width=", &w)) continue;
        int px = w * 7;
        if (px < 20) px = 20;
        if (px > 600) px = 600;
        for (int c = mn - 1; c <= mx - 1 && c < s->cols; c++)
            if (c >= 0) s->cw[c] = px;
    }

    wchar_t wbuf[2048];
    for (const char *p = xml; (p = strstr(p, "<row ")) != NULL; p += 5)
    {
        int r = 0;
        if (!AttrI(p, "r=", &r)) break;
        if (r < 1 || r > s->rows) continue;

        int ht = 0;
        if (AttrI(p, "ht=", &ht) && ht > 0)
        {
            int px = ht * 4 / 3;
            if (px < 12) px = 12;
            if (px > 800) px = 800;
            QRefSetRowH(s, r - 1, px);
        }

        const char *rowEnd = strstr(p, "</row>");
        if (!rowEnd) rowEnd = p + strlen(p);

        for (const char *c = p; (c = strstr(c, "<c ")) != NULL && c < rowEnd; c += 3)
        {
            const char *cellEnd = strstr(c, "</c>");
            if (!cellEnd || cellEnd > rowEnd) cellEnd = rowEnd;

            char seg[4096];
            int sn = (int)(cellEnd - c);
            if (sn > (int)sizeof(seg) - 1) sn = (int)sizeof(seg) - 1;
            memcpy(seg, c, (size_t)sn);
            seg[sn] = 0;

            char ref[32], type[16];
            type[0] = 0;
            AttrS(seg, "r=", ref, sizeof(ref));
            AttrS(seg, "t=", type, sizeof(type));
            int ci = ColOfRef(ref);
            if (ci < 0 || ci >= s->cols) continue;

            int fseg = 0;
            {
                int sx = 0;
                if (AttrI(seg, "s=", &sx) && sx >= 0 && sx < g_nfn) fseg = g_nf[sx];
            }

            char text[2048];
            text[0] = 0;

            if (strcmp(type, "s") == 0)
            {
                char *v = strstr(seg, "<v>");
                if (v)
                {
                    int idx = atoi(v + 3);
                    if (idx >= 0 && idx < nshared) snprintf(text, sizeof(text), "%s", shared[idx]);
                }
            }
            else if (strcmp(type, "inlineStr") == 0)
            {
                char *t = strstr(seg, "<t");
                if (t)
                {
                    char *gt = strchr(t, '>');
                    if (gt)
                    {
                        char *te = strstr(gt + 1, "</t>");
                        if (te) TextBetween(gt + 1, te, text, sizeof(text));
                    }
                }
            }
            else
            {
                char *v = strstr(seg, "<v>");
                if (v)
                {
                    char *ve = strstr(v + 3, "</v>");
                    if (ve) TextBetween(v + 3, ve, text, sizeof(text));
                }
            }

            if (text[0])
            {
                U8ToW(text, wbuf, 1024);
                QRefSetCell(s, r - 1, ci, wbuf);
            }
            if (fseg) QRefSetFmt(s, r - 1, ci, fseg);   /* 放在 SetCell 之后：写值会把格式归零 */
        }
    }

    /* 合并单元格 */
    for (const char *p = xml; (p = strstr(p, "<mergeCell ")) != NULL; p += 11)
    {
        char ref[40];
        AttrS(p, "ref=", ref, sizeof(ref));
        char *colon = strchr(ref, ':');
        if (!colon) continue;
        *colon = 0;
        int r1 = 0, c1 = ColOfRef(ref);
        {
            const char *d = ref;
            while (*d && (*d < '0' || *d > '9')) d++;
            r1 = atoi(d);
        }
        int r2 = 0, c2 = ColOfRef(colon + 1);
        {
            const char *d = colon + 1;
            while (*d && (*d < '0' || *d > '9')) d++;
            r2 = atoi(d);
        }
        if (r1 >= 1 && r2 >= 1)
            QRefAddMerge(s, r1 - 1, c1, r2 - 1, c2);
    }

    XlsxReadImages(s, z, part);
    int nth = XlsxReadThreaded(s, z, part);   /* 4.0：线程批注先读，同格的旧式批注就不再补 */
    XlsxReadComments(s, z, part, nth > 0);
    XlsxReadRevs(s, xml);
    return 1;
}

/* 3.5：读回账本表，把修订、开关、批注明细还原到各自的表上 */
static int ApplyLedger(QRef *s, const OOZip *z, const char *part, char **shared, int nshared,
                       int nsheet)
{
    QRef lg;
    QRefInit(&lg);
    if (!ReadOneSheet(&lg, z, part, shared, nshared)) { QRefFree(&lg); return 0; }

    /* 认表头，防同名用户表被误吞 */
    const wchar_t *h0 = QRefCell(&lg, 0, 0), *h6 = QRefCell(&lg, 0, 6);
    if (!h0 || !h6 || wcscmp(h0, L"类型") != 0 || wcscmp(h6, L"正文") != 0)
    {
        QRefFree(&lg);
        return 0;
    }
    int applied = 0;

    int curSheet = -1, prevS = -1, prevR = -1, prevC = -1;
#define LedI(w) ((w) ? (int)wcstol(w, NULL, 10) : 0)
    for (int r = 0; r < lg.rows; r++)
    {
        const wchar_t *t = QRefCell(&lg, r, 0);
        if (!t || (t[0] != L'T' && t[0] != L'R' && t[0] != L'C')) continue;
        const wchar_t *ws = QRefCell(&lg, r, 1);
        int sidx = LedI(ws) - 1;
        if (sidx < 0 || sidx >= nsheet) continue;
        if (sidx != curSheet)
        {
            if (!QRefSheetSelect(s, sidx)) continue;
            curSheet = sidx;
        }
        if (t[0] == L'T')
        {
            QRefSetTrack(s, LedI(QRefCell(&lg, r, 4)));
            applied = 1;
            continue;
        }
        const wchar_t *wr = QRefCell(&lg, r, 2);
        const wchar_t *wc = QRefCell(&lg, r, 3);
        int rr = LedI(wr);
        int cc = LedI(wc);
        if (rr <= 0 || cc <= 0) continue;
        rr--; cc--;
        if (rr >= s->rows || cc >= s->cols) continue;
        if (t[0] == L'R')
        {
            QRefRevMark(s, rr, cc, LedI(QRefCell(&lg, r, 4)));
            applied = 1;
        }
        else
        {
            if (sidx != prevS || rr != prevR || cc != prevC)
            {
                while (QRefCmtDelLast(s, rr, cc) > 0) { }
                prevS = sidx; prevR = rr; prevC = cc;
            }
            const wchar_t *wa = QRefCell(&lg, r, 4);
            const wchar_t *wv = QRefCell(&lg, r, 5);
            const wchar_t *wt = QRefCell(&lg, r, 6);
            int k = QRefCmtAdd(s, rr, cc, wa && wa[0] ? wa : L"未署名", wt ? wt : L"");
            if (LedI(wv)) QRefCmtSolve(s, k - 1);
            applied = 1;
        }
    }
    QRefFree(&lg);
#undef LedI
    return applied;
}

/* 3.8：Excel / WPS 的「共享工作簿」会在包里留 <workbookPr> 之外的 <fileSharing>
   和 xl/revisions/*。本软件按普通工作簿读写，重存后共享关系会断，
   读的时候把这件事记下来，让外壳提示一句。 */
static int g_sharedWb = 0;

int OOXlsxSharedIn(const char *wbxml, int len)
{
    if (!wbxml || len <= 0) return 0;
    const char *e = wbxml + len;
    for (const char *q = wbxml; (q = strstr(q, "<fileSharing")) != NULL && q < e; q += 12)
        return 1;
    return 0;
}

int OOXlsxWasShared(void) { return g_sharedWb; }

/* 4.0：这份包里有没有 Excel 365 的线程批注（xl/threadedComments/） */
static int g_threadedWb = 0;

int OOXlsxWasThreaded(void) { return g_threadedWb; }

int OOXlsxImport(QRef *s, const char *path){

    OOZip z;
    g_sharedWb = 0;
    g_threadedWb = 0;
    if (!OOZipRead(&z, path)) return 0;
    {
        int sl5 = 0;
        const char *st5 = OOZipText(&z, "xl/styles.xml", &sl5);
        LoadStylesMap(st5);
    }


    {
        int wn2 = 0;
        const char *wb2 = OOZipText(&z, "xl/workbook.xml", &wn2);
        if (OOXlsxSharedIn(wb2, wn2)) g_sharedWb = 1;
        for (int i = 0; i < z.n; i++)
        {
            if (z.e[i].name && !strncmp(z.e[i].name, "xl/revisions/", 13)) g_sharedWb = 1;
            if (z.e[i].name && !strncmp(z.e[i].name, "xl/threadedComments/", 20)) g_threadedWb = 1;
        }
    }

    WSheetT sheets[QREF_MAXSHEET + 1];
    int nsheet = LoadSheetList(&z, sheets, QREF_MAXSHEET + 1);
    if (nsheet <= 0)
    {
        const char *one = PickSheet(&z);
        if (!one) { OOZipFree(&z); return 0; }
        snprintf(sheets[0].nm, sizeof(sheets[0].nm), "%s", "工作表1");
        snprintf(sheets[0].part, sizeof(sheets[0].part), "%s", one);
        nsheet = 1;
    }
    /* 3.5：末位那张 _qrev 是账本，不占用户表位 */
    int ledIdx = -1;
    if (nsheet > 1 && !strcmp(sheets[nsheet - 1].nm, "_qrev")) { ledIdx = nsheet - 1; nsheet = ledIdx; }
    if (nsheet > QREF_MAXSHEET) nsheet = QREF_MAXSHEET;
    if (ledIdx > QREF_MAXSHEET) ledIdx = -1;

    char **shared = NULL;
    int nshared = LoadShared(&z, &shared);

    QRefInit(s);
    int got = 0;
    for (int i = 0; i < nsheet; i++)
    {
        wchar_t nm[80];
        U8ToW(sheets[i].nm, nm, 80);
        if (i > 0 && QRefSheetAdd(s, nm) < 0) break;
        if (!ReadOneSheet(s, &z, sheets[i].part, shared, nshared))
        {
            if (i == 0)
            {
                for (int k = 0; k < nshared; k++) free(shared[k]);
                free(shared);
                QRefFree(s);
                OOZipFree(&z);
                return 0;
            }
            break;
        }
        QRefSheetRename(s, s->cur, nm);
        got++;
    }

    if (ledIdx >= 0 && got > 0 && !ApplyLedger(s, &z, sheets[ledIdx].part, shared, nshared, got))
    {
        /* 不是我们的账本，就当普通表装回去 */
        wchar_t nm2[80];
        U8ToW(sheets[ledIdx].nm, nm2, 80);
        if (QRefSheetAdd(s, nm2) >= 0 && ReadOneSheet(s, &z, sheets[ledIdx].part, shared, nshared))
        {
            QRefSheetRename(s, s->cur, nm2);
            got++;
        }
    }

    if (got > 1 && s->cur != 0) QRefSheetSelect(s, 0);
    s->dirty = 0;   /* 3.7：刚打开的文件不该顶着「未保存」 */

    for (int i = 0; i < nshared; i++) free(shared[i]);
    free(shared);
    OOZipFree(&z);
    return 1;
}

/* ---------------- 写 ---------------- */

static void SXcat(SX *b, const char *s, int n)
{
    if (b->n + n + 1 > b->cap)
    {
        int cap = b->cap ? b->cap : 256;
        while (cap < b->n + n + 1) cap *= 2;
        char *p = (char *)realloc(b->p, (size_t)cap);
        if (!p) return;
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->n, s, (size_t)n);
    b->n += n;
    b->p[b->n] = 0;
}

/* 图片字节 → 扩展名 */
static const char *BytesExt(const unsigned char *b, int n){
    if (n >= 8 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') return "png";
    if (n >= 3 && b[0] == 0xFF && b[1] == 0xD8) return "jpeg";
    if (n >= 4 && b[0] == 'G' && b[1] == 'I' && b[2] == 'F') return "gif";
    if (n >= 2 && b[0] == 'B' && b[1] == 'M') return "bmp";
    return "png";
}

/* 在 [Content_Types].xml 里补一个 Override（已存在就不动） */
static void CTXAddOverride(OOZip *z, const char *part, const char *ctype)
{
    int n = 0;
    unsigned char *x = OOZipGet(z, "[Content_Types].xml", &n);
    if (!x || n <= 0) { free(x); return; }
    char *s = (char *)x;
    if (s && strstr(s, part)) { free(x); return; }
    const char *end = s ? strstr(s, "</Types>") : NULL;
    if (!end) { free(x); return; }
    SX o;
    SXInit(&o);
    SXcat(&o, s, (int)(end - s));
    SXf(&o, "<Override PartName=\"%s\" ContentType=\"%s\"/>", part, ctype);
    SXs(&o, s + (end - s));
    OOZipSet(z, "[Content_Types].xml", o.p, o.n);
    SXFree(&o);
    free(x);
}

/* 在 [Content_Types].xml 里补一个 Default 扩展名 */
static void CTXAddDefault(OOZip *z, const char *ext, const char *ctype)
{
    int n = 0;
    unsigned char *x = OOZipGet(z, "[Content_Types].xml", &n);
    if (!x || n <= 0) { free(x); return; }
    char *s = (char *)x;
    char pat[64];
    snprintf(pat, sizeof(pat), "Extension=\"%s\"", ext);
    if (s && strstr(s, pat)) { free(x); return; }
    const char *end = s ? strstr(s, "</Types>") : NULL;
    if (!end) { free(x); return; }
    SX o;
    SXInit(&o);
    SXcat(&o, s, (int)(end - s));
    SXf(&o, "<Default Extension=\"%s\" ContentType=\"%s\"/>", ext, ctype);
    SXs(&o, s + (end - s));
    OOZipSet(z, "[Content_Types].xml", o.p, o.n);
    SXFree(&o);
    free(x);
}

/* 改一个 rels 文件：先删同 Id 的旧条目，再在 </Relationships> 前插新条目 */
static void RelsUpsert(OOZip *z, const char *relsPath, const char *id, const char *type, const char *target)
{
    int n = 0;
    unsigned char *x = OOZipGet(z, relsPath, &n);
    char *s = (x && n > 0) ? (char *)x : NULL;
    const char *tslash = strrchr(type, '/');
    const char *tail = tslash ? tslash + 1 : type;
    SX o;
    SXInit(&o);
    SXs(&o, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
    if (s)
    {
        const char *p = s;
        while ((p = strstr(p, "<Relationship ")) != NULL)
        {
            const char *e = strstr(p, "/>");
            if (!e) break;
            char body[900];
            int bl = (int)(e - p);
            if (bl > 0 && bl < (int)sizeof(body))
            {
                memcpy(body, p, (size_t)bl);
                body[bl] = 0;
                char idv[64], tv[400];
                idv[0] = 0;
                AttrS(body, "Id=", idv, sizeof(idv));
                AttrS(body, "Type=", tv, sizeof(tv));
                const char *vsl = strrchr(tv, '/');
                const char *vtail = vsl ? vsl + 1 : tv;
                if (strcmp(idv, id) != 0 && strcmp(vtail, tail) != 0)
                    SXcat(&o, p, (int)(e + 2 - p));
            }
            p = e + 2;
        }
    }
    SXf(&o, "<Relationship Id=\"%s\" Type=\"%s\" Target=\"%s\"/>", id, type, target);
    SXs(&o, "</Relationships>");
    OOZipSet(z, relsPath, o.p, o.n);
    SXFree(&o);
    free(x);
}

static const char *CT_XLSX =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
    "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
    "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
    "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
    "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
    "</Types>";

static const char *RELS_ROOT_X =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
    "</Relationships>";

static const char *WB_XML =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\""
    " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
    "<sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets>"
    "<calcPr calcId=\"0\" fullCalcOnLoad=\"1\"/>"   /* 3.0：带公式的文件打开即重算 */
    "</workbook>";

static const char *WB_RELS =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
    "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
    "</Relationships>";

/* 3.3：把某一张表的数据当成一个独立 QRef 视图，多表导出时逐张生成 */
static void AsSheet(const QRef *s, int i, QRef *out)
{
    memset(out, 0, sizeof(*out));
    if (i == s->cur)
    {
        memcpy(out, s, sizeof(QRef));
        out->cmts = s->cmts;
        out->ncmt = s->ncmt;
        out->track = s->track;
        return;
    }
    const QRefSheet *sh = &s->slots[i];
    out->rows = sh->rows; out->cols = sh->cols; out->c = sh->c; out->rh = sh->rh;
    memcpy(out->cw, sh->cw, sizeof(out->cw));
    memcpy(out->mg, sh->mg, sizeof(out->mg));
    out->nmg = sh->nmg; out->frzR = sh->frzR; out->frzC = sh->frzC;
    out->hid = sh->hid;
    out->cmts = sh->cmts; out->ncmt = sh->ncmt; out->cacmt = sh->cacmt;
    out->track = sh->track;
}

/* 4.4：本程序 6 种数字格式对应的内建 numFmtId（0 常规 / 2 0.00 / 4 #,##0.00 / 10 0.00% / 7 ¥#,##0.00 / 1 0） */
static int NfIdOf(unsigned char fmt)
{
    switch (fmt & 0x3F)
    {
    case 1: return 2;
    case 2: return 4;
    case 3: return 10;
    case 4: return 7;
    case 5: return 1;
    default: return 0;
    }
}

static const char *STYLES_X =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
    "<fonts count=\"1\"><font><sz val=\"11\"/><name val=\"宋体\"/></font></fonts>"
    "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills>"
    "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
    "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
    "<cellXfs count=\"6\">"
    "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
    "<xf numFmtId=\"2\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
    "<xf numFmtId=\"4\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
    "<xf numFmtId=\"10\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
    "<xf numFmtId=\"7\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
    "<xf numFmtId=\"1\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
    "</cellXfs>"
    "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>"
    "</styleSheet>";

static void ColName(int c, char *out)
{
    char tmp[8];
    int n = 0;
    c++;
    while (c > 0)
    {
        int m = (c - 1) % 26;
        tmp[n++] = (char)('A' + m);
        c = (c - 1) / 26;
    }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
}

static void BuildSheet(const QRef *s, SX *x, int hasDrawing, int hasCmt, int isFirst)
{
    SXs(x, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n");
    SXs(x, "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\""
            " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">");
    char c1[8], c2[8];
    ColName(0, c1);
    ColName(s->cols - 1, c2);
    SXf(x, "<dimension ref=\"%s1:%s%d\"/>", c1, c2, s->rows);
    if (isFirst)
        SXs(x, "<sheetViews><sheetView workbookViewId=\"0\" tabSelected=\"1\">"
                "<pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/>"
                "</sheetView></sheetViews>");
    else
        SXs(x, "<sheetViews><sheetView workbookViewId=\"0\">"
                "<pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/>"
                "</sheetView></sheetViews>");
    SXs(x, "<sheetFormatPr defaultRowHeight=\"15\"/>");

    /* 列宽 */
    SXs(x, "<cols>");
    for (int c = 0; c < s->cols; c++)
    {
        int px = s->cw[c] > 0 ? s->cw[c] : QREF_DEFCOLW;
        SXf(x, "<col min=\"%d\" max=\"%d\" width=\"%.2f\" customWidth=\"1\"/>", c + 1, c + 1, px / 7.0);
    }
    SXs(x, "</cols>");

    SXs(x, "<sheetData>");
    for (int r = 0; r < s->rows; r++)
    {
        int h = QRefRowH(s, r);
        SXf(x, "<row r=\"%d\"", r + 1);
        if (h > 0 && h != QREF_ROWH) SXf(x, " ht=\"%.2f\" customHeight=\"1\"", h * 0.75);
        SXs(x, ">");
        for (int c = 0; c < s->cols; c++)
        {
            const wchar_t *t = QRefCell(s, r, c);
            if (!t || !t[0]) continue;
            char ref[40], cn[8], st[16];
            ColName(c, cn);
            snprintf(ref, sizeof(ref), "%s%d", cn, r + 1);
            {
                unsigned char f4 = (unsigned char)(QRefCellFmt(s, r, c) & 0x3F);
                if (f4 > 5) f4 = 0;
                if (f4) snprintf(st, sizeof(st), " s=\"%d\"", (int)f4);
                else st[0] = 0;
            }
            if (t[0] == L'=')
            {
                /* 3.0：公式写成真公式 <f>，缓存结果放 <v>，打开就是能算的活公式 */
                int kind = 0;
                double v = QRefCellResult(s, r, c, &kind);
                if (kind == 0)
                {
                    SXf(x, "<c r=\"%s\"%s><f>", ref, st);
                    SXwEscX(x, t + 1, -1);
                    SXf(x, "</f><v>%.15g</v></c>", v);
                    continue;
                }
                if (kind == 2)
                {
                    SXf(x, "<c r=\"%s\"%s t=\"b\"><f>", ref, st);
                    SXwEscX(x, t + 1, -1);
                    SXf(x, "</f><v>%d</v></c>", v != 0 ? 1 : 0);
                    continue;
                }
                /* 文本 / 错误结果：照显示值写文本，别让 Excel 里冒出怪数 */
                wchar_t db[256];
                const wchar_t *d = QRefDisp(s, r, c, db, 256);
                SXf(x, "<c r=\"%s\" t=\"inlineStr\"><is><t xml:space=\"preserve\">", ref);
                SXwEscX(x, d, -1);
                SXs(x, "</t></is></c>");
                continue;
            }
            {
                /* 3.0：能读成数字的写真数字，Excel / WPS 里才能直接参与计算 */
                wchar_t *end = NULL;
                double dv = wcstod(t, &end);
                if (end && end != t && *end == 0)
                {
                    SXf(x, "<c r=\"%s\"%s><v>%.15g</v></c>", ref, st, dv);
                    continue;
                }
            }
            SXf(x, "<c r=\"%s\" t=\"inlineStr\"><is><t xml:space=\"preserve\">", ref);
            SXwEscX(x, t, -1);
            SXs(x, "</t></is></c>");
        }
        SXs(x, "</row>");
    }
    SXs(x, "</sheetData>");

    /* 合并单元格：必须在 sheetData 之后 */
    if (s->nmg > 0)
    {
        SXf(x, "<mergeCells count=\"%d\">", s->nmg);
        for (int i = 0; i < s->nmg; i++)
        {
            char a[8], b[8];
            ColName(s->mg[i].c1, a);
            ColName(s->mg[i].c2, b);
            SXf(x, "<mergeCell ref=\"%s%d:%s%d\"/>", a, s->mg[i].r1 + 1, b, s->mg[i].r2 + 1);
        }
        SXs(x, "</mergeCells>");
    }
    if (hasDrawing) SXs(x, "<drawing r:id=\"rId100\"/>");
    if (hasCmt) SXs(x, "<legacyDrawing r:id=\"rId102\"/>");

    /* 3.4：单元格修订随表走 —— 放进 extLst，Excel 打开时忽略，本程序读回时还原 */
    int nrev = QRefRevCount(s);
    if (nrev > 0)
    {
        SXs(x, "<extLst><ext uri=\"{7D1A3C64-5E1B-4B2A-9C11-51F0A0B1C2D3}\""
                " xmlns:qr=\"https://quiddre.dev/ns/rev\"><qr:revs>");
        for (int r = 0; r < s->rows; r++)
            for (int c = 0; c < s->cols; c++)
            {
                int k = QRefCellRev(s, r, c);
                if (k > 0) SXf(x, "%d,%d,%d;", r, c, k);
            }
        SXs(x, "</qr:revs>");
        SXf(x, "<qr:track>%d</qr:track>", QRefTrack(s));
        SXs(x, "</ext></extLst>");
    }
    SXs(x, "</worksheet>");
}

/* 从图片字节读像素宽高（PNG / JPEG / GIF / BMP），失败给 0 */
static void ImgSize(const unsigned char *b, int n, int *w, int *h)
{
    *w = 0; *h = 0;
    if (!b || n < 24) return;
    if (b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G')
    {
        *w = (b[16] << 24) | (b[17] << 16) | (b[18] << 8) | b[19];
        *h = (b[20] << 24) | (b[21] << 16) | (b[22] << 8) | b[23];
        return;
    }
    if (b[0] == 'G' && b[1] == 'I' && b[2] == 'F')
    {
        *w = b[6] | (b[7] << 8);
        *h = b[8] | (b[9] << 8);
        return;
    }
    if (b[0] == 'B' && b[1] == 'M')
    {
        *w = b[18] | (b[19] << 8) | (b[20] << 16) | (b[21] << 24);
        *h = b[22] | (b[23] << 8) | (b[24] << 16) | (b[25] << 24);
        if (*h < 0) *h = -*h;
        return;
    }
    if (b[0] == 0xFF && b[1] == 0xD8)
    {
        int i = 2;
        while (i + 9 < n)
        {
            if (b[i] != 0xFF) { i++; continue; }
            unsigned char m = b[i + 1];
            if (m == 0xC0 || m == 0xC1 || m == 0xC2 || m == 0xC3)
            {
                *h = (b[i + 5] << 8) | b[i + 6];
                *w = (b[i + 7] << 8) | b[i + 8];
                return;
            }
            int len = (b[i + 2] << 8) | b[i + 3];
            if (len < 2) return;
            i += 2 + len;
        }
    }
}

/* 生成 xl/drawings/drawingN.xml 与 rels，并把 media 塞进包里；返回放了几张图 */
static int BuildDrawing(OOZip *z, const QRef *s, int sheetNo)
{
    int nimg = 0;
    for (int r = 0; r < s->rows; r++)
        for (int c = 0; c < s->cols; c++)
        {
            const QRefCellT *x = &s->c[(size_t)r * s->cols + c];
            if (x->img && x->imgLen > 0) nimg++;
        }
    if (nimg <= 0) return 0;

    SX d, rel;
    SXInit(&d);
    SXInit(&rel);
    SXs(&d, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
            "<xdr:wsDr xmlns:xdr=\"http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing\""
            " xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
            " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">");
    SXs(&rel, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
              "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");

    int idx = 0;
    for (int r = 0; r < s->rows; r++)
        for (int c = 0; c < s->cols; c++)
        {
            const QRefCellT *x = &s->c[(size_t)r * s->cols + c];
            if (!x->img || x->imgLen <= 0) continue;
            idx++;
            int pw = 0, ph = 0;
            ImgSize(x->img, x->imgLen, &pw, &ph);
            if (pw <= 0) pw = 120;
            if (ph <= 0) ph = 90;
            long long cx = (long long)pw * 9525LL;
            long long cy = (long long)ph * 9525LL;
            char media[64];
            char reuse[240];
            reuse[0] = 0;
            /* 原包里已有同样字节的 media 就复用，不再存一份 */
            for (int k = 0; k < z->n; k++)
            {
                if (strncmp(z->e[k].name, "xl/media/", 9) != 0) continue;
                if (z->e[k].len != x->imgLen || !z->e[k].data) continue;
                if (memcmp(z->e[k].data, x->img, (size_t)x->imgLen) != 0) continue;
                snprintf(reuse, sizeof(reuse), "../media/%s", z->e[k].name + 9);
                break;
            }

            SXf(&d, "<xdr:oneCellAnchor><xdr:from><xdr:col>%d</xdr:col><xdr:colOff>0</xdr:colOff>"
                    "<xdr:row>%d</xdr:row><xdr:rowOff>0</xdr:rowOff></xdr:from>"
                    "<xdr:ext cx=\"%lld\" cy=\"%lld\"/>"
                    "<xdr:pic><xdr:nvPicPr><xdr:cNvPr id=\"%d\" name=\"Picture %d\"/><xdr:cNvPicPr/></xdr:nvPicPr>"
                    "<xdr:blipFill><a:blip r:embed=\"rId%d\"/><a:stretch><a:fillRect/></a:stretch></xdr:blipFill>"
                    "<xdr:spPr><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></xdr:spPr></xdr:pic>"
                    "<xdr:clientData/></xdr:oneCellAnchor>",
                 c, r, cx, cy, idx, idx, idx);

            if (reuse[0])
            {
                SXf(&rel, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\""
                          " Target=\"%s\"/>", idx, reuse);
            }
            else
            {
                snprintf(media, sizeof(media), "qimg%d_%d.%s", sheetNo, idx, BytesExt(x->img, x->imgLen));
                SXf(&rel, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\""
                          " Target=\"../media/%s\"/>", idx, media);
                char part[64];
                snprintf(part, sizeof(part), "xl/media/%s", media);
                OOZipSet(z, part, x->img, x->imgLen);

                const char *ext = BytesExt(x->img, x->imgLen);
                if (!strcmp(ext, "png")) CTXAddDefault(z, "png", "image/png");
                else if (!strcmp(ext, "jpeg")) CTXAddDefault(z, "jpeg", "image/jpeg");
                else if (!strcmp(ext, "gif")) CTXAddDefault(z, "gif", "image/gif");
                else if (!strcmp(ext, "bmp")) CTXAddDefault(z, "bmp", "image/bmp");
            }
        }
    SXs(&d, "</xdr:wsDr>");
    SXs(&rel, "</Relationships>");

    char part[64], rpart[80], rels[96];
    snprintf(part, sizeof(part), "xl/drawings/drawing%d.xml", sheetNo);
    snprintf(rpart, sizeof(rpart), "xl/drawings/_rels/drawing%d.xml.rels", sheetNo);
    OOZipSet(z, part, d.p, d.n);
    OOZipSet(z, rpart, rel.p, rel.n);
    SXFree(&d);
    SXFree(&rel);

    char ctPart[80];
    snprintf(ctPart, sizeof(ctPart), "/xl/drawings/drawing%d.xml", sheetNo);
    CTXAddOverride(z, ctPart,
                   "application/vnd.openxmlformats-officedocument.drawing+xml");
    snprintf(rels, sizeof(rels), "xl/worksheets/_rels/sheet%d.xml.rels", sheetNo);
    char tgt[64];
    snprintf(tgt, sizeof(tgt), "../drawings/drawing%d.xml", sheetNo);
    RelsUpsert(z, rels, "rId100",
               "http://schemas.openxmlformats.org/officeDocument/2006/relationships/drawing",
               tgt);
    return nimg;
}


/* 3.2：批注 —— 写 xl/commentsN.xml + vmlDrawingN.vml（3.3 一格多条合并成一条批注） */
/* ---------------- 3.5：隐藏账本表 _qrev ----------------
   Excel 没有单元格级修订，也没有一格多条批注的槽位。extLst 里塞私有标签，
   Excel 重新保存时有权把整段丢掉；所以把账记在 Excel 自己保留的地方：
   一张 state="veryHidden" 的表，读回时据此还原，再把它从模型里丢掉。 */

#define QREV_LEDGER L"_qrev"

static int LedgerNeeded(const QRef *s)
{
    int ns = (s->nslots > 0 && s->slots) ? s->nslots : 1;
    if (ns > QREF_MAXSHEET) ns = QREF_MAXSHEET;
    /* 用户自己就有一张叫 _qrev 的表时，不写账本，免得撞名把文件写坏 */
    for (int i = 0; i < ns; i++)
    {
        const wchar_t *nm = QRefSheetName(s, i);
        if (nm && wcscmp(nm, QREV_LEDGER) == 0) return 0;
    }
    for (int i = 0; i < ns; i++)
    {
        QRef one;
        AsSheet(s, i, &one);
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

static void LedCell(SX *x, int r, int col, const wchar_t *t)
{
    if (!t) return;
    char cn[8];
    ColName(col, cn);
    SXf(x, "<c r=\"%s%d\" t=\"inlineStr\"><is><t xml:space=\"preserve\">", cn, r + 1);
    SXwEscX(x, t, -1);
    SXs(x, "</t></is></c>");
}

static void BuildLedger(const QRef *s, SX *x)
{
    SXs(x, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n");
    SXs(x, "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\""
            " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">");
    SXs(x, "<dimension ref=\"A1:G4096\"/><sheetViews><sheetView workbookViewId=\"0\"/>"
            "</sheetViews><sheetFormatPr defaultRowHeight=\"15\"/>");
    SXs(x, "<cols><col min=\"1\" max=\"1\" width=\"8\" customWidth=\"1\"/>"
            "<col min=\"2\" max=\"2\" width=\"6\" customWidth=\"1\"/>"
            "<col min=\"3\" max=\"4\" width=\"7\" customWidth=\"1\"/>"
            "<col min=\"5\" max=\"5\" width=\"12\" customWidth=\"1\"/>"
            "<col min=\"6\" max=\"6\" width=\"7\" customWidth=\"1\"/>"
            "<col min=\"7\" max=\"7\" width=\"48\" customWidth=\"1\"/></cols>");
    SXs(x, "<sheetData>");

    int row = 0;
    static const wchar_t *hdr[7] = { L"类型", L"表", L"行", L"列", L"作者或类型", L"已处理", L"正文" };
    SXf(x, "<row r=\"%d\">", row + 1);
    for (int i = 0; i < 7; i++) LedCell(x, row, i, hdr[i]);
    SXs(x, "</row>");
    row++;

    int ns = (s->nslots > 0 && s->slots) ? s->nslots : 1;
    if (ns > QREF_MAXSHEET) ns = QREF_MAXSHEET;

    for (int i = 0; i < ns; i++)
    {
        QRef one;
        AsSheet(s, i, &one);
        wchar_t wb[16];

        /* 修订开关 */
        swprintf(wb, 16, L"%d", QRefTrack(&one));
        wchar_t sv[16];
        swprintf(sv, 16, L"%d", i + 1);
        SXf(x, "<row r=\"%d\">", row + 1);
        LedCell(x, row, 0, L"T");
        LedCell(x, row, 1, sv);
        LedCell(x, row, 4, wb);
        SXs(x, "</row>");
        row++;

        /* 每一格的修订类型 */
        for (int r = 0; r < one.rows; r++)
            for (int c = 0; c < one.cols; c++)
            {
                int k = QRefCellRev(&one, r, c);
                if (k <= 0) continue;
                wchar_t wr[16], wc[16], wk[16];
                swprintf(wr, 16, L"%d", r + 1);
                swprintf(wc, 16, L"%d", c + 1);
                swprintf(wk, 16, L"%d", k);
                SXf(x, "<row r=\"%d\">", row + 1);
                LedCell(x, row, 0, L"R");
                LedCell(x, row, 1, sv);
                LedCell(x, row, 2, wr);
                LedCell(x, row, 3, wc);
                LedCell(x, row, 4, wk);
                SXs(x, "</row>");
                row++;
            }

        /* 批注明细：一条一行，顺序与内存里一致，已处理单独一列 */
        int ncm = one.ncmt > 512 ? 512 : one.ncmt;
        for (int k = 0; k < ncm; k++)
        {
            const QRefCmt *cm = QRefCmtRef(&one, k);
            if (!cm || !cm->text[0]) continue;
            wchar_t wr[16], wc[16], ws[8];
            swprintf(wr, 16, L"%d", cm->r + 1);
            swprintf(wc, 16, L"%d", cm->c + 1);
            swprintf(ws, 8, L"%d", cm->solved ? 1 : 0);
            SXf(x, "<row r=\"%d\">", row + 1);
            LedCell(x, row, 0, L"C");
            LedCell(x, row, 1, sv);
            LedCell(x, row, 2, wr);
            LedCell(x, row, 3, wc);
            LedCell(x, row, 4, cm->author);
            LedCell(x, row, 5, ws);
            LedCell(x, row, 6, cm->text);
            SXs(x, "</row>");
            row++;
        }
    }
    SXs(x, "</sheetData></worksheet>");
}

static int CmtAuthorId(const QRef *s, int i, wchar_t list[][32], int *n)
{
    /* 3.8：作者空着不写空 <author/>，Excel / WPS 认不出会显示成空名字，统一兜成「未署名」 */
    const wchar_t *a = s->cmts[i].author[0] ? s->cmts[i].author : L"未署名";
    for (int k = 0; k < *n; k++)
        if (wcscmp(list[k], a) == 0) return k;
    if (*n >= 16) return 0;
    wcsncpy(list[*n], a, 31);
    list[*n][31] = 0;
    return (*n)++;
}

static void BuildComments(const QRef *s, SX *x)
{
    wchar_t authors[16][32];
    int na = 0;
    int ids[512];
    int ncm = s->ncmt > 512 ? 512 : s->ncmt;

    SXs(x, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n");
    SXs(x, "<comments xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">");
    SXs(x, "<authors>");
    for (int i = 0; i < ncm; i++)
    {
        if (QRefCmtAt(s, s->cmts[i].r, s->cmts[i].c) != i) { ids[i] = 0; continue; }
        ids[i] = CmtAuthorId(s, i, authors, &na);
    }
    for (int k = 0; k < na; k++)
    {
        SXs(x, "<author>");
        SXwEscX(x, authors[k], -1);
        SXs(x, "</author>");
    }
    SXs(x, "</authors><commentList>");
    for (int i = 0; i < ncm; i++)
    {
        if (QRefCmtAt(s, s->cmts[i].r, s->cmts[i].c) != i) continue;
        char cn[8], pref[240];
        ColName(s->cmts[i].c, cn);
        snprintf(pref, sizeof(pref), "<comment ref=\"%s%d\" authorId=\"%d\" shapeId=\"0\"><text>"
                 "<r><rPr><sz val=\"9\"/><rFont val=\"Tahoma\"/></rPr><t>", cn, s->cmts[i].r + 1, ids[i]);
        SXs(x, pref);
        int first = 1;
        for (int k = i; k < ncm; k++)
        {
            if (s->cmts[k].r != s->cmts[i].r || s->cmts[k].c != s->cmts[i].c) continue;
            if (!first) SXwEscX(x, L"\n", 1);
            if (s->cmts[k].solved) SXs(x, "[已处理] ");
            SXwEscX(x, s->cmts[k].text, -1);
            first = 0;
        }
        SXs(x, "</t></r></text></comment>");
    }
    SXs(x, "</commentList></comments>");
}

static void BuildVml(const QRef *s, SX *x)
{
    SXs(x, "<xml xmlns:v=\"urn:schemas-microsoft-com:vml\""
            " xmlns:o=\"urn:schemas-microsoft-com:office:office\""
            " xmlns:x=\"urn:schemas-microsoft-com:office:excel\">");
    SXs(x, "<o:shapelayout v:ext=\"edit\"><o:idmap v:ext=\"edit\" data=\"1\"/></o:shapelayout>");
    SXs(x, "<v:shapetype id=\"_x0000_t202\" coordsize=\"21600,21600\" o:spt=\"202\""
            " path=\"m,l,21600r21600,l21600,xe\"><v:stroke joinstyle=\"miter\"/>"
            "<v:path gradientshapeok=\"t\" o:connecttype=\"rect\"/></v:shapetype>");
    int idx = 0;
    for (int i = 0; i < s->ncmt && i < 512; i++)
    {
        if (QRefCmtAt(s, s->cmts[i].r, s->cmts[i].c) != i) continue;
        int r = s->cmts[i].r, c = s->cmts[i].c;
        idx++;
        SXf(x, "<v:shape id=\"_x0000_s%d\" type=\"#_x0000_t202\""
               " style=\"position:absolute;margin-left:60pt;margin-top:2pt;width:108pt;"
               "height:59.25pt;z-index:%d;visibility:hidden\" fillcolor=\"#ffffe1\""
               " o:insetmode=\"auto\"><v:fill color2=\"#ffffe1\"/>"
               "<v:shadow on=\"t\" color=\"black\" obscured=\"t\"/>"
               "<v:path o:connecttype=\"none\"/><v:textbox style=\"mso-direction-alt:auto\">"
               "<div style=\"text-align:left\"></div></v:textbox>"
               "<x:ClientData ObjectType=\"Note\"><x:MoveWithCells/><x:SizeWithCells/>"
               "<x:Anchor>%d, 15, %d, 2, %d, 47, %d, 14</x:Anchor>"
               "<x:AutoFill>False</x:AutoFill><x:Row>%d</x:Row><x:Column>%d</x:Column>"
               "</x:ClientData></v:shape>", 1024 + idx, idx,
               c + 1, r, c + 3, r + 3, r, c);
    }
    SXs(x, "</xml>");
}

int OOXlsxExport(const QRef *s, const char *path, const OOZip *base)

{
    OOZip z;
    int baseN = 0;
    memset(&z, 0, sizeof(z));
    if (base && base->ok)
    {
        z.e = (OOEnt *)calloc((size_t)(base->n + 16), sizeof(OOEnt));
        if (!z.e) return 0;
        memcpy(z.e, base->e, sizeof(OOEnt) * (size_t)base->n);
        z.n = base->n;
        z.cap = base->n + 16;
        z.ok = 1;
        z.own = 0;
        baseN = base->n;
    }

    int nsheet = (s->nslots > 0 && s->slots) ? s->nslots : 1;
    if (nsheet > QREF_MAXSHEET) nsheet = QREF_MAXSHEET;

    if (OOZipFind(&z, "xl/styles.xml") < 0)
        OOZipSet(&z, "xl/styles.xml", (unsigned char *)STYLES_X, (int)strlen(STYLES_X));
    if (OOZipFind(&z, "[Content_Types].xml") < 0)
        OOZipSet(&z, "[Content_Types].xml", (unsigned char *)CT_XLSX, (int)strlen(CT_XLSX));
    if (OOZipFind(&z, "_rels/.rels") < 0)
        OOZipSet(&z, "_rels/.rels", (unsigned char *)RELS_ROOT_X, (int)strlen(RELS_ROOT_X));

    SX wb, wr;
    SXInit(&wb);
    SXInit(&wr);
    SXs(&wb, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
             "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\""
             " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
             "<sheets>");
    SXs(&wr, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
             "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");

    for (int i = 0; i < nsheet; i++)
    {
        QRef tmp;
        AsSheet(s, i, &tmp);

        int nimg = 0;
        for (int r = 0; r < tmp.rows; r++)
            for (int c = 0; c < tmp.cols; c++)
            {
                const QRefCellT *x = &tmp.c[(size_t)r * tmp.cols + c];
                if (x->img && x->imgLen > 0) nimg++;
            }
        int ncmt = tmp.ncmt > 512 ? 512 : tmp.ncmt;

        SX sheet;
        SXInit(&sheet);
        BuildSheet(&tmp, &sheet, nimg > 0, ncmt > 0, i == 0);
        char part[64];
        snprintf(part, sizeof(part), "xl/worksheets/sheet%d.xml", i + 1);
        OOZipSet(&z, part, sheet.p, sheet.n);
        SXFree(&sheet);

        char ctPart[80];
        snprintf(ctPart, sizeof(ctPart), "/xl/worksheets/sheet%d.xml", i + 1);
        CTXAddOverride(&z, ctPart,
                       "application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml");

        if (nimg > 0) BuildDrawing(&z, &tmp, i + 1);

        if (ncmt > 0)
        {
            SX cm, vm;
            SXInit(&cm);
            SXInit(&vm);
            BuildComments(&tmp, &cm);
            BuildVml(&tmp, &vm);
            char cmPart[64], vmPart[80];
            snprintf(cmPart, sizeof(cmPart), "xl/comments%d.xml", i + 1);
            snprintf(vmPart, sizeof(vmPart), "xl/drawings/vmlDrawing%d.vml", i + 1);
            OOZipSet(&z, cmPart, cm.p, cm.n);
            OOZipSet(&z, vmPart, vm.p, vm.n);
            SXFree(&cm);
            SXFree(&vm);

            char ctCmt[80];
            snprintf(ctCmt, sizeof(ctCmt), "/xl/comments%d.xml", i + 1);
            CTXAddOverride(&z, ctCmt,
                           "application/vnd.openxmlformats-officedocument.spreadsheetml.comments+xml");
            CTXAddDefault(&z, "vml", "application/vnd.openxmlformats-officedocument.vmlDrawing");

            char rels[96], tgt[64];
            snprintf(rels, sizeof(rels), "xl/worksheets/_rels/sheet%d.xml.rels", i + 1);
            snprintf(tgt, sizeof(tgt), "../comments%d.xml", i + 1);
            RelsUpsert(&z, rels, "rId101",
                       "http://schemas.openxmlformats.org/officeDocument/2006/relationships/comments", tgt);
            snprintf(tgt, sizeof(tgt), "../drawings/vmlDrawing%d.vml", i + 1);
            RelsUpsert(&z, rels, "rId102",
                       "http://schemas.openxmlformats.org/officeDocument/2006/relationships/vmlDrawing", tgt);
        }

        const wchar_t *nm = QRefSheetName(s, i);
        wchar_t defnm[32];
        if (!nm || !nm[0])
        {
            swprintf(defnm, 32, L"Sheet%d", i + 1);
            nm = defnm;
        }
        SXs(&wb, "<sheet name=\"");
        SXwEscX(&wb, nm, -1);
        SXf(&wb, "\" sheetId=\"%d\" r:id=\"rId%d\"/>", i + 1, i + 1);
        SXf(&wr, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\""
                 " Target=\"worksheets/sheet%d.xml\"/>", i + 1, i + 1);
    }

    /* 3.5：有修订或多条批注时，多挂一张 veryHidden 的账本表 */
    int led = LedgerNeeded(s);
    int ridStyles = nsheet + 1;
    if (led)
    {
        SX lg;
        SXInit(&lg);
        BuildLedger(s, &lg);
        char lgPart[64];
        snprintf(lgPart, sizeof(lgPart), "xl/worksheets/sheet%d.xml", nsheet + 1);
        OOZipSet(&z, lgPart, lg.p, lg.n);
        SXFree(&lg);

        char lgCt[80];
        snprintf(lgCt, sizeof(lgCt), "/xl/worksheets/sheet%d.xml", nsheet + 1);
        CTXAddOverride(&z, lgCt,
                       "application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml");

        SXf(&wb, "<sheet name=\"_qrev\" sheetId=\"%d\" state=\"veryHidden\" r:id=\"rId%d\"/>",
             nsheet + 1, nsheet + 1);
        SXf(&wr, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\""
                 " Target=\"worksheets/sheet%d.xml\"/>", nsheet + 1, nsheet + 1);
        ridStyles = nsheet + 2;
    }

    SXs(&wb, "</sheets><calcPr calcId=\"0\" fullCalcOnLoad=\"1\"/></workbook>");
    SXf(&wr, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\""
             " Target=\"styles.xml\"/></Relationships>", ridStyles);
    OOZipSet(&z, "xl/workbook.xml", wb.p, wb.n);
    OOZipSet(&z, "xl/_rels/workbook.xml.rels", wr.p, wr.n);
    SXFree(&wb);
    SXFree(&wr);

    int ok = OOZipWrite(&z, path);
    for (int i = baseN; i < z.n; i++) { free(z.e[i].name); free(z.e[i].data); }
    free(z.e);
    return ok;
}

