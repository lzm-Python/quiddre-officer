/*
 * oodocx.c - QDoc → DOCX 写手
 *
 *   做法：把正文段落流（含表格行、内联图片、页眉页脚）写成 word/document.xml；
 *   base 非空时在打开时的那个 zip 上原地替换，别的部件（styles / theme / 自定义）
 *   一个字节不动，这样原文件里的样式、字体表、设置都还在。
 *   注意：列表（项目符号/编号）不写 numbering.xml，回读时是普通段落。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ooxml.h"

#define TW(px) ((px) * 15)        /* px@96 → twip */
#define EMU(px) ((px) * 9525)     /* px@96 → EMU */

/* 摊平后的一个字符（或一个图片占位） */
typedef struct {
    wchar_t ch;
    int size, bold, under;
    int italic, vert, face;       /* 1.2 */
    unsigned int color;
    int img;      /* 图片在 para->runs 里的下标；-1 = 普通字符 */
    int rev;      /* 3.2：0 原文 1 插入 2 删除 */
} DCh;

typedef struct {
    DCh *c;
    int n, cap;
} DChBuf;

static void DChPut(DChBuf *b, DCh c)
{
    if (b->n + 1 > b->cap)
    {
        int nc = b->cap ? b->cap * 2 : 256;
        DCh *np = (DCh *)realloc(b->c, sizeof(DCh) * (size_t)nc);
        if (!np) return;
        b->c = np;
        b->cap = nc;
    }
    b->c[b->n++] = c;
}

/* 把段落摊平成字符序列 */
static void Flatten(const QPara *p, DChBuf *out)
{
    out->n = 0;
    for (int i = 0; i < p->nrun; i++)
    {
        const QRun *r = &p->runs[i];
        if (r->kind == 1)
        {
            DCh c;
            c.ch = QIMG_CH;
            c.size = r->size;
            c.bold = r->bold;
            c.under = r->under;
            c.italic = r->italic; c.vert = r->vert; c.face = r->face; c.color = r->color;
            c.rev = 0;
            c.img = i;
            DChPut(out, c);
            continue;
        }
        for (int k = 0; k < r->len; k++)
        {
            DCh c;
            c.ch = r->text[k];
            c.size = r->size;
            c.bold = r->bold;
            c.under = r->under;
            c.italic = r->italic; c.vert = r->vert; c.face = r->face; c.color = r->color;
            c.rev = r->rev;
            c.img = -1;
            DChPut(out, c);
        }
    }
}

