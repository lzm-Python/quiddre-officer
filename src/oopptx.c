/*
 * oopptx.c - PPTX ↔ QSl 双向
 *
 *   读：presentation.xml 拿页序，逐页 slideN.xml 里取文本框（位置/字号/加粗/对齐/文字）
 *       与图片框（blip r:embed → rels → media）。
 *   写：整包生成最小合法 pptx（母版 + 空白版式 + 主题 + 每页一个 slide）；
 *       base 非空时保留原包的母版/主题，只替换 slides 与 presentation.xml。
 *   不支持：动画、切换、SmartArt、图表、表格、占位符继承样式。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "ooxml.h"

#define EMU2PX(e) ((e) / 9525)
#define PX2EMU(p) ((p) * 9525)

/* ---------------- 小工具 ---------------- */

static const char *MemFind(const char *h, int hn, const char *n, int nn);

static int IsBoundary(char c)
{
    return c == ' ' || c == 9 || c == 10 || c == 13 || c == '>' || c == '<' || c == 0;
}

static int AttrI(const char *tag, const char *name, int *out)
{
    size_t nl = strlen(name);
    if (nl && name[nl - 1] == '=') nl--;
    const char *p = tag;
    while ((p = strstr(p, name)) != NULL)
    {
        if (p[nl] == '=' && (p == tag || IsBoundary(p[-1])))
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

static const char *AttrS(const char *tag, const char *name, char *buf, int cap)
{
    size_t nl = strlen(name);
    if (nl && name[nl - 1] == '=') nl--;
    const char *p = tag;
    buf[0] = 0;
    while ((p = strstr(p, name)) != NULL)
    {
        if (p[nl] == '=' && (p == tag || IsBoundary(p[-1])))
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

static void U8ToW(const char *s, wchar_t *out, int cap)
{
    int oi = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && oi < cap - 2)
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
            if (oi < cap - 3) { out[oi++] = (wchar_t)(0xD800 + (cp >> 10)); out[oi++] = (wchar_t)(0xDC00 + (cp & 0x3FF)); }
        }
        else out[oi++] = (wchar_t)cp;
#else
        out[oi++] = (wchar_t)cp;
#endif
    }
    out[oi] = 0;
}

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
        }
        out[oi++] = *p;
    }
    out[oi] = 0;
}

/* 在 rels 里按 Id 找 Target（相对 ppt/ 目录） */
static void RelTarget(const char *rels, const char *id, char *out, int cap)
{
    out[0] = 0;
    if (!rels) return;
    const char *p = rels;
    while ((p = strstr(p, "<Relationship ")) != NULL)
    {
        const char *e = strchr(p, '>');
        if (!e) break;
        char buf[256];
        int n = (int)(e - p);
        if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
        memcpy(buf, p, (size_t)n);
        buf[n] = 0;
        char rid[64];
        AttrS(buf, "Id=", rid, sizeof(rid));
        if (strcmp(rid, id) == 0)
        {
            AttrS(buf, "Target=", out, cap);
            return;
        }
        p = e + 1;
    }
}

/* ---------------- 读 ---------------- */

static void ClearDeck(QSl *d)
{
    QSlInit(d);
    while (d->np > 1) QSlDelPage(d, d->np - 1);
    QSlPage *pg = &d->p[0];
    for (int i = 0; i < pg->nb; i++)
    {
        free(pg->b[i].t);
        free(pg->b[i].img);
        pg->b[i].t = NULL;
        pg->b[i].img = NULL;
    }
    pg->nb = 0;
    d->cb = 0;
    d->care = 0;
}

/* 每页导入时的原有框数：增量插入只补超出这个数的框，避免重复 */
static int g_pptx_orig[QSL_MAXPAGE];

