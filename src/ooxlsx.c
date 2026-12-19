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

int OOXlsxImport(QRef *s, const char *path)
{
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
            char ref[32], type[16];
            AttrS(c, "r=", ref, sizeof(ref));
            AttrS(c, "t=", type, sizeof(type));
            int ci = ColOfRef(ref);
            if (ci < 0 || ci >= s->cols) continue;

            const char *cellEnd = strstr(c, "</c>");
            if (!cellEnd) cellEnd = rowEnd;

            char text[2048];
            text[0] = 0;

            if (strcmp(type, "s") == 0)
            {
                const char *v = strstr(c, "<v>");
                if (v && v < cellEnd)
                {
                    int idx = atoi(v + 3);
                    if (idx >= 0 && idx < nshared) snprintf(text, sizeof(text), "%s", shared[idx]);
                }
            }
            else if (strcmp(type, "inlineStr") == 0)
            {
                const char *t = strstr(c, "<t");
                if (t && t < cellEnd)
                {
                    const char *gt = strchr(t, '>');
                    if (gt && gt < cellEnd)
                    {
                        const char *te = strstr(gt + 1, "</t>");
                        if (te && te <= cellEnd) TextBetween(gt + 1, te, text, sizeof(text));
                    }
                }
            }
            else if (strcmp(type, "str") == 0)
            {
                const char *v = strstr(c, "<v>");
                if (v && v < cellEnd)
                {
                    const char *ve = strstr(v + 3, "</v>");
                    if (ve) TextBetween(v + 3, ve, text, sizeof(text));
                }
            }
            else
            {
                const char *v = strstr(c, "<v>");
                if (v && v < cellEnd)
                {
                    const char *ve = strstr(v + 3, "</v>");
                    if (ve) TextBetween(v + 3, ve, text, sizeof(text));
                }
            }

            if (text[0])
            {
                /* 单元格内换行在 QRef 里用 \n 表示 */
                for (char *q = text; *q; q++)
                    if (*q == '\n') *q = '\n';
                U8ToW(text, wbuf, 1024);
                QRefSetCell(s, r - 1, ci, wbuf);
            }
        }
    }

    for (int i = 0; i < nshared; i++) free(shared[i]);
    free(shared);
    OOZipFree(&z);
    return 1;
}

/* ---------------- 写 ---------------- */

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

static void BuildSheet(const QRef *s, SX *x)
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
            SXf(x, "<c r=\"%s\" t=\"inlineStr\"><is><t xml:space=\"preserve\">", ref);
            SXwEscX(x, t, -1);
            SXs(x, "</t></is></c>");
        }
        SXs(x, "</row>");
    }
    SXs(x, "</sheetData></worksheet>");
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
    BuildSheet(s, &sheet);
    OOZipSet(&z, "xl/worksheets/sheet1.xml", sheet.p, sheet.n);
    SXFree(&sheet);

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