static void PutRPr(SX *x, const DCh *c)
{
    int size = c->size, bold = c->bold, under = c->under;
    if (!bold && !under && size <= 0 && !c->italic && !c->vert && !c->face && !c->color) return;
    SXs(x, "<w:rPr>");
    if (c->face && QDocFaceName(c->face)[0])
        SXf(x, "<w:rFonts w:eastAsia=\"%s\" w:ascii=\"%s\" w:hAnsi=\"%s\"/>",
            QDocFaceName(c->face), QDocFaceName(c->face), QDocFaceName(c->face));
    if (bold) SXs(x, "<w:b/><w:bCs/>");
    if (c->italic) SXs(x, "<w:i/><w:iCs/>");
    if (c->color) SXf(x, "<w:color w:val=\"%06X\"/>", c->color);
    if (size > 0) SXf(x, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/>", size * 2, size * 2);
    if (under) SXs(x, "<w:u w:val=\"single\"/>");
    if (c->vert == 1) SXs(x, "<w:vertAlign w:val=\"superscript\"/>");
    else if (c->vert == -1) SXs(x, "<w:vertAlign w:val=\"subscript\"/>");
    SXs(x, "</w:rPr>");
}

/* 图片清单：把全文档的图片按出现顺序编号，rels 与 media 都用这个序号 */
typedef struct { int par, run; } MedRef;

/* 从标签体里取属性值（"Id" / "Target" 这类），找不到返回 0 */
static int AttrOf(const char *tag, const char *name, char *out, int cap)
{
    size_t nl = strlen(name);
    const char *p = tag;
    out[0] = 0;
    while ((p = strstr(p, name)) != NULL)
    {
        if (p[nl] == '=' && p[nl + 1] == '"')
        {
            const char *s = p + nl + 2;
            const char *e = strchr(s, '"');
            int n = e ? (int)(e - s) : 0;
            if (n > cap - 1) n = cap - 1;
            memcpy(out, s, (size_t)n);
            out[n] = 0;
            return 1;
        }
        p += nl;
    }
    return 0;
}

static MedRef *g_med = NULL;
static int     g_nmed = 0;
static int     g_keepHdr = 0;   /* 原包里本来就有页眉：即便我们没读出文字也留着 */
static int     g_keepFtr = 0;

static int MediaIndex(int par, int run)
{
    for (int i = 0; i < g_nmed; i++)
        if (g_med[i].par == par && g_med[i].run == run) return i;
    return -1;
}

#define IMG_RID_BASE 900

/* 输出 [from,to) 这段字符（同格式合并成 run） */
static void PutRuns(SX *x, const QPara *p, const DCh *c, int from, int to,
                    int *imgSeq, int par)
{
    int i = from;
    while (i < to)
    {
        if (c[i].ch == QIMG_CH)
        {
            int ri = c[i].img;
            const QRun *r = &p->runs[ri];
            int mi = MediaIndex(par, ri);
            if (r->imglen > 0 && mi >= 0)
            {
                int wid = r->imgW > 0 ? r->imgW : 200;
                int hei = r->imgH > 0 ? r->imgH : 150;
                SXs(x, "<w:r><w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">");
                SXf(x, "<wp:extent cx=\"%d\" cy=\"%d\"/>", EMU(wid), EMU(hei));
                SXs(x, "<wp:docPr id=\"");
                SXf(x, "%d", ++(*imgSeq));
                SXs(x, "\" name=\"图片\"/><wp:cNvGraphicFramePr>");
                SXs(x, "<a:graphicFrameLocks xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" noChangeAspect=\"1\"/>");
                SXs(x, "</wp:cNvGraphicFramePr><a:graphic xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:pic xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">");
                SXs(x, "<pic:nvPicPr><pic:cNvPr id=\"");
                SXf(x, "%d", *imgSeq);
                SXs(x, "\" name=\"图片\"/><pic:cNvPicPr/></pic:nvPicPr>");
                SXs(x, "<pic:blipFill><a:blip r:embed=\"rId");
                SXf(x, "%d", IMG_RID_BASE + mi);
                SXs(x, "\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>");
                SXf(x, "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm>",
                    EMU(wid), EMU(hei));
                SXs(x, "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r>");
            }
            i++;
            continue;
        }

        int j = i + 1;
        while (j < to && c[j].ch != QIMG_CH && c[j].size == c[i].size &&
               c[j].bold == c[i].bold && c[j].under == c[i].under &&
               c[j].italic == c[i].italic && c[j].vert == c[i].vert &&
               c[j].face == c[i].face && c[j].color == c[i].color &&
               c[j].rev == c[i].rev)
            j++;

        int rev = c[i].rev;
        if (rev)
        {
            static int rid = 100;
            rid++;
            SXf(x, rev == 1
                 ? "<w:ins w:id=\"%d\" w:author=\"Quiddre\" w:date=\"2026-12-26T00:00:00Z\">"
                 : "<w:del w:id=\"%d\" w:author=\"Quiddre\" w:date=\"2026-12-26T00:00:00Z\">", rid);
        }

        SXs(x, "<w:r>");
        PutRPr(x, &c[i]);
        SXs(x, rev == 2 ? "<w:delText xml:space=\"preserve\">" : "<w:t xml:space=\"preserve\">");
        /* 逐字符转义 */
        for (int k = i; k < j; k++)
        {
            wchar_t one[2];
            one[0] = c[k].ch;
            one[1] = 0;
            SXwEsc(x, one, 1);
        }
        SXs(x, rev == 2 ? "</w:delText></w:r>" : "</w:t></w:r>");
        if (rev) SXs(x, rev == 1 ? "</w:ins>" : "</w:del>");
        i = j;
    }
}

/* 段落属性 */
static void PutPPr(SX *x, const QPara *p)
{
    int hst = (p->sty >= QSTY_H1 && p->sty <= QSTY_H3) ? p->sty : 0;
    int any = (p->align || p->line || p->indent || p->sb || p->sa || p->list || hst);
    if (!any) return;
    SXs(x, "<w:pPr>");
    if (hst)
    {
        SXf(x, "<w:pStyle w:val=\"Heading%d\"/>", hst);
        SXs(x, "<w:keepNext/>");
    }
    if (p->list)
    {
        SXf(x, "<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"%d\"/></w:numPr>", p->list == 1 ? 1001 : 1002);
        SXs(x, "<w:ind w:left=\"720\" w:hanging=\"360\"/>");
    }
    if (p->line == 1) SXs(x, "<w:spacing w:line=\"360\" w:lineRule=\"auto\"/>");
    else if (p->line == 2) SXs(x, "<w:spacing w:line=\"480\" w:lineRule=\"auto\"/>");
    if (p->sb || p->sa)
    {
        SXs(x, "<w:spacing");
        if (p->sb) SXf(x, " w:before=\"%d\"", p->sb * 20);
        if (p->sa) SXf(x, " w:after=\"%d\"", p->sa * 20);
        SXs(x, "/>");
    }
    if (p->indent) SXs(x, "<w:ind w:firstLine=\"480\"/>");
    if (p->align == 1) SXs(x, "<w:jc w:val=\"center\"/>");
    else if (p->align == 2) SXs(x, "<w:jc w:val=\"right\"/>");
    SXs(x, "</w:pPr>");
}

/* 3.2：word/comments.xml */
static void BuildComments(const QDoc *d, SX *x)
{
    SXs(x, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n");
    SXs(x, "<w:comments xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">");
    for (int i = 0; i < d->ncmt; i++)
    {
        const QCmt *c = &d->cmts[i];
        SXf(x, "<w:comment w:id=\"%d\" w:author=\"", i);
        SXwEsc(x, c->author, (int)wcslen(c->author));
        SXs(x, "\" w:initials=\"Q\" w:date=\"2026-12-26T00:00:00Z\">");
        if (c->solved) SXs(x, "<w:p><w:r><w:t xml:space=\"preserve\">[已处理] </w:t></w:r>");
        else SXs(x, "<w:p>");
        SXs(x, "<w:r><w:t xml:space=\"preserve\">");
        SXwEsc(x, c->text, (int)wcslen(c->text));
        SXs(x, "</w:t></w:r></w:p></w:comment>");
    }
    SXs(x, "</w:comments>");
}

/* 3.2：批注锚点（commentRangeStart / End + 引用 run） */
static void PutCmtStarts(SX *x, const QDoc *d, int par)
{
    for (int i = 0; i < d->ncmt; i++)
        if (d->cmts[i].par == par)
            SXf(x, "<w:commentRangeStart w:id=\"%d\"/>", i);
}

static void PutCmtEnds(SX *x, const QDoc *d, int par)
{
    for (int i = 0; i < d->ncmt; i++)
        if (d->cmts[i].par == par)
        {
            SXf(x, "<w:commentRangeEnd w:id=\"%d\"/>", i);
            SXf(x, "<w:r><w:commentReference w:id=\"%d\"/></w:r>", i);
        }
}

static void PutPara(SX *x, const QDoc *d, int idx, int *imgSeq, DChBuf *fb)
{
    const QPara *p = &d->paras[idx];
    Flatten(p, fb);
    SXs(x, "<w:p>");
    PutPPr(x, p);
    PutCmtStarts(x, d, idx);
    PutRuns(x, p, fb->c, 0, fb->n, imgSeq, idx);
    PutCmtEnds(x, d, idx);
    SXs(x, "</w:p>");
}

/* 表格：把同一个表的所有行段落一起输出 */
static void PutTable(SX *x, const QDoc *d, int firstPar, int lastPar, int tbl,
                     int *imgSeq, DChBuf *fb)
{
    const QTable *t = (tbl >= 0 && tbl < d->ntbl) ? &d->tbls[tbl] : NULL;
    int ncol = t ? t->cols : 1;
    if (ncol < 1) ncol = 1;

    SXs(x, "<w:tbl><w:tblPr><w:tblStyle w:val=\"TableGrid\"/><w:tblW w:w=\"0\" w:type=\"auto\"/>");
    SXs(x, "<w:tblBorders>");
    SXs(x, "<w:top w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>");
    SXs(x, "<w:left w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>");
    SXs(x, "<w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>");
    SXs(x, "<w:right w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>");
    SXs(x, "<w:insideH w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>");
    SXs(x, "<w:insideV w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>");
    SXs(x, "</w:tblBorders></w:tblPr><w:tblGrid>");
    for (int c = 0; c < ncol; c++)
    {
        int w = t ? t->colw[c] : QDocCW(d) / ncol;
        if (w <= 0) w = QDocCW(d) / ncol;
        SXf(x, "<w:gridCol w:w=\"%d\"/>", TW(w));
    }
    SXs(x, "</w:tblGrid>");

    for (int i = firstPar; i <= lastPar; i++)
    {
        const QPara *p = &d->paras[i];
        Flatten(p, fb);
        SXs(x, "<w:tr>");
        /* 按 QCELL_CH 切格 */
        int cell = 0, start = 0;
        for (int k = 0; k <= fb->n; k++)
        {
            int atEnd = (k == fb->n);
            if (!atEnd && fb->c[k].ch != QCELL_CH) continue;

            int span = (cell < QTBL_MAXCOL) ? p->cspan[cell] : 1;
            if (span < 1) span = 1;
            int colw = 0;
            for (int c = cell, e = cell + span; c < e && c < ncol; c++)
            {
                int w = t ? t->colw[c] : QDocCW(d) / ncol;
                if (w <= 0) w = QDocCW(d) / ncol;
                colw += w;
            }

            SXs(x, "<w:tc><w:tcPr>");
            SXf(x, "<w:tcW w:w=\"%d\" w:type=\"dxa\"/>", TW(colw));
            if (span > 1) SXf(x, "<w:gridSpan w:val=\"%d\"/>", span);
            SXs(x, "</w:tcPr><w:p>");
            PutRuns(x, p, fb->c, start, k, imgSeq, i);
            SXs(x, "</w:p></w:tc>");

            cell += span;
            start = k + 1;
            if (atEnd) break;
        }
        SXs(x, "</w:tr>");
    }
    SXs(x, "</w:tbl>");
    /* 表格后面 Word 要求有一个段落 */
    SXs(x, "<w:p/>");
}

/* 生成 word/document.xml */
static void BuildDocument(const QDoc *d, SX *x, int *mediaCount)
{
    SXs(x, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n");
    SXs(x, "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\""
            " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\""
            " xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\""
            " xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
            " xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><w:body>");

    /* 统计图片数，给每个图片 rId 预留（rId 从 200 起，避开 styles/header/footer） */
    int imgSeq = 0;

    DChBuf fb;
    memset(&fb, 0, sizeof(fb));

    int i = 0;
    int tocEnded = 0;
    while (i < d->npar)
    {
        const QPara *p = &d->paras[i];

        /* 3.1：目录块开头插 TOC 域（Word 打开后按 F9 就能重排页码） */
        if (d->tocPar >= 0 && i == d->tocPar)
        {
            SXs(x, "<w:p><w:r><w:fldChar w:fldCharType=\"begin\"/></w:r>"
                   "<w:r><w:instrText xml:space=\"preserve\"> TOC \\o \"1-3\" \\h \\z \\u </w:instrText></w:r>"
                   "<w:r><w:fldChar w:fldCharType=\"separate\"/></w:r></w:p>");
        }

        if (p->inTable)
        {
            int tbl = p->tbl;
            int last = i;
            while (last + 1 < d->npar && d->paras[last + 1].inTable && d->paras[last + 1].tbl == tbl)
                last++;
            PutTable(x, d, i, last, tbl, &imgSeq, &fb);
            i = last + 1;
        }
        else
        {
            PutPara(x, d, i, &imgSeq, &fb);
            i++;
        }

        /* 目录块结束（占位段 + N 条目之后）收域 */
        if (!tocEnded && d->tocPar >= 0 && i > d->tocPar + d->tocN)
        {
            SXs(x, "<w:p><w:r><w:fldChar w:fldCharType=\"end\"/></w:r></w:p>");
            tocEnded = 1;
        }
    }
    if (!tocEnded && d->tocPar >= 0)
        SXs(x, "<w:p><w:r><w:fldChar w:fldCharType=\"end\"/></w:r></w:p>");

    /* 图片实际用到的最大 rId 由 imgRelBase + run 下标算出，写 rels 时用同样规则 */

    /* 节属性：页面尺寸、页边距、页眉页脚引用 */
    SXs(x, "<w:sectPr>");
    if (d->header[0] || g_keepHdr)
        SXs(x, "<w:headerReference w:type=\"default\" r:id=\"rId4\"/>");
    if (d->footer[0] || g_keepFtr)
        SXs(x, "<w:footerReference w:type=\"default\" r:id=\"rId5\"/>");
    SXf(x, "<w:pgSz w:w=\"%d\" w:h=\"%d\"/>", TW(d->pw), TW(d->ph));
    SXf(x, "<w:pgMar w:top=\"%d\" w:right=\"%d\" w:bottom=\"%d\" w:left=\"%d\""
           " w:header=\"720\" w:footer=\"720\" w:gutter=\"0\"/>",
        TW(d->mt), TW(d->mr), TW(d->mb), TW(d->ml));
    SXs(x, "</w:sectPr>");
    SXs(x, "</w:body></w:document>");

    free(fb.c);
    *mediaCount = imgSeq;
}

static const char *CT_DOC =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
    "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
    "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
    "<Default Extension=\"png\" ContentType=\"image/png\"/>"
    "<Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/>"
    "<Default Extension=\"jpg\" ContentType=\"image/jpeg\"/>"
    "<Default Extension=\"gif\" ContentType=\"image/gif\"/>"
    "<Default Extension=\"bmp\" ContentType=\"image/bmp\"/>"
    "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
    "<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>"
    "<Override PartName=\"/word/header1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.header+xml\"/>"
    "<Override PartName=\"/word/footer1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.footer+xml\"/>"
    "</Types>";

static const char *RELS_ROOT =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>"
    "</Relationships>";

/* 列表定义：1001 项目符号，1002 编号（QDoc.list 1/2 直接对上） */
static const char *NUMBERING =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<w:numbering xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
    "<w:abstractNum w:abstractNumId=\"1001\"><w:multiLevelType w:val=\"singleLevel\"/>"
    "<w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/><w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"\xEF\x82\xB7\"/>"
    "<w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"720\" w:hanging=\"360\"/></w:pPr>"
    "<w:rPr><w:rFonts w:ascii=\"Symbol\" w:hAnsi=\"Symbol\"/></w:rPr></w:lvl></w:abstractNum>"
    "<w:abstractNum w:abstractNumId=\"1002\"><w:multiLevelType w:val=\"singleLevel\"/>"
    "<w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/><w:numFmt w:val=\"decimal\"/><w:lvlText w:val=\"%1.\"/>"
    "<w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"720\" w:hanging=\"360\"/></w:pPr></w:lvl></w:abstractNum>"
    "<w:num w:numId=\"1001\"><w:abstractNumId w:val=\"1001\"/></w:num>"
    "<w:num w:numId=\"1002\"><w:abstractNumId w:val=\"1002\"/></w:num>"
    "</w:numbering>";

#define RID_NUMBERING 800
#define RID_COMMENTS  801
/* 3.1：标题 1–3 样式（带 outlineLvl，Word 的 TOC 域才认得到） */
static const char *STY_HEAD_BLOCK =
    "<w:style w:type=\"paragraph\" w:styleId=\"Heading1\"><w:name w:val=\"heading 1\"/>"
    "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/>"
    "<w:pPr><w:keepNext/><w:spacing w:before=\"360\" w:after=\"240\"/><w:outlineLvl w:val=\"0\"/></w:pPr>"
    "<w:rPr><w:rFonts w:eastAsia=\"黑体\"/><w:b/><w:sz w:val=\"36\"/><w:szCs w:val=\"36\"/></w:rPr></w:style>"
    "<w:style w:type=\"paragraph\" w:styleId=\"Heading2\"><w:name w:val=\"heading 2\"/>"
    "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/>"
    "<w:pPr><w:keepNext/><w:spacing w:before=\"280\" w:after=\"160\"/><w:outlineLvl w:val=\"1\"/></w:pPr>"
    "<w:rPr><w:rFonts w:eastAsia=\"黑体\"/><w:b/><w:sz w:val=\"32\"/><w:szCs w:val=\"32\"/></w:rPr></w:style>"
    "<w:style w:type=\"paragraph\" w:styleId=\"Heading3\"><w:name w:val=\"heading 3\"/>"
    "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/>"
    "<w:pPr><w:keepNext/><w:spacing w:before=\"240\" w:after=\"120\"/><w:outlineLvl w:val=\"2\"/></w:pPr>"
    "<w:rPr><w:rFonts w:eastAsia=\"黑体\"/><w:b/><w:sz w:val=\"28\"/><w:szCs w:val=\"28\"/></w:rPr></w:style>";

static const char *STYLES_MIN =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
    "<w:docDefaults><w:rPrDefault><w:rPr>"
    "<w:rFonts w:ascii=\"Times New Roman\" w:eastAsia=\"宋体\" w:hAnsi=\"Times New Roman\"/>"
    "<w:sz w:val=\"24\"/><w:szCs w:val=\"24\"/>"
    "</w:rPr></w:rPrDefault></w:docDefaults>"
    "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/>"
    "<w:qFormat/></w:style>"
    "<w:style w:type=\"table\" w:styleId=\"TableGrid\"><w:name w:val=\"Table Grid\"/>"
    "<w:tblPr><w:tblBorders>"
    "<w:top w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
    "<w:left w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
    "<w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
    "<w:right w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
    "<w:insideH w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
    "<w:insideV w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
    "</w:tblBorders></w:tblPr></w:style>";

/* 3.1：styles.xml 里必须有 Heading1–3，Word 的 TOC 才收得到标题。
   原包自带 styles.xml 时只往 </w:styles> 前插我们的块，别覆盖人家整套样式。 */
static void EnsureStyles(OOZip *z)
{
    int n0 = 0;
    const char *old = OOZipText(z, "word/styles.xml", &n0);
    const char *tailTag = "</w:styles>";
    if (!old || n0 <= 0)
    {
        int hl = (int)strlen(STY_HEAD_BLOCK);
        int tl = (int)strlen(tailTag);
        int ml = (int)strlen(STYLES_MIN);
        char *buf = (char *)malloc((size_t)(ml + hl + tl + 1));
        memcpy(buf, STYLES_MIN, (size_t)ml);
        memcpy(buf + ml, STY_HEAD_BLOCK, (size_t)hl);
        memcpy(buf + ml + hl, tailTag, (size_t)tl);
        buf[ml + hl + tl] = 0;
        OOZipSet(z, "word/styles.xml", buf, ml + hl + tl);
        free(buf);
        return;
    }
    if (strstr(old, "w:styleId=\"Heading1\"")) return;   /* 已经有了，别插重复 */

    const char *tail = strstr(old, tailTag);
    int cut = tail ? (int)(tail - old) : n0;
    int hl = (int)strlen(STY_HEAD_BLOCK);
    int tl = (int)strlen(tailTag);
    char *buf = (char *)malloc((size_t)(cut + hl + tl + 1));
    memcpy(buf, old, (size_t)cut);
    memcpy(buf + cut, STY_HEAD_BLOCK, (size_t)hl);
    memcpy(buf + cut + hl, tailTag, (size_t)tl);
    buf[cut + hl + tl] = 0;
    OOZipSet(z, "word/styles.xml", buf, cut + hl + tl);
    free(buf);
}

static void BuildHeaderFooter(const wchar_t *text, int isHeader, SX *x)
{
    SXs(x, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n");
    SXs(x, isHeader
            ? "<w:hdr xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
            : "<w:ftr xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">");
    SXs(x, "<w:p><w:pPr><w:jc w:val=\"center\"/></w:pPr><w:r><w:rPr><w:sz w:val=\"18\"/></w:rPr><w:t xml:space=\"preserve\">");
    SXwEsc(x, text, -1);
    SXs(x, "</w:t></w:r></w:p>");
    SXs(x, isHeader ? "</w:hdr>" : "</w:ftr>");
}

/* 往已有 [Content_Types].xml 的 </Types> 前补一条 Override */
static void CTAddOverride(OOZip *z, const char *part, const char *ctype)
{
    int n = 0;
    const char *s = OOZipText(z, "[Content_Types].xml", &n);
    if (!s || n <= 0) return;
    if (strstr(s, part)) return;
    const char *e = strstr(s, "</Types>");
    if (!e) return;
    char ins[420];
    snprintf(ins, sizeof(ins), "<Override PartName=\"%s\" ContentType=\"%s\"/>", part, ctype);
    int pre = (int)(e - s), post = n - pre, il = (int)strlen(ins);
    char *buf = (char *)malloc((size_t)n + (size_t)il + 8);
    if (!buf) return;
    memcpy(buf, s, (size_t)pre);
    memcpy(buf + pre, ins, (size_t)il);
    memcpy(buf + pre + il, e, (size_t)post);
    OOZipSet(z, "[Content_Types].xml", buf, pre + il + post);
    free(buf);
}

int OODocxExport(const QDoc *d, const char *path, const OOZip *base)
{
    OOZip z;
    int baseN = 0;
    memset(&z, 0, sizeof(z));
    if (base && base->ok)
    {
        /* 借用 base 的条目：own=0，只额外申请一个指针表 */
        z.e = (OOEnt *)calloc((size_t)(base->n + 64), sizeof(OOEnt));
        if (!z.e) return 0;
        memcpy(z.e, base->e, sizeof(OOEnt) * (size_t)base->n);
        z.n = base->n;
        z.cap = base->n + 64;
        z.ok = 1;
        z.own = 0;
        baseN = base->n;
    }

    /* 原包本来就有页眉页脚：sectPr 里照样引用，别让 Word 把它们当孤儿 */
    g_keepHdr = (OOZipFind(&z, "word/header1.xml") >= 0) ? 1 : 0;
    g_keepFtr = (OOZipFind(&z, "word/footer1.xml") >= 0) ? 1 : 0;

    /* 图片清单（全局，供 PutRuns 查 rId） */
    g_med = NULL;
    g_nmed = 0;
    for (int i = 0; i < d->npar; i++)
        for (int k = 0; k < d->paras[i].nrun; k++)
            if (d->paras[i].runs[k].kind == 1 && d->paras[i].runs[k].imglen > 0)
            {
                MedRef *nm = (MedRef *)realloc(g_med, sizeof(MedRef) * (size_t)(g_nmed + 1));
                if (!nm) break;
                g_med = nm;
                g_med[g_nmed].par = i;
                g_med[g_nmed].run = k;
                g_nmed++;
            }

    SX doc;
    SXInit(&doc);
    int imgSeq = 0;
    BuildDocument(d, &doc, &imgSeq);

    /* 反过来：真正用到的图片 rId 是按 run 下标（imgRelBase + runIndex）算的，
       所以 rels 里要用同样的编号。这里按 (段, run) 找出所有图片 run。 */
    OOZipSet(&z, "word/document.xml", doc.p, doc.n);
    SXFree(&doc);

    /* 页眉页脚：模型里有就重写；模型里没有但原包里有就整份留着 */
    SX hf;
    SXInit(&hf);
    if (d->header[0])
    {
        BuildHeaderFooter(d->header, 1, &hf);
        OOZipSet(&z, "word/header1.xml", hf.p, hf.n);
        SXFree(&hf);
        SXInit(&hf);
    }
    if (d->footer[0])
    {
        BuildHeaderFooter(d->footer, 0, &hf);
        OOZipSet(&z, "word/footer1.xml", hf.p, hf.n);
    }
    SXFree(&hf);

    /* styles：原包有就在 </w:styles> 前补我们的标题样式，没有就补一份最小的 */
    EnsureStyles(&z);

    /* 列表：文档里有项目符号/编号段落才补 numbering.xml */
    int needNum = 0;
    for (int i = 0; i < d->npar; i++)
        if (d->paras[i].list) { needNum = 1; break; }
    if (needNum)
        OOZipSet(&z, "word/numbering.xml", NUMBERING, (int)strlen(NUMBERING));

    /* [Content_Types].xml：原包有就补 <Default> 图片类型，没有就写全套 */
    if (OOZipFind(&z, "[Content_Types].xml") < 0)
        OOZipSet(&z, "[Content_Types].xml", CT_DOC, (int)strlen(CT_DOC));
    if (OOZipFind(&z, "_rels/.rels") < 0)
        OOZipSet(&z, "_rels/.rels", RELS_ROOT, (int)strlen(RELS_ROOT));
    if (needNum)
        CTAddOverride(&z, "/word/numbering.xml", "application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml");

    /* 3.2：批注 */
    if (d->ncmt > 0)
    {
        SX cm;
        SXInit(&cm);
        BuildComments(d, &cm);
        OOZipSet(&z, "word/comments.xml", cm.p, cm.n);
        SXFree(&cm);
        CTAddOverride(&z, "/word/comments.xml", "application/vnd.openxmlformats-officedocument.wordprocessingml.comments+xml");
    }

    /* document.xml.rels：
       原包的其余关系（页眉脚、超链接、批注、旧图……）一律原样抄过来，
       只替换 styles / header / footer 三条，再追加我们新写的图片。
       图片 rId 从 IMG_RID_BASE(900) 起，不会跟原包的 rId 打架。 */
    SX rels;
    SXInit(&rels);
    SXs(&rels, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
               "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");

    int orn = 0;
    const char *ors = OOZipText(&z, "word/_rels/document.xml.rels", &orn);
    if (ors && orn > 0)
    {
        int i = 0;
        while (i < orn - 13)
        {
            const char *p = NULL;
            for (int k = i; k + 15 < orn; k++)
                if (!memcmp(ors + k, "<Relationship ", 14)) { p = ors + k; break; }
            if (!p) break;
            const char *e = (const char *)memchr(p, '>', (size_t)(orn - (int)(p - ors)));
            if (!e) break;
            int bl = (int)(e - p) + 1;
            char body[700];
            if (bl > (int)sizeof(body) - 1) bl = (int)sizeof(body) - 1;
            memcpy(body, p, (size_t)bl);
            body[bl] = 0;
            char id[24] = "";
            int drop = 0;
            if (AttrOf(body, "Id", id, sizeof(id)))
            {
                if (!strcmp(id, "rId1") || !strcmp(id, "rId4") || !strcmp(id, "rId5") || !strcmp(id, "rId800")) drop = 1;
                int v = atoi(id[3] ? id + 3 : "0");
                if (!strncmp(id, "rId", 3) && v >= IMG_RID_BASE) drop = 1;
            }
            if (!drop && strstr(body, "comments.xml")) drop = 1;
            if (!drop) { SXs(&rels, body); }
            i = (int)(e - ors) + 1;
        }
    }

    SXs(&rels, "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>");
    if (needNum)
        SXf(&rels, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering\" Target=\"numbering.xml\"/>", RID_NUMBERING);
    if (d->header[0] || g_keepHdr)
        SXs(&rels, "<Relationship Id=\"rId4\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/header\" Target=\"header1.xml\"/>");
    if (d->footer[0] || g_keepFtr)
        SXs(&rels, "<Relationship Id=\"rId5\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/footer\" Target=\"footer1.xml\"/>");
    if (d->ncmt > 0)
        SXf(&rels, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/comments\" Target=\"comments.xml\"/>", RID_COMMENTS);

    /* 图片：字节跟原包某张 media 完全一样的，直接复用那张（不另存 qimgN，体积不翻倍） */
    for (int mi = 0; mi < g_nmed; mi++)
    {
        const QRun *r = &d->paras[g_med[mi].par].runs[g_med[mi].run];
        const char *hit = NULL;
        for (int e2 = 0; e2 < z.n; e2++)
        {
            if (!z.e[e2].name || !z.e[e2].keep) continue;
            if (strncmp(z.e[e2].name, "word/media/", 11) != 0) continue;
            if (z.e[e2].len != r->imglen || !z.e[e2].data) continue;
            if (memcmp(z.e[e2].data, r->img, (size_t)r->imglen) != 0) continue;
            hit = z.e[e2].name + 5;          /* 去掉 "word/" */
            break;
        }
        if (hit)
        {
            SXf(&rels, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" Target=\"%s\"/>",
                IMG_RID_BASE + mi, hit);
            continue;
        }
        int kind = OOImgExt(r->img, r->imglen);
        const char *suf = OOImgSuffix(kind);
        char name[64];
        snprintf(name, sizeof(name), "word/media/qimg%d.%s", mi + 1, suf);
        OOZipSet(&z, name, r->img, r->imglen);
        char tgt[64];
        snprintf(tgt, sizeof(tgt), "media/qimg%d.%s", mi + 1, suf);
        SXf(&rels, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" Target=\"%s\"/>",
            IMG_RID_BASE + mi, tgt);
    }
    SXs(&rels, "</Relationships>");
    OOZipSet(&z, "word/_rels/document.xml.rels", rels.p, rels.n);
    SXFree(&rels);

    int ok = OOZipWrite(&z, path);

    /* 释放我们自己新增的条目（借用的 base 条目不能碰） */
    for (int i = baseN; i < z.n; i++) { free(z.e[i].name); free(z.e[i].data); }
    free(z.e);
    free(g_med);
    g_med = NULL;
    g_nmed = 0;
    return ok;
}