int OOPptxImport(QSl *d, const char *path)
{
    OOZip z;
    if (!OOZipRead(&z, path)) return 0;

    int pn = 0;
    const char *pres = OOZipText(&z, "ppt/presentation.xml", &pn);
    if (!pres) { OOZipFree(&z); return 0; }
    int rn = 0;
    const char *presRels = OOZipText(&z, "ppt/_rels/presentation.xml.rels", &rn);

    ClearDeck(d);
    for (int i = 0; i < QSL_MAXPAGE; i++) g_pptx_orig[i] = 0;

    /* 页序：presentation.xml 里 sldIdLst 的 r:id 顺序 */
    const char *lst = strstr(pres, "<p:sldIdLst>");
    const char *lstEnd = lst ? strstr(lst, "</p:sldIdLst>") : NULL;

    int page = 0;
    if (lst && lstEnd)
    {
        const char *p = lst;
        while ((p = strstr(p, "<p:sldId ")) != NULL && p < lstEnd)
        {
            char rid[64];
            AttrS(p, "r:id=", rid, sizeof(rid));
            char tgt[256];
            RelTarget(presRels, rid, tgt, sizeof(tgt));
            if (tgt[0])
            {
                char full[512];
                if (tgt[0] == '/') snprintf(full, sizeof(full), "%s", tgt + 1);
                else snprintf(full, sizeof(full), "ppt/%s", tgt);

                int sn = 0;
                const char *sx = OOZipText(&z, full, &sn);
                if (sx)
                {
                    /* slide 自己的 rels：media 引用 */
                    char relPath[600];
                    const char *slash = strrchr(full, '/');
                    if (slash)
                    {
                        int dirlen = (int)(slash - full);
                        snprintf(relPath, sizeof(relPath), "%.*s/_rels/%s.rels",
                                 dirlen, full, slash + 1);
                    }
                    else snprintf(relPath, sizeof(relPath), "ppt/_rels/%s.rels", full);
                    int rrn = 0;
                    const char *srels = OOZipText(&z, relPath, &rrn);

                    if (page == 0) { /* 第 0 页已经存在 */ }
                    else QSlAddPage(d, page - 1);
                    QSlPage *pg = &d->p[page];

                    /* 新页自带默认框（QSlInit / QSlAddPage 拷贝而来），先清空再按 XML 重建 */
                    for (int i = 0; i < pg->nb; i++)
                    {
                        free(pg->b[i].t);
                        pg->b[i].t = NULL;
                        pg->b[i].cap = 0;
                        pg->b[i].len = 0;
                        if (pg->b[i].img) { free(pg->b[i].img); pg->b[i].img = NULL; }
                        pg->b[i].imgLen = 0;
                    }
                    pg->nb = 0;

                    /* 文本框 */
                    const char *sp = sx;
                    while ((sp = strstr(sp, "<p:sp>")) != NULL)
                    {
                        const char *spe = strstr(sp, "</p:sp>");
                        if (!spe) break;

                        int x = 0, y = 0, cx = 0, cy = 0;
                        const char *xfrm = strstr(sp, "<a:xfrm");
                        if (xfrm && xfrm < spe)
                        {
                            int v = 0;
                            if (AttrI(xfrm, "<a:off x=", &v)) x = EMU2PX(v);
                            if (AttrI(xfrm, "y=", &v)) y = EMU2PX(v);
                            if (AttrI(xfrm, "<a:ext cx=", &v)) cx = EMU2PX(v);
                            if (AttrI(xfrm, "cy=", &v)) cy = EMU2PX(v);
                        }

                        int pt = 18, bold = 0, align = 0;
                        const char *rpr = strstr(sp, "<a:rPr");
                        if (rpr && rpr < spe)
                        {
                            int v = 0;
                            if (AttrI(rpr, "sz=", &v) && v > 0) pt = v / 100;
                            if (AttrI(rpr, "b=", &v)) bold = v;
                        }
                        const char *ppr = strstr(sp, "<a:pPr");
                        if (ppr && ppr < spe)
                        {
                            char al[16];
                            AttrS(ppr, "algn=", al, sizeof(al));
                            if (strcmp(al, "ctr") == 0) align = 1;
                            else if (strcmp(al, "r") == 0) align = 2;
                        }

                        /* 文字：所有 a:t 拼起来，段落之间换行 */
                        char text[4096];
                        int ti = 0;
                        text[0] = 0;
                        const char *tp = sp;
                        const char *lastP = sp;
                        while ((tp = strstr(tp, "<a:t>")) != NULL && tp < spe)
                        {
                            const char *te = strstr(tp + 5, "</a:t>");
                            if (!te || te > spe) break;
                            /* 中间跨过 </a:p> 就补一个换行 */
                            const char *pend = strstr(lastP, "</a:p>");
                            if (pend && pend < tp && ti > 0 && ti < (int)sizeof(text) - 2)
                            {
                                text[ti++] = '\n';
                                text[ti] = 0;
                            }
                            char tmp[1024];
                            TextBetween(tp + 5, te, tmp, sizeof(tmp));
                            int tl = (int)strlen(tmp);
                            if (ti + tl < (int)sizeof(text) - 1) { memcpy(text + ti, tmp, (size_t)tl); ti += tl; text[ti] = 0; }
                            tp = te + 6;
                            lastP = tp;
                        }

                        if (pg->nb < QSL_MAXBOX)
                        {
                            int bi = QSlAddBox(d, page);
                            if (bi >= 0)
                            {
                                QSlBox *b = &d->p[page].b[bi];
                                b->x = x; b->y = y;
                                b->w = cx > 0 ? cx : 400;
                                b->h = cy > 0 ? cy : 80;
                                b->pt = pt > 0 ? pt : 18;
                                b->bold = bold;
                                b->align = align;
                                wchar_t wbuf[2048];
                                U8ToW(text, wbuf, 1024);
                                QSlSetText(d, page, bi, wbuf);

                                /* 形状认回来：不是文本框、也不是占位符的 sp，按 prstGeom 定形状并取色 */
                                int spl = (int)(spe + 7 - sp);
                                if (!MemFind(sp, spl, "txBox=\"1\"", 9) &&
                                    !MemFind(sp, spl, "<p:ph", 5))
                                {
                                    const char *g = MemFind(sp, spl, "<a:prstGeom", 11);
                                    if (g)
                                    {
                                        char pr[32];
                                        pr[0] = 0;
                                        AttrS(g, "prst=", pr, sizeof(pr));
                                        int tk = 0;
                                        if (strcmp(pr, "rect") == 0) tk = 2;
                                        else if (strcmp(pr, "roundRect") == 0) tk = 3;
                                        else if (strcmp(pr, "ellipse") == 0) tk = 4;
                                        else if (strcmp(pr, "rightArrow") == 0) tk = 5;
                                        else if (strcmp(pr, "line") == 0) tk = 6;
                                        if (tk)
                                        {
                                            b->kind = tk;
                                            char v[16];
                                            const char *sf = MemFind(sp, spl, "<a:solidFill>", 13);
                                            const char *c = sf ? MemFind(sf, spl - (int)(sf - sp), "<a:srgbClr", 10) : NULL;
                                            if (c)
                                            {
                                                v[0] = 0;
                                                AttrS(c, "val=", v, sizeof(v));
                                                if (v[0]) b->fill = (unsigned int)strtoul(v, NULL, 16) & 0xFFFFFF;
                                            }
                                            const char *l2 = MemFind(sp, spl, "<a:ln", 5);
                                            c = l2 ? MemFind(l2, spl - (int)(l2 - sp), "<a:srgbClr", 10) : NULL;
                                            if (c)
                                            {
                                                v[0] = 0;
                                                AttrS(c, "val=", v, sizeof(v));
                                                if (v[0]) b->ln = (unsigned int)strtoul(v, NULL, 16) & 0xFFFFFF;
                                            }
                                        }
                                    }
                                }
                                /* 原 sp 留着：文字没改就整段贴回，字体/字号/颜色/项目符号都不丢 */
                                if (spe > sp)
                                    QSlSetBoxRaw(d, page, bi, sp, (int)(spe + 7 - sp));
                            }
                        }
                        sp = spe + 7;
                    }

                    /* 图片框 */
                    const char *pc = sx;
                    while ((pc = strstr(pc, "<p:pic>")) != NULL)
                    {
                        const char *pce = strstr(pc, "</p:pic>");
                        if (!pce) break;

                        int x = 0, y = 0, cx = 0, cy = 0;
                        const char *xfrm = strstr(pc, "<a:xfrm");
                        if (xfrm && xfrm < pce)
                        {
                            int v = 0;
                            if (AttrI(xfrm, "<a:off x=", &v)) x = EMU2PX(v);
                            if (AttrI(xfrm, "y=", &v)) y = EMU2PX(v);
                            if (AttrI(xfrm, "<a:ext cx=", &v)) cx = EMU2PX(v);
                            if (AttrI(xfrm, "cy=", &v)) cy = EMU2PX(v);
                        }
                        char rid[64];
                        const char *blip = strstr(pc, "<a:blip");
                        if (blip && blip < pce) AttrS(blip, "r:embed=", rid, sizeof(rid));
                        else rid[0] = 0;

                        if (rid[0] && srels)
                        {
                            char tgt[256];
                            RelTarget(srels, rid, tgt, sizeof(tgt));
                            if (tgt[0])
                            {
                                char mfull[512];
                                if (tgt[0] == '/') snprintf(mfull, sizeof(mfull), "%s", tgt + 1);
                                else snprintf(mfull, sizeof(mfull), "ppt/%s", tgt);
                                int mn = 0;
                                unsigned char *mb = OOZipGet(&z, mfull, &mn);
                                if (mb && pg->nb < QSL_MAXBOX)
                                {
                                    QSlAddImageBox(d, page, mb, mn,
                                                   x, y,
                                                   cx > 0 ? cx : 320,
                                                   cy > 0 ? cy : 180);
                                }
                                free(mb);
                            }
                        }
                        pc = pce + 8;
                    }

                    /* 图表 / SmartArt / 组合形状 / 表格：原文整段留着，不参与编辑也不丢 */
                    const char *gfx = sx;
                    while ((gfx = strstr(gfx, "<p:graphicFrame>")) != NULL)
                    {
                        const char *ge = strstr(gfx, "</p:graphicFrame>");
                        if (!ge) break;
                        QSlAddExtra(d, page, gfx, (int)(ge + 17 - gfx));
                        gfx = ge + 17;
                    }
                    const char *gsp = sx;
                    while ((gsp = strstr(gsp, "<p:grpSp>")) != NULL)
                    {
                        const char *gse = strstr(gsp, "</p:grpSp>");
                        if (!gse) break;
                        QSlAddExtra(d, page, gsp, (int)(gse + 9 - gsp));
                        gsp = gse + 9;
                    }

                    if (page < QSL_MAXPAGE) g_pptx_orig[page] = d->p[page].nb;
                    page++;
                }
            }
            p += 9;
        }
    }

    /* 一页都没有：留一页空的 */
    if (page == 0) { /* ClearDeck 已给一页 */ }

    d->cur = 0;
    d->cb = 0;
    d->care = 0;
    d->dirty = 0;
    OOZipFree(&z);
    return 1;
}

/* ---------------- 写 ---------------- */

static const char *RELS_ROOT_P =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"ppt/presentation.xml\"/>"
    "</Relationships>";

