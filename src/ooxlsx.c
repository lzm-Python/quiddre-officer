/*
 * ooxlsx.c - XLSX ↔ QRef 双向
 *
 *   读：xl/worksheets/sheet1.xml（或第一个 sheet）+ sharedStrings，行列、列宽、行高搬进 QRef。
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

int OOXlsxImport(QRef *s, const char *path){
    OOZip z;
    if (!OOZipRead(&z, path)) return 0;

    const char *sheetName = PickSheet(&z);
    int xn = 0;
    const char *xml = sheetName ? OOZipText(&z, sheetName, &xn) : NULL;
    if (!xml)
    {
        OOZipFree(&z);
        return 0;
    }

    char **shared = NULL;
    int nshared = LoadShared(&z, &shared);

    /* 先量尺寸：最大行号、最大列号 */
    int maxRow = 0, maxCol = 0;
    for (const char *p = xml; (p = strstr(p, "<row ")) != NULL; p += 5)
    {
        int r = 0;
        if (AttrI(p, "r=", &r) && r > maxRow) maxRow = r;
        for (const char *c = p; (c = strstr(c, "<c ")) != NULL && c < strstr(p, "</row>"); c += 3)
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

    QRefInit(s);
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
            /* 3.0 修：属性 / 子标签一律只在本格范围内找。
               原来直接 AttrS(c,...) 会一路搜到后面格子，A1 这种没写 t= 的
               数字格会被误认成 B1 的 inlineStr，公式格的 <f> 又被当成文本读。 */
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
                /* str / b / e / 无 t（数字、公式缓存值）都从 <v> 取 */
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
        }
    }

    for (int i = 0; i < nshared; i++) free(shared[i]);
    free(shared);

    /* 合并单元格：<mergeCells><mergeCell ref="A1:B2"/>… */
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

            XlsxReadImages(s, &z, sheetName);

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
    "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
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

static const char *STYLES_X =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
    "<fonts count=\"1\"><font><sz val=\"11\"/><name val=\"宋体\"/></font></fonts>"
    "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills>"
    "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
    "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
    "<cellXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/></cellXfs>"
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

static void BuildSheet(const QRef *s, SX *x, int hasDrawing)
{
    SXs(x, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n");
    SXs(x, "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\""
            " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">");
    char c1[8], c2[8];
    ColName(0, c1);
    ColName(s->cols - 1, c2);
    SXf(x, "<dimension ref=\"%s1:%s%d\"/>", c1, c2, s->rows);
    SXs(x, "<sheetViews><sheetView workbookViewId=\"0\" tabSelected=\"1\">"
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
            char ref[40], cn[8];
            ColName(c, cn);
            snprintf(ref, sizeof(ref), "%s%d", cn, r + 1);
            if (t[0] == L'=')
            {
                /* 3.0：公式写成真公式 <f>，缓存结果放 <v>，打开就是能算的活公式 */
                int kind = 0;
                double v = QRefCellResult(s, r, c, &kind);
                if (kind == 0)
                {
                    SXf(x, "<c r=\"%s\"><f>", ref);
                    SXwEscX(x, t + 1, -1);
                    SXf(x, "</f><v>%.15g</v></c>", v);
                    continue;
                }
                if (kind == 2)
                {
                    SXf(x, "<c r=\"%s\" t=\"b\"><f>", ref);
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
                    SXf(x, "<c r=\"%s\"><v>%.15g</v></c>", ref, dv);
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

/* 生成 xl/drawings/drawing1.xml 与 rels，并把 media 塞进包里；返回放了几张图 */
static int BuildDrawing(OOZip *z, const QRef *s)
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
                snprintf(media, sizeof(media), "qimg%d.%s", idx, BytesExt(x->img, x->imgLen));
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

    OOZipSet(z, "xl/drawings/drawing1.xml", d.p, d.n);
    OOZipSet(z, "xl/drawings/_rels/drawing1.xml.rels", rel.p, rel.n);
    SXFree(&d);
    SXFree(&rel);

    CTXAddOverride(z, "/xl/drawings/drawing1.xml",
                   "application/vnd.openxmlformats-officedocument.drawing+xml");
    RelsUpsert(z, "xl/worksheets/_rels/sheet1.xml.rels", "rId100",
               "http://schemas.openxmlformats.org/officeDocument/2006/relationships/drawing",
               "../drawings/drawing1.xml");
    return nimg;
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

    SX sheet;
    SXInit(&sheet);
    int nimg = 0;
    for (int r = 0; r < s->rows; r++)
        for (int c = 0; c < s->cols; c++)
        {
            const QRefCellT *x = &s->c[(size_t)r * s->cols + c];
            if (x->img && x->imgLen > 0) nimg++;
        }
    BuildSheet(s, &sheet, nimg > 0);
    OOZipSet(&z, "xl/worksheets/sheet1.xml", sheet.p, sheet.n);
    SXFree(&sheet);

    if (nimg > 0) BuildDrawing(&z, s);

    if (OOZipFind(&z, "xl/workbook.xml") < 0)
        OOZipSet(&z, "xl/workbook.xml", WB_XML, (int)strlen(WB_XML));
    if (OOZipFind(&z, "xl/_rels/workbook.xml.rels") < 0)
        OOZipSet(&z, "xl/_rels/workbook.xml.rels", WB_RELS, (int)strlen(WB_RELS));
    if (OOZipFind(&z, "xl/styles.xml") < 0)
        OOZipSet(&z, "xl/styles.xml", STYLES_X, (int)strlen(STYLES_X));
    if (OOZipFind(&z, "[Content_Types].xml") < 0)
        OOZipSet(&z, "[Content_Types].xml", CT_XLSX, (int)strlen(CT_XLSX));
    if (OOZipFind(&z, "_rels/.rels") < 0)
        OOZipSet(&z, "_rels/.rels", RELS_ROOT_X, (int)strlen(RELS_ROOT_X));

    int ok = OOZipWrite(&z, path);
    for (int i = baseN; i < z.n; i++) { free(z.e[i].name); free(z.e[i].data); }
    free(z.e);
    return ok;
}