static const char *THEME1 =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" name=\"Quiddre\">"
    "<a:themeElements>"
    "<a:clrScheme name=\"Quiddre\">"
    "<a:dk1><a:srgbClr val=\"000000\"/></a:dk1>"
    "<a:lt1><a:srgbClr val=\"FFFFFF\"/></a:lt1>"
    "<a:dk2><a:srgbClr val=\"1B222C\"/></a:dk2>"
    "<a:lt2><a:srgbClr val=\"F4F1EA\"/></a:lt2>"
    "<a:accent1><a:srgbClr val=\"1E3A6B\"/></a:accent1>"
    "<a:accent2><a:srgbClr val=\"C0504D\"/></a:accent2>"
    "<a:accent3><a:srgbClr val=\"9BBB59\"/></a:accent3>"
    "<a:accent4><a:srgbClr val=\"8064A2\"/></a:accent4>"
    "<a:accent5><a:srgbClr val=\"4BACC6\"/></a:accent5>"
    "<a:accent6><a:srgbClr val=\"F79646\"/></a:accent6>"
    "<a:hlink><a:srgbClr val=\"0000FF\"/></a:hlink>"
    "<a:folHlink><a:srgbClr val=\"800080\"/></a:folHlink>"
    "</a:clrScheme>"
    "<a:fontScheme name=\"Quiddre\">"
    "<a:majorFont><a:latin typeface=\"Calibri\"/><a:ea typeface=\"黑体\"/><a:cs typeface=\"\"/></a:majorFont>"
    "<a:minorFont><a:latin typeface=\"Calibri\"/><a:ea typeface=\"宋体\"/><a:cs typeface=\"\"/></a:minorFont>"
    "</a:fontScheme>"
    "<a:fmtScheme name=\"Quiddre\">"
    "<a:fillStyleLst>"
    "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
    "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
    "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
    "</a:fillStyleLst>"
    "<a:lnStyleLst>"
    "<a:ln w=\"6350\" cap=\"flat\" cmpd=\"sng\" algn=\"ctr\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:prstDash val=\"solid\"/></a:ln>"
    "<a:ln w=\"12700\" cap=\"flat\" cmpd=\"sng\" algn=\"ctr\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:prstDash val=\"solid\"/></a:ln>"
    "<a:ln w=\"19050\" cap=\"flat\" cmpd=\"sng\" algn=\"ctr\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:prstDash val=\"solid\"/></a:ln>"
    "</a:lnStyleLst>"
    "<a:effectStyleLst>"
    "<a:effectStyle><a:effectLst/></a:effectStyle>"
    "<a:effectStyle><a:effectLst/></a:effectStyle>"
    "<a:effectStyle><a:effectLst/></a:effectStyle>"
    "</a:effectStyleLst>"
    "<a:bgFillStyleLst>"
    "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
    "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
    "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
    "</a:bgFillStyleLst>"
    "</a:fmtScheme>"
    "</a:themeElements><a:objectDefaults/><a:extraClrSchemeLst/></a:theme>";

static const char *MASTER1 =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<p:sldMaster xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
    " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\""
    " xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\">"
    "<p:cSld><p:bg><p:bgRef idx=\"1001\"><a:schemeClr val=\"bg1\"/></p:bgRef></p:bg>"
    "<p:spTree>"
    "<p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr>"
    "<p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>"
    "</p:spTree></p:cSld>"
    "<p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" accent2=\"accent2\""
    " accent3=\"accent3\" accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/>"
    "<p:sldLayoutIdLst><p:sldLayoutId id=\"2147483649\" r:id=\"rId1\"/></p:sldLayoutIdLst>"
    "</p:sldMaster>";

static const char *MASTER1_RELS =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideLayout\" Target=\"../slideLayouts/slideLayout1.xml\"/>"
    "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/theme\" Target=\"../theme/theme1.xml\"/>"
    "</Relationships>";

static const char *LAYOUT1 =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<p:sldLayout xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
    " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\""
    " xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" type=\"blank\" preserve=\"1\">"
    "<p:cSld name=\"空白\"><p:spTree>"
    "<p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr>"
    "<p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>"
    "</p:spTree></p:cSld>"
    "<p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>";

static const char *LAYOUT1_RELS =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideMaster\" Target=\"../slideMasters/slideMaster1.xml\"/>"
    "</Relationships>";

static void BuildSlide(const QSl *d, int page, SX *x, int *mediaCount, SX *slideRels, int *ridNext)
{
    const QSlPage *pg = &d->p[page];
    SXs(x, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n");
    SXs(x, "<p:sld xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
            " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\""
            " xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\">"
            "<p:cSld><p:spTree>"
            "<p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr>"
            "<p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>");

    int id = 2;
    for (int i = 0; i < pg->nb; i++)
    {
        const QSlBox *b = &pg->b[i];
        /* 占位符：文字没动过就把原 sp 原样贴回（字号/字体/颜色/项目符号都保住）。
           形状只要设过色就不贴原文，改按 prstGeom + 框上的色重写，否则改色白改 */
        if (b->raw && b->rawLen > 0 && b->rawHash == QSlTextHash(b->t) &&
            !(b->kind >= 2 && b->kind <= 6 && (b->fill || b->ln)))
        {
            SXs(x, b->raw);
            continue;
        }
        if (b->kind == 1 && b->imgLen > 0)
        {
            int kind = OOImgExt(b->img, b->imgLen);
            const char *suf = OOImgSuffix(kind);
            (*mediaCount)++;
            char fname[64], tgt[64];
            snprintf(fname, sizeof(fname), "ppt/media/image%d.%s", *mediaCount, suf);
            snprintf(tgt, sizeof(tgt), "media/image%d.%s", *mediaCount, suf);
            int rid = (*ridNext)++;
            SXf(slideRels,
                "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" Target=\"%s\"/>",
                rid, tgt);

            SXf(x, "<p:pic><p:nvPicPr><p:cNvPr id=\"%d\" name=\"图片 %d\"/><p:cNvPicPr>"
                   "<a:picLocks noChangeAspect=\"1\"/></p:cNvPicPr><p:nvPr/></p:nvPicPr>"
                   "<p:blipFill><a:blip r:embed=\"rId%d\"/><a:stretch><a:fillRect/></a:stretch></p:blipFill>"
                   "<p:spPr><a:xfrm><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm>"
                   "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr></p:pic>",
                id++, *mediaCount, rid,
                PX2EMU(b->x), PX2EMU(b->y), PX2EMU(b->w), PX2EMU(b->h));
            continue;
        }

        int pt100 = (b->pt > 0 ? b->pt : 18) * 100;
        if (b->kind >= 2 && b->kind <= 6)
        {
            /* 基本形状：写 prstGeom，颜色用框上存的那个色 */
            const char *prst = "rect";
            if (b->kind == 3) prst = "roundRect";
            else if (b->kind == 4) prst = "ellipse";
            else if (b->kind == 5) prst = "rightArrow";
            else if (b->kind == 6) prst = "line";
            char fc[8], lc[8];
            snprintf(fc, sizeof(fc), "%06X", (unsigned)(b->fill ? (b->fill & 0xFFFFFF) : 0x4A90D9));
            snprintf(lc, sizeof(lc), "%06X", (unsigned)(b->ln ? (b->ln & 0xFFFFFF) : 0x1F5C99));
            SXf(x, "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"形状 %d\"/><p:cNvSpPr/><p:nvPr/></p:nvSpPr>"
                   "<p:spPr><a:xfrm><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm>"
                   "<a:prstGeom prst=\"%s\"><a:avLst/></a:prstGeom>"
                   "<a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill>"
                   "<a:ln w=\"19050\"><a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill></a:ln>"
                   "</p:spPr>"
                   "<p:txBody><a:bodyPr wrap=\"square\" lIns=\"45720\" tIns=\"27432\" rIns=\"45720\" bIns=\"27432\""
                   " anchor=\"ctr\"><a:normAutofit/></a:bodyPr><a:lstStyle/>",
                id++, i + 1,
                PX2EMU(b->x), PX2EMU(b->y), PX2EMU(b->w), PX2EMU(b->h),
                prst, fc, lc);
        }
        else
        SXf(x, "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"文本框 %d\"/><p:cNvSpPr txBox=\"1\"/><p:nvPr/></p:nvSpPr>"
               "<p:spPr><a:xfrm><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm>"
               "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom><a:noFill/></p:spPr>"
               "<p:txBody><a:bodyPr wrap=\"square\" lIns=\"45720\" tIns=\"27432\" rIns=\"45720\" bIns=\"27432\"><a:normAutofit/></a:bodyPr><a:lstStyle/>",
            id++, i + 1,
            PX2EMU(b->x), PX2EMU(b->y), PX2EMU(b->w), PX2EMU(b->h));

        /* 按 \n 分段 */
        const wchar_t *t = b->t ? b->t : L"";
        const wchar_t *seg = t;
        for (;;)
        {
            const wchar_t *nl = wcschr(seg, L'\n');
            int len = nl ? (int)(nl - seg) : (int)wcslen(seg);
            SXs(x, "<a:p>");
            SXf(x, "<a:pPr algn=\"%s\"/>",
                b->align == 1 ? "ctr" : (b->align == 2 ? "r" : "l"));
            if (len > 0)
            {
                SXf(x, "<a:r><a:rPr lang=\"zh-CN\" altLang=\"en-US\" sz=\"%d\"%s dirty=\"0\"/>",
                    pt100, b->bold ? " b=\"1\"" : "");
                SXs(x, "<a:t>");
                SXwEscX(x, seg, len);
                SXs(x, "</a:t></a:r>");
            }
            SXf(x, "<a:endParaRPr lang=\"zh-CN\" altLang=\"en-US\" sz=\"%d\"%s dirty=\"0\"/>",
                pt100, b->bold ? " b=\"1\"" : "");
            SXs(x, "</a:p>");
            if (!nl) break;
            seg = nl + 1;
        }
        SXs(x, "</p:txBody></p:sp>");
    }

    /* 原样保留的片段：图表 / SmartArt / 组合 */
    for (int k = 0; k < pg->nex; k++)
        if (pg->ex[k].xml && pg->ex[k].len > 0) SXs(x, pg->ex[k].xml);

    SXs(x, "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sld>");
}

/* 图片字节表：BuildSlide 里按顺序登记，最后统一写 media */
typedef struct { char name[64]; const unsigned char *data; int len; } PMedia;

/* 因为 BuildSlide 里只写 rel 关系，图片字节在这里按同样顺序再走一遍塞进 zip */
static void PutMedia(const QSl *d, OOZip *z)
{
    int n = 0;
    for (int p = 0; p < d->np; p++)
        for (int i = 0; i < d->p[p].nb; i++)
        {
            const QSlBox *b = &d->p[p].b[i];
            if (!(b->kind == 1 && b->imgLen > 0)) continue;
            int kind = OOImgExt(b->img, b->imgLen);
            char fname[64];
            snprintf(fname, sizeof(fname), "ppt/media/image%d.%s", ++n, OOImgSuffix(kind));
            OOZipSet(z, fname, b->img, b->imgLen);
        }
}

int OOPptxExport(const QSl *d, const char *path, const OOZip *base)
{
    OOZip z;
    int baseN = 0;
    memset(&z, 0, sizeof(z));
    if (base && base->ok)
    {
        z.e = (OOEnt *)calloc((size_t)(base->n + 64), sizeof(OOEnt));
        if (!z.e) return 0;
        memcpy(z.e, base->e, sizeof(OOEnt) * (size_t)base->n);
        z.n = base->n;
        z.cap = base->n + 64;
        z.ok = 1;
        z.own = 0;
        baseN = base->n;
    }

    /* 旧 slides 与 media 不带 */
    for (int i = 0; i < z.n; i++)
    {
        if (!z.e[i].name) continue;
        if (strncmp(z.e[i].name, "ppt/slides/slide", 16) == 0) z.e[i].keep = 0;
        if (strncmp(z.e[i].name, "ppt/media/", 10) == 0) z.e[i].keep = 0;
    }

    SX pres, presRels;
    SXInit(&pres);
    SXInit(&presRels);
    SXs(&pres, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
               "<p:presentation xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
               " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\""
               " xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" saveSubsetFonts=\"1\">");
    if (OOZipFind(&z, "ppt/slideMasters/slideMaster1.xml") < 0)
    {
        SXs(&pres, "<p:sldMasterIdLst><p:sldMasterId id=\"2147483648\" r:id=\"rId1\"/></p:sldMasterIdLst>");
        SXf(&presRels, "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideMaster\" Target=\"slideMasters/slideMaster1.xml\"/>");
        SXf(&presRels, "<Relationship Id=\"rId900\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/theme\" Target=\"theme/theme1.xml\"/>");
        OOZipSet(&z, "ppt/slideMasters/slideMaster1.xml", MASTER1, (int)strlen(MASTER1));
        OOZipSet(&z, "ppt/slideMasters/_rels/slideMaster1.xml.rels", MASTER1_RELS, (int)strlen(MASTER1_RELS));
        OOZipSet(&z, "ppt/slideLayouts/slideLayout1.xml", LAYOUT1, (int)strlen(LAYOUT1));
        OOZipSet(&z, "ppt/slideLayouts/_rels/slideLayout1.xml.rels", LAYOUT1_RELS, (int)strlen(LAYOUT1_RELS));
        OOZipSet(&z, "ppt/theme/theme1.xml", THEME1, (int)strlen(THEME1));
    }

    SXs(&pres, "<p:sldIdLst>");
    int mediaCount = 0;
    for (int page = 0; page < d->np; page++)
    {
        SX slide, srels;
        SXInit(&slide);
        SXInit(&srels);
        SXs(&srels, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
                    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");

        /* 版式目标优先跟原包：原 slide 用的是 slideLayout3 就还指 slideLayout3，
           找不到对齐的才退回自建的 slideLayout1 */
        char layTgt[320];
        snprintf(layTgt, sizeof(layTgt), "../slideLayouts/slideLayout1.xml");
        {
            char oldRp[96];
            snprintf(oldRp, sizeof(oldRp), "ppt/slides/_rels/slide%d.xml.rels", page + 1);
            int orn2 = 0;
            const char *oldr2 = OOZipText(&z, oldRp, &orn2);
            if (oldr2 && orn2 > 0)
            {
                const char *rp2 = oldr2;
                while ((rp2 = strstr(rp2, "<Relationship ")) != NULL)
                {
                    const char *re2 = strstr(rp2, "/>");
                    if (!re2) break;
                    char body2[900];
                    int bl2 = (int)(re2 - rp2);
                    if (bl2 > 0 && bl2 < (int)sizeof(body2))
                    {
                        memcpy(body2, rp2, (size_t)bl2);
                        body2[bl2] = 0;
                        char typ2[400];
                        typ2[0] = 0;
                        AttrS(body2, "Type=", typ2, sizeof(typ2));
                        const char *t3 = strrchr(typ2, '/');
                        if (t3 && strcmp(t3 + 1, "slideLayout") == 0)
                        {
                            char tg2[320];
                            tg2[0] = 0;
                            AttrS(body2, "Target=", tg2, sizeof(tg2));
                            if (tg2[0]) snprintf(layTgt, sizeof(layTgt), "%s", tg2);
                            break;
                        }
                    }
                    rp2 = re2 + 2;
                }
            }
        }
        SXf(&srels, "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideLayout\" Target=\"%s\"/>", layTgt);

        /* 原有 slide rels 里除版式/图片之外的关系（图表、超链接、媒体…）要留着，
           否则原样贴回的 graphicFrame 会指向不存在的 rId */
        char oldRelPath[96];
        snprintf(oldRelPath, sizeof(oldRelPath), "ppt/slides/_rels/slide%d.xml.rels", page + 1);
        int orn = 0;
        const char *oldr = OOZipText(&z, oldRelPath, &orn);
        if (oldr && orn > 0)
        {
            const char *rp = oldr;
            while ((rp = strstr(rp, "<Relationship ")) != NULL)
            {
                const char *re = strstr(rp, "/>");
                if (!re) break;
                char body[900];
                int bl = (int)(re - rp);
                if (bl > 0 && bl < (int)sizeof(body))
                {
                    memcpy(body, rp, (size_t)bl);
                    body[bl] = 0;
                    char typ[400];
                    typ[0] = 0;
                    AttrS(body, "Type=", typ, sizeof(typ));
                    const char *tail = strrchr(typ, '/');
                    const char *t2 = tail ? tail + 1 : typ;
                    if (strcmp(t2, "slideLayout") != 0 && strcmp(t2, "image") != 0)
                    {
                        char one[2] = { 0, 0 };
                        for (const char *q = rp; q <= re + 1; q++) { one[0] = *q; SXs(&srels, one); }
                    }
                }
                rp = re + 2;
            }
        }
        int ridNext = 100;
        BuildSlide(d, page, &slide, &mediaCount, &srels, &ridNext);
        SXs(&srels, "</Relationships>");

        char nm[64], rnm[80];
        snprintf(nm, sizeof(nm), "ppt/slides/slide%d.xml", page + 1);
        snprintf(rnm, sizeof(rnm), "ppt/slides/_rels/slide%d.xml.rels", page + 1);
        OOZipSet(&z, nm, slide.p, slide.n);
        OOZipSet(&z, rnm, srels.p, srels.n);
        SXFree(&slide);
        SXFree(&srels);

        SXf(&pres, "<p:sldId id=\"%d\" r:id=\"rId%d\"/>", 256 + page, 100 + page);
        SXf(&presRels, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide\" Target=\"slides/slide%d.xml\"/>",
            100 + page, page + 1);
    }
    SXs(&pres, "</p:sldIdLst>");
    SXf(&pres, "<p:sldSz cx=\"%d\" cy=\"%d\"/>", PX2EMU(d->w > 0 ? d->w : 960), PX2EMU(d->h > 0 ? d->h : 540));
    SXs(&pres, "<p:notesSz cx=\"6858000\" cy=\"9144000\"/></p:presentation>");

    /* 页数和原包一样时，presentation.xml 与它的 rels 原样沿用：
       母版、版式、主题、备注、自定义放映这些关系全在原处，不用重建 */
    int keptPres = 0;
    if (base && base->ok)
    {
        int bn = 0, rn2 = 0;
        const char *bp = OOZipText(&z, "ppt/presentation.xml", &bn);
        const char *br = OOZipText(&z, "ppt/_rels/presentation.xml.rels", &rn2);
        if (bp && bn > 0 && br && rn2 > 0)
        {
            int cnt = 0;
            const char *q = bp;
            int left = bn;
            while (left > 8) { const char *h = MemFind(q, left, "<p:sldId ", 9); if (!h) break; cnt++; left -= (int)(h + 9 - q); q = h + 9; }
            if (cnt == d->np)
            {
                char *pb = (char *)malloc((size_t)bn), *rb = (char *)malloc((size_t)rn2);
                if (pb && rb)
                {
                    memcpy(pb, bp, (size_t)bn);
                    memcpy(rb, br, (size_t)rn2);
                    OOZipSet(&z, "ppt/presentation.xml", pb, bn);
                    OOZipSet(&z, "ppt/_rels/presentation.xml.rels", rb, rn2);
                    keptPres = 1;
                }
                free(pb);
                free(rb);
            }
        }
    }
    if (!keptPres)
    {
        OOZipSet(&z, "ppt/presentation.xml", pres.p, pres.n);

        SX pr;
        SXInit(&pr);
        SXs(&pr, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
                 "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
        SXs(&pr, presRels.p ? presRels.p : "");
        SXs(&pr, "</Relationships>");
        OOZipSet(&z, "ppt/_rels/presentation.xml.rels", pr.p, pr.n);
        SXFree(&pr);
    }
    SXFree(&pres);
    SXFree(&presRels);

    PutMedia(d, &z);

    if (OOZipFind(&z, "[Content_Types].xml") < 0)
    {
        SX ct;
        SXInit(&ct);
        SXs(&ct, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
                 "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                 "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                 "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                 "<Default Extension=\"png\" ContentType=\"image/png\"/>"
                 "<Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/>"
                 "<Default Extension=\"gif\" ContentType=\"image/gif\"/>"
                 "<Default Extension=\"bmp\" ContentType=\"image/bmp\"/>"
                 "<Override PartName=\"/ppt/presentation.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml\"/>"
                 "<Override PartName=\"/ppt/slideMasters/slideMaster1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slideMaster+xml\"/>"
                 "<Override PartName=\"/ppt/slideLayouts/slideLayout1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slideLayout+xml\"/>"
                 "<Override PartName=\"/ppt/theme/theme1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.theme+xml\"/>");
        for (int i = 0; i < d->np; i++)
            SXf(&ct, "<Override PartName=\"/ppt/slides/slide%d.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slide+xml\"/>", i + 1);
        SXs(&ct, "</Types>");
        OOZipSet(&z, "[Content_Types].xml", ct.p, ct.n);
        SXFree(&ct);
    }
    if (OOZipFind(&z, "_rels/.rels") < 0)
        OOZipSet(&z, "_rels/.rels", RELS_ROOT_P, (int)strlen(RELS_ROOT_P));

    int ok = OOZipWrite(&z, path);
    for (int i = baseN; i < z.n; i++) { free(z.e[i].name); free(z.e[i].data); }
    free(z.e);
    return ok;
}

/* ------------------------------------------------------------------ */
/* 往已有 .pptx 的页里增量插入文本框：只替换 ppt/slides/slideN.xml，
   其余条目（母版、版式、主题、图片）原样搬回，所以原文件的版式一点不动。
   坐标用 EMU（1 像素 = 9525 EMU），位置是精确的。 */

static void XEsc(const wchar_t *t, int n, char *o, int *q)
{
    for (int i = 0; i < n; i++)
    {
        wchar_t c = t[i];
        if (c == '&') { o[(*q)++] = '&'; o[(*q)++] = 'a'; o[(*q)++] = 'm'; o[(*q)++] = 'p'; o[(*q)++] = ';'; }
        else if (c == '<') { o[(*q)++] = '&'; o[(*q)++] = 'l'; o[(*q)++] = 't'; o[(*q)++] = ';'; }
        else if (c == '>') { o[(*q)++] = '&'; o[(*q)++] = 'g'; o[(*q)++] = 't'; o[(*q)++] = ';'; }
        else if (c == '"') { o[(*q)++] = '&'; o[(*q)++] = 'q'; o[(*q)++] = 'u'; o[(*q)++] = 'o'; o[(*q)++] = 't'; o[(*q)++] = ';'; }
        else if (c < 128)
        {
            if (c == '\n' || c == '\r') { o[(*q)++] = ' '; }
            else o[(*q)++] = (char)c;
        }
        else if (c < 0x800)
        {
            o[(*q)++] = (char)(0xC0 | (c >> 6));
            o[(*q)++] = (char)(0x80 | (c & 0x3F));
        }
        else
        {
            o[(*q)++] = (char)(0xE0 | (c >> 12));
            o[(*q)++] = (char)(0x80 | ((c >> 6) & 0x3F));
            o[(*q)++] = (char)(0x80 | (c & 0x3F));
        }
    }
    o[(*q)] = 0;
}

int OOPptxAddBoxes(const char *path, const QSl *d)
{
    OOZip z;
    if (!OOZipRead(&z, path)) return 0;

    int pn = 0, rn = 0;
    const char *pres = OOZipText(&z, "ppt/presentation.xml", &pn);
    const char *presRels = OOZipText(&z, "ppt/_rels/presentation.xml.rels", &rn);
    const char *lst = pres ? strstr(pres, "<p:sldIdLst>") : NULL;
    const char *lstEnd = lst ? strstr(lst, "</p:sldIdLst>") : NULL;
    if (!lst || !lstEnd) { OOZipFree(&z); return 0; }

    /* 页序跟 presentation.xml 的 sldIdLst 走，别按文件名猜 */
    char names[QSL_MAXPAGE][512];
    int nm = 0;
    {
        const char *p = lst;
        while (nm < QSL_MAXPAGE && (p = strstr(p, "<p:sldId ")) != NULL && p < lstEnd)
        {
            char rid[64], tgt[256];
            rid[0] = tgt[0] = 0;
            AttrS(p, "r:id=", rid, sizeof(rid));
            RelTarget(presRels, rid, tgt, sizeof(tgt));
            if (tgt[0])
            {
                if (tgt[0] == '/') snprintf(names[nm], 512, "%s", tgt + 1);
                else snprintf(names[nm], 512, "ppt/%s", tgt);
                nm++;
            }
            p += 9;
        }
    }

    for (int pg = 0; pg < d->np && pg < QSL_MAXPAGE && pg < nm; pg++)
    {
        int nb = d->p[pg].nb;
        int from = g_pptx_orig[pg];
        if (nb <= from) continue;

        const char *name = names[pg];
        int slen = 0;
        const char *xml = OOZipText(&z, name, &slen);
        if (!xml || slen <= 0) continue;
        const char *tail = "</p:spTree>";
        const char *e = strstr(xml, tail);
        if (!e) continue;
        int off = (int)(e - xml);

        int cap = slen + 2048 + (nb - from) * 3000;
        char *out = (char *)malloc((size_t)cap);
        if (!out) continue;
        memcpy(out, xml, (size_t)off);
        int q = off;
        for (int i = from; i < nb; i++)
        {
            const QSlBox *b = &d->p[pg].b[i];
            if (b->kind != 0) continue;
            static const char *algn[3] = { "l", "ctr", "r" };
            int a = (b->align >= 0 && b->align <= 2) ? b->align : 0;
            long x = (long)b->x * 9525, y = (long)b->y * 9525;
            long cx = (long)b->w * 9525, cy = (long)b->h * 9525;
            if (cx < 9525) cx = 9525;
            if (cy < 9525) cy = 9525;
            q += snprintf(out + q, (size_t)(cap - q),
                "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"QuiddreBox%d\"/>"
                "<p:cNvSpPr txBox=\"1\"/><p:nvPr/></p:nvSpPr>"
                "<p:spPr><a:xfrm><a:off x=\"%ld\" y=\"%ld\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm>"
                "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom><a:noFill/>"
                "<a:ln><a:noFill/></a:ln></p:spPr>"
                "<p:txBody><a:bodyPr wrap=\"square\" lIns=\"91440\" tIns=\"45720\""
                " rIns=\"91440\" bIns=\"45720\" anchor=\"t\"/><a:lstStyle/>"
                "<a:p><a:pPr algn=\"%s\"/><a:r><a:rPr lang=\"zh-CN\" sz=\"%d\" b=\"%d\" dirty=\"0\"/>"
                "<a:t>",
                900 + i, 900 + i, x, y, cx, cy, algn[a], b->pt > 0 ? b->pt * 100 : 1800, b->bold ? 1 : 0);
            if (b->t && b->len > 0) XEsc(b->t, b->len, out, &q);
            q += snprintf(out + q, (size_t)(cap - q),
                "</a:t></a:r><a:endParaRPr lang=\"zh-CN\" dirty=\"0\"/></a:p></p:txBody></p:sp>");
        }
        memcpy(out + q, xml + off, (size_t)(slen - off));
        q += slen - off;
        OOZipSet(&z, name, out, q);
        free(out);
    }

    int ok = OOZipWrite(&z, path);
    OOZipFree(&z);
    return ok;
}

/* ------------------------------------------------------------------ */
/* 1.9 增量回写：原框改字 / 挪位 / 改大小，末尾再追加新框。
   仍然只替换 ppt/slides/slideN.xml，其余条目原样搬回，版式一点不动。
   原框靠 old 里存的原文（raw）在 slide 里定位，改哪段就只动哪段。 */

static const char *MemFind(const char *h, int hn, const char *n, int nn)
{
    if (nn <= 0 || hn < nn) return NULL;
    for (int i = 0; i + nn <= hn; i++)
        if (h[i] == n[0] && memcmp(h + i, n, (size_t)nn) == 0) return h + i;
    return NULL;
}

static void BufRepl(char *b, int *n, int cap, int beg, int end, const char *rep)
{
    int rl = (int)strlen(rep), old = end - beg;
    if (old < 0 || *n - old + rl >= cap) return;
    memmove(b + beg + rl, b + end, (size_t)(*n - end + 1));
    memcpy(b + beg, rep, (size_t)rl);
    *n += rl - old;
}

/* 在形如 <tag ... name="值" ...> 的标签里取值区间 */
static int AttrInTag(const char *b, int n, const char *tag, const char *name, int *vs, int *ve)
{
    int tl = (int)strlen(tag);
    const char *p = MemFind(b, n, tag, tl);
    if (!p) return 0;
    const char *te = memchr(p, '>', (size_t)(b + n - p));
    if (!te) return 0;
    char k[32];
    snprintf(k, sizeof(k), "%s=\"", name);
    const char *r = MemFind(p, (int)(te - p), k, (int)strlen(k));
    if (!r) return 0;
    int s = (int)(r - b) + (int)strlen(k);
    const char *e2 = memchr(b + s, '"', (size_t)(n - s));
    if (!e2) return 0;
    *vs = s;
    *ve = (int)(e2 - b);
    return 1;
}

static void NumSetTag(char *b, int *n, int cap, const char *tag, const char *name, long val)
{
    int vs, ve;
    if (!AttrInTag(b, *n, tag, name, &vs, &ve)) return;
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%ld", val);
    BufRepl(b, n, cap, vs, ve, tmp);
}

/* 截出一个自闭合或成对标签的原文，例：<a:pPr .../> 或 <a:rPr ...>…</a:rPr> */
static void TagCopy(const char *s, const char *e, const char *tag, char *out, int cap)
{
    out[0] = 0;
    int tl = (int)strlen(tag);
    const char *p = MemFind(s, (int)(e - s), tag, tl);
    if (!p) return;
    const char *g = memchr(p, '>', (size_t)(e - p));
    if (!g) return;
    int n;
    if (g[-1] == '/') n = (int)(g + 1 - p);
    else
    {
        char close[64];
        snprintf(close, sizeof(close), "</%s>", tag + 1);
        const char *c = MemFind(g, (int)(e - g), close, (int)strlen(close));
        n = c ? (int)(c + strlen(close) - p) : (int)(g + 1 - p);
    }
    if (n >= cap) n = cap - 1;
    memcpy(out, p, (size_t)n);
    out[n] = 0;
}

/* 宽字符转 UTF-8（不转义），用来跟原文里的文字比 */
static void WToU8(const wchar_t *t, int n, char *o, int cap)
{
    int q = 0;
    for (int i = 0; i < n && q < cap - 5; i++)
    {
        unsigned int c = (unsigned int)t[i];
        if (c < 0x80) o[q++] = (char)c;
        else if (c < 0x800)
        {
            o[q++] = (char)(0xC0 | (c >> 6));
            o[q++] = (char)(0x80 | (c & 0x3F));
        }
        else
        {
            o[q++] = (char)(0xE0 | (c >> 12));
            o[q++] = (char)(0x80 | ((c >> 6) & 0x3F));
            o[q++] = (char)(0x80 | (c & 0x3F));
        }
    }
    o[q] = 0;
}

/* 从一段 sp 原文里拼出纯文字，跨段落补 \n —— 跟导入时的规则一致 */
static void SpTextOf(const char *sp, int n, char *out, int cap)
{
    int ti = 0;
    out[0] = 0;
    const char *tp = sp, *lastP = sp;
    const char *spe = sp + n;
    while ((tp = MemFind(tp, (int)(spe - tp), "<a:t>", 5)) != NULL && tp < spe)
    {
        const char *te = MemFind(tp + 5, (int)(spe - (tp + 5)), "</a:t>", 6);
        if (!te) break;
        const char *pend = MemFind(lastP, (int)(tp - lastP), "</a:p>", 6);
        if (pend && ti > 0 && ti < cap - 2) { out[ti++] = '\n'; out[ti] = 0; }
        char tmp[1024];
        TextBetween(tp + 5, te, tmp, sizeof(tmp));
        int tl = (int)strlen(tmp);
        if (ti + tl < cap - 1) { memcpy(out + ti, tmp, (size_t)tl); ti += tl; out[ti] = 0; }
        tp = te + 6;
        lastP = tp;
    }
}

/* 把这一段文字的段落区整体换成新文字（保留原第一段的 pPr / rPr） */
static void SpSetText(char *b, int *n, int cap, const wchar_t *t, int tl)
{
    const char *pbeg = MemFind(b, *n, "<a:p>", 5);
    if (!pbeg) pbeg = MemFind(b, *n, "<a:p ", 5);
    if (!pbeg) return;

    const char *pend = NULL, *s = b;
    while ((s = MemFind(s, (int)(b + *n - s), "</a:p>", 6)) != NULL) { pend = s + 6; s += 6; }
    if (!pend || pend <= pbeg) return;

    char ppr[600], rpr[600];
    TagCopy(pbeg, pend, "<a:pPr", ppr, sizeof(ppr));
    TagCopy(pbeg, pend, "<a:rPr", rpr, sizeof(rpr));
    /* 原 run 没写 rPr 时绝不能补一个：占位符的字号/字体是从版式继承的，
       补上 sz 就等于把继承掐断，标题会当场缩成小字。 */


    char *blk = (char *)malloc((size_t)cap);
    if (!blk) return;
    int q = 0;
    int i = 0, start = 0;
    for (;;)
    {
        while (i < tl && t[i] != '\n') i++;
        /* 每段预留：标签 ~200 字节 + 文字最坏 6 倍（中文 3 字节 + 转义翻倍） */
        if (q + 256 + (i - start) * 6 >= cap) { free(blk); return; }
        q += snprintf(blk + q, (size_t)(cap - q), "<a:p>%s<a:r>%s<a:t>", ppr, rpr);
        if (i > start) XEsc(t + start, i - start, blk, &q);
        q += snprintf(blk + q, (size_t)(cap - q), "</a:t></a:r></a:p>");
        if (i >= tl) break;
        i++;
        start = i;
    }
    BufRepl(b, n, cap, (int)(pbeg - b), (int)(pend - b), blk);
    free(blk);
}

/* 把一段 sp 原文按新框状态改写：位置、大小、文字。
   占位符在 slide 里常常没有 xfrm（位置从版式继承），要挪它就得补一个显式
   <a:xfrm><a:off/> 盖住版式的位置 —— PowerPoint 自己拖动占位符也是这么写的。
   只补 off 不补 ext，大小仍然跟版式走。 */
/* 把 tag 之后第一个 attr=\"...\" 的值换掉（attr 要带等号） */
static void SetAttrVal(char *b, int *n, int cap, const char *tagp, const char *attr, const char *v)
{
    int rest = *n - (int)(tagp - b);
    const char *a = MemFind(tagp, rest, attr, (int)strlen(attr));
    if (!a) return;
    const char *q1 = a + strlen(attr);
    if (*q1 != '"') return;
    q1++;
    const char *q2 = strchr(q1, '"');
    if (!q2) return;
    int s0 = (int)(q1 - b), e0 = (int)(q2 - b);
    BufRepl(b, n, cap, s0, e0, v);
}

/* 就地改 sp 的填充色（which=0）或描边色（which=1），只动色值，形状和文字都不碰 */
static void SpSetColor(char *b, int *n, int cap, int which, unsigned int val)
{
    char hex[8], blk[128];
    snprintf(hex, sizeof(hex), "%06X", val & 0xFFFFFF);

    if (which == 0)
    {
        const char *sf = MemFind(b, *n, "<a:solidFill>", 13);
        if (sf)
        {
            const char *c = MemFind(sf, *n - (int)(sf - b), "<a:srgbClr", 10);
            if (c) { SetAttrVal(b, n, cap, c, "val=", hex); return; }
        }
        const char *nf = MemFind(b, *n, "<a:noFill/>", 11);
        if (nf)
        {
            snprintf(blk, sizeof(blk), "<a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill>", hex);
            int at = (int)(nf - b);
            BufRepl(b, n, cap, at, at + 11, blk);
            return;
        }
        const char *e = MemFind(b, *n, "</a:spPr>", 9);
        if (e)
        {
            snprintf(blk, sizeof(blk), "<a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill>", hex);
            int at = (int)(e - b);
            BufRepl(b, n, cap, at, at, blk);
        }
        return;
    }

    const char *ln = MemFind(b, *n, "<a:ln", 5);
    if (ln)
    {
        int rest = *n - (int)(ln - b);
        const char *c = MemFind(ln, rest, "<a:srgbClr", 10);
        if (c) { SetAttrVal(b, n, cap, c, "val=", hex); return; }
        const char *nf = MemFind(ln, rest, "<a:noFill/>", 11);
        if (nf)
        {
            snprintf(blk, sizeof(blk), "<a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill>", hex);
            int at = (int)(nf - b);
            BufRepl(b, n, cap, at, at + 11, blk);
            return;
        }
        return;
    }
    const char *e = MemFind(b, *n, "</a:spPr>", 9);
    if (e)
    {
        snprintf(blk, sizeof(blk), "<a:ln w=\"19050\"><a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill></a:ln>", hex);
        int at = (int)(e - b);
        BufRepl(b, n, cap, at, at, blk);
    }
}

static void SpPatchBody(char *b, int *n, int cap, const QSlBox *box, const QSlBox *old)
{
    /* 形状改色：只替换 raw 里的色值，形状本身一个标签都不动 */
    if (box->kind >= 2 && box->kind <= 6)
    {
        unsigned int of = old ? old->fill : 0, ol = old ? old->ln : 0;
        if (box->fill && box->fill != of) SpSetColor(b, n, cap, 0, box->fill);
        if (box->ln && box->ln != ol) SpSetColor(b, n, cap, 1, box->ln);
    }

    int moved = (!old) || old->x != box->x || old->y != box->y;
    int sized = (!old) || old->w != box->w || old->h != box->h;
    int hasXfrm = MemFind(b, *n, "<a:xfrm", 7) != NULL;

    if (moved)
    {
        if (hasXfrm)
        {
            NumSetTag(b, n, cap, "<a:off", "x", (long)box->x * 9525);
            NumSetTag(b, n, cap, "<a:off", "y", (long)box->y * 9525);
        }
        else
        {
            char ins[256];
            snprintf(ins, sizeof(ins), "<a:xfrm><a:off x=\"%ld\" y=\"%ld\"/></a:xfrm>",
                     (long)box->x * 9525, (long)box->y * 9525);
            const char *emptyp = MemFind(b, *n, "<p:spPr/>", 9);
            if (emptyp)
            {
                /* 自闭合 <p:spPr/> 直接扩成带 xfrm 的成对标签 */
                int at = (int)(emptyp - b);
                char blk[320];
                snprintf(blk, sizeof(blk), "<p:spPr>%s</p:spPr>", ins);
                BufRepl(b, n, cap, at, at + 9, blk);
            }
            else
            {
                const char *spp = MemFind(b, *n, "<p:spPr>", 8);
                if (spp)
                {
                    int at = (int)(spp - b) + 8;
                    BufRepl(b, n, cap, at, at, ins);
                }
                else
                {
                    const char *nv = MemFind(b, *n, "</p:nvSpPr>", 10);
                    if (nv)
                    {
                        int at = (int)(nv - b) + 10;
                        char blk[320];
                        snprintf(blk, sizeof(blk), "<p:spPr>%s</p:spPr>", ins);
                        BufRepl(b, n, cap, at, at, blk);
                    }
                }
            }
        }
    }
    if (sized && hasXfrm && box->w > 0 && box->h > 0)
    {
        NumSetTag(b, n, cap, "<a:ext", "cx", (long)box->w * 9525);
        NumSetTag(b, n, cap, "<a:ext", "cy", (long)box->h * 9525);
    }

    /* 文字：只有真变了才重写，没变就一个字都不动，run 的分色分字号全留着 */
    char cur[4096];
    SpTextOf(b, *n, cur, sizeof(cur));
    char want[4096];
    WToU8(box->t ? box->t : L"", box->len, want, (int)sizeof(want));
    if (strcmp(cur, want) != 0) SpSetText(b, n, cap, box->t ? box->t : L"", box->len);
}

int OOPptxPatch(const char *path, QSl *d, const QSl *old)
{
    OOZip z;
    if (!OOZipRead(&z, path)) return 0;

    int pn = 0, rn = 0;
    const char *pres = OOZipText(&z, "ppt/presentation.xml", &pn);
    const char *presRels = OOZipText(&z, "ppt/_rels/presentation.xml.rels", &rn);
    const char *lst = pres ? strstr(pres, "<p:sldIdLst>") : NULL;
    const char *lstEnd = lst ? strstr(lst, "</p:sldIdLst>") : NULL;
    if (!lst || !lstEnd) { OOZipFree(&z); return 0; }

    char names[QSL_MAXPAGE][512];
    int nm = 0;
    {
        const char *p = lst;
        while (nm < QSL_MAXPAGE && (p = strstr(p, "<p:sldId ")) != NULL && p < lstEnd)
        {
            char rid[64], tgt[256];
            rid[0] = tgt[0] = 0;
            AttrS(p, "r:id=", rid, sizeof(rid));
            RelTarget(presRels, rid, tgt, sizeof(tgt));
            if (tgt[0])
            {
                if (tgt[0] == '/') snprintf(names[nm], 512, "%s", tgt + 1);
                else snprintf(names[nm], 512, "ppt/%s", tgt);
                nm++;
            }
            p += 9;
        }
    }

    for (int pg = 0; pg < d->np && pg < QSL_MAXPAGE && pg < nm; pg++)
    {
        int nb = d->p[pg].nb;
        int on = (old && pg < old->np) ? old->p[pg].nb : 0;
        if (nb < on) continue;

        const char *x0 = OOZipText(&z, names[pg], &pn);
        if (!x0 || pn <= 0) continue;
        char *src = (char *)malloc((size_t)pn + 1);
        if (!src) continue;
        memcpy(src, x0, (size_t)pn);
        src[pn] = 0;

        const char *te = strstr(src, "</p:spTree>");
        if (!te) { free(src); continue; }
        int off = (int)(te - src);

        int cap = pn * 2 + 4096 + (nb - on + 1) * 4096;
        char *out = (char *)malloc((size_t)cap);
        if (!out) { free(src); continue; }

        int q = 0, pos = 0;
        /* 原框：逐个定位、就地改写 */
        for (int i = 0; i < on && i < nb; i++)
        {
            const QSlBox *o = &old->p[pg].b[i];
            const QSlBox *b = &d->p[pg].b[i];
            if (!o->raw || o->rawLen <= 0) continue;
            const char *sp = MemFind(src + pos, pn - pos, (const char *)o->raw, o->rawLen);
            if (!sp) continue;
            int sbeg = (int)(sp - src), send = sbeg + o->rawLen;
            if (q + (sbeg - pos) < cap) { memcpy(out + q, src + pos, (size_t)(sbeg - pos)); q += sbeg - pos; }
            int sl = o->rawLen;
            /* 容器要给足：文字可能比原文长得多，最坏每字 6 字节（中文 + XML 转义） */
            int sbcap = sl + b->len * 8 + 8192;
            char *sb = (char *)malloc((size_t)sbcap);
            if (!sb) { pos = send; continue; }
            memcpy(sb, o->raw, (size_t)sl);
            SpPatchBody(sb, &sl, sbcap, b, o);
            memcpy(out + q, sb, (size_t)sl);
            q += sl;
            free(sb);
            pos = send;
        }
        if (q + (off - pos) < cap) { memcpy(out + q, src + pos, (size_t)(off - pos)); q += off - pos; }

        /* 新增框：追加到 spTree 末尾。kind 0 是文本框，2..6 是基本形状 */
        for (int i = on; i < nb; i++)
        {
            const QSlBox *b = &d->p[pg].b[i];
            int k = b->kind;
            if (k != 0 && (k < 2 || k > 6)) continue;
            static const char *algn[3] = { "l", "ctr", "r" };
            int a = (b->align >= 0 && b->align <= 2) ? b->align : 0;
            long x = (long)b->x * 9525, y = (long)b->y * 9525;
            long cx = (long)b->w * 9525, cy = (long)b->h * 9525;
            if (cx < 9525) cx = 9525;
            if (cy < 9525) cy = 9525;

            const char *prst = "rect";
            if (k == 3) prst = "roundRect";
            else if (k == 4) prst = "ellipse";
            else if (k == 5) prst = "rightArrow";
            else if (k == 6) prst = "line";
            int q0 = q;   /* 这一框的起点，写完把原文存回 raw */

            if (k == 0)
            {
                q += snprintf(out + q, (size_t)(cap - q),
                    "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"QuiddreBox%d\"/>"
                    "<p:cNvSpPr txBox=\"1\"/><p:nvPr/></p:nvSpPr>"
                    "<p:spPr><a:xfrm><a:off x=\"%ld\" y=\"%ld\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm>"
                    "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom><a:noFill/>"
                    "<a:ln><a:noFill/></a:ln></p:spPr>",
                    900 + i, 900 + i, x, y, cx, cy);
            }
            else
            {
                /* 形状：颜色取框上存的，没存过就用默认蓝 */
                char fc[8], lc[8];
                snprintf(fc, sizeof(fc), "%06X", (unsigned)(b->fill ? (b->fill & 0xFFFFFF) : 0x4A90D9));
                snprintf(lc, sizeof(lc), "%06X", (unsigned)(b->ln ? (b->ln & 0xFFFFFF) : 0x1F5C99));
                q += snprintf(out + q, (size_t)(cap - q),
                    "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"QuiddreShape%d\"/>"
                    "<p:cNvSpPr/><p:nvPr/></p:nvSpPr>"
                    "<p:spPr><a:xfrm><a:off x=\"%ld\" y=\"%ld\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm>"
                    "<a:prstGeom prst=\"%s\"><a:avLst/></a:prstGeom>"
                    "<a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill>"
                    "<a:ln w=\"19050\"><a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill></a:ln>"
                    "</p:spPr>",
                    900 + i, 900 + i, x, y, cx, cy, prst, fc, lc);
            }

            q += snprintf(out + q, (size_t)(cap - q),
                "<p:txBody><a:bodyPr wrap=\"square\" lIns=\"91440\" tIns=\"45720\""
                " rIns=\"91440\" bIns=\"45720\" anchor=\"%s\"/><a:lstStyle/>"
                "<a:p><a:pPr algn=\"%s\"/><a:r><a:rPr lang=\"zh-CN\" sz=\"%d\" b=\"%d\" dirty=\"0\"/>"
                "<a:t>",
                k == 5 ? "ctr" : "t", algn[a], b->pt > 0 ? b->pt * 100 : 1800, b->bold ? 1 : 0);
            if (b->t && b->len > 0) XEsc(b->t, b->len, out, &q);
            q += snprintf(out + q, (size_t)(cap - q),
                "</a:t></a:r><a:endParaRPr lang=\"zh-CN\" dirty=\"0\"/></a:p></p:txBody></p:sp>");
            /* 新框把刚写出去的 sp 原文记回模型：下次保存就能走增量，不会退回整包重建丢母版 */
            if (q > q0) QSlSetBoxRaw(d, pg, i, out + q0, q - q0);
        }

        if (q + (pn - off) < cap) { memcpy(out + q, src + off, (size_t)(pn - off)); q += pn - off; }
        OOZipSet(&z, names[pg], out, q);
        free(out);
        free(src);
    }

    int ok = OOZipWrite(&z, path);
    OOZipFree(&z);
    return ok;
}
