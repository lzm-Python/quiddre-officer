/*
 * ofd.c - OFD 版式文件读写（GB/T 33190，Quiddre Officer 1.2）
 *
 * 写：按排版结果把每行文字摆成 TextObject（Boundary 用 mm），图片走 ImageObject。
 * 包内：OFD.xml / Doc_0/Document.xml / Doc_0/Pages/Page_N/Content.xml /
 *       Doc_0/DocumentRes.xml / Doc_0/MultiMedia.xml / Doc_0/Res/
 * 读：把每页 TextObject 的文字按 y 分行、x 排序拼成段落，图片读回 Res。
 * 只用标准 C + 自带 OOZip（store 打包，不引 zlib）。
 */
#ifdef _WIN32
#include <windows.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ofd.h"
#include "layout.h"
#include "oozip.h"

#define P2U8(p, b) WideCharToMultiByte(CP_UTF8, 0, (p), -1, (b), 1023, NULL, NULL)

typedef struct {
    char *p;
    int len, cap;
} FB;

static void FBInit(FB *b)
{
    memset(b, 0, sizeof(*b));
}

static void FBFree(FB *b)
{
    free(b->p);
    b->p = NULL;
    b->len = b->cap = 0;
}

static void FBPut(FB *b, const char *s, int n)
{
    if (n <= 0) return;
    if (b->len + n + 1 > b->cap)
    {
        int nc = b->cap ? b->cap : 1024;
        while (nc < b->len + n + 1) nc *= 2;
        char *np = (char *)realloc(b->p, (size_t)nc);
        if (!np) return;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->len, s, (size_t)n);
    b->len += n;
    b->p[b->len] = 0;
}

static void FBS(FB *b, const char *s) { FBPut(b, s, (int)strlen(s)); }

/* UTF-16 宽字符 → UTF-8 字节 */
static int W2U8(const wchar_t *w, char *out, int cap)
{
    int k = 0;
    for (int i = 0; w[i] && k + 4 < cap; i++)
    {
        unsigned int c = (unsigned int)w[i];
        if (c < 0x80) out[k++] = (char)c;
        else if (c < 0x800)
        {
            out[k++] = (char)(0xC0 | (c >> 6));
            out[k++] = (char)(0x80 | (c & 0x3F));
        }
        else
        {
            out[k++] = (char)(0xE0 | (c >> 12));
            out[k++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[k++] = (char)(0x80 | (c & 0x3F));
        }
    }
    out[k] = 0;
    return k;
}

static void FBXml(FB *b, const wchar_t *w)
{
    char u[2048];
    W2U8(w, u, (int)sizeof(u));
    for (char *p = u; *p; p++)
    {
        if (*p == '&') FBS(b, "&amp;");
        else if (*p == '<') FBS(b, "&lt;");
        else if (*p == '>') FBS(b, "&gt;");
        else if (*p == '"') FBS(b, "&quot;");
        else FBPut(b, p, 1);
    }
}

#define PX2MM(v) ((v) * 25.4 / 96.0)

/* 图片格式探测 */
static const char *ImgFormat(const unsigned char *p, int n, const char **ext)
{
    *ext = "bin";
    if (n > 8 && p[0] == 0x89 && p[1] == 'P' && p[2] == 'N' && p[3] == 'G') { *ext = "png"; return "PNG"; }
    if (n > 3 && p[0] == 0xFF && p[1] == 0xD8) { *ext = "jpg"; return "JPEG"; }
    if (n > 3 && p[0] == 'G' && p[1] == 'I' && p[2] == 'F') { *ext = "gif"; return "GIF"; }
    return NULL;
}

int OfdSave(const QDoc *d, const OFD_PATH *path)
{
    char p8[1024];
    p8[0] = 0;
    P2U8(path, p8);

    QLayout L;
    memset(&L, 0, sizeof(L));
    LayoutBuild(&L, d);

    OOZip z;
    memset(&z, 0, sizeof(z));
    z.ok = 1;

    FB mm;
    FBInit(&mm);
    FBS(&mm, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
             "<ofd:OFD xmlns:ofd=\"http://www.ofdspec.org/2016\" DocType=\"OFD\" Version=\"1.0\">\n"
             "<ofd:DocBody><ofd:DocInfo><ofd:DocID>quiddre</ofd:DocID><ofd:Title>Quiddre Officer</ofd:Title>"
             "<ofd:Creator>Quiddre Officer</ofd:Creator><ofd:CreatorVersion>1.2</ofd:CreatorVersion>"
             "</ofd:DocInfo><ofd:DocRoot>Doc_0/Document.xml</ofd:DocRoot></ofd:DocBody></ofd:OFD>\n");
    OOZipSet(&z, "OFD.xml", mm.p, mm.len);
    FBFree(&mm);

    /* 资源：字体表 + 多媒体 */
    FB res;
    FBInit(&res);
    FBS(&res, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              "<ofd:Res xmlns:ofd=\"http://www.ofdspec.org/2016\">\n<ofd:Fonts>");
    const char *faces[8] = { "SimSun", "SimSun", "SimHei", "KaiTi", "FangSong", "Microsoft YaHei", "Arial", "Times New Roman" };
    for (int f = 0; f < 8; f++)
    {
        char t[256];
        sprintf(t, "<ofd:Font ID=\"%d\" FontName=\"%s\" FamilyName=\"%s\"/>", f + 1, faces[f], faces[f]);
        FBS(&res, t);
    }
    FBS(&res, "</ofd:Fonts></ofd:Res>\n");
    OOZipSet(&z, "Doc_0/DocumentRes.xml", res.p, res.len);
    FBFree(&res);

    FB multi;
    FBInit(&multi);
    FBS(&multi, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                "<ofd:Res xmlns:ofd=\"http://www.ofdspec.org/2016\"><ofd:MultiMedias>");
    int imgId = 0;

    /* 逐页写 Content */
    FB pages;
    FBInit(&pages);

    for (int pi = 0; pi < L.n; pi++)
    {
        FB c;
        FBInit(&c);
        char t[512];
        double pw = PX2MM(L.pw), ph = PX2MM(L.ph);
        FBS(&c, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                "<ofd:Page xmlns:ofd=\"http://www.ofdspec.org/2016\">\n<ofd:Area>");
        sprintf(t, "<ofd:PhysicalBox>0 0 %.2f %.2f</ofd:PhysicalBox>", pw, ph);
        FBS(&c, t);
        FBS(&c, "</ofd:Area>\n<ofd:Content><ofd:Layer ID=\"1\">\n");

        QPage *pg = &L.pages[pi];
        int oid = 10;
        for (int li = 0; li < pg->n; li++)
        {
            QLine *ln = &pg->lines[li];
            const QPara *p = &d->paras[ln->par];
            /* 该行的文字与首个可见 run 的格式 */
            wchar_t buf[2048];
            int bn = 0;
            int sz = 12, face = 0, bold = 0, ital = 0;
            unsigned int color = 0;
            int gotfmt = 0;
            for (int k = ln->s; k < ln->e && bn < 2040; k++)
            {
                wchar_t ch = L'?';
                int kk = k;
                /* 从 run 里取第 kk 个字符 */
                int acc = 0;
                for (int ri = 0; ri < p->nrun; ri++)
                {
                    const QRun *r = &p->runs[ri];
                    if (r->kind != 0) { acc++; continue; }
                    if (kk < acc + r->len)
                    {
                        ch = r->text[kk - acc];
                        if (!gotfmt && ch != L' ' && ch != L'\t')
                        {
                            sz = r->size; face = r->face; bold = r->bold; ital = r->italic; color = r->color;
                            gotfmt = 1;
                        }
                        break;
                    }
                    acc += r->len;
                }
                if (ch == QCELL_CH) ch = L' ';
                if (ch == L'\t') ch = L' ';
                buf[bn++] = ch;
            }
            buf[bn] = 0;
            while (bn > 0 && (buf[bn - 1] == L' ' || buf[bn - 1] == 0)) bn--;
            buf[bn] = 0;
            if (bn == 0) continue;

            double y = PX2MM(ln->y);
            double h = PX2MM(ln->h);
            double x = PX2MM(ln->x0);
            double w = PX2MM(ln->w);
            double size = sz * 0.3528;   /* 磅 → mm */
            (void)bold; (void)ital;
            sprintf(t, "<ofd:TextObject ID=\"%d\" Boundary=\"%.2f %.2f %.2f %.2f\" Font=\"%d\" Size=\"%.2f\">",
                    oid++, x, y, w, h, (face >= 0 && face < 8) ? face + 1 : 1, size);
            FBS(&c, t);
            if (color)
                sprintf(t, "<ofd:FillColor Value=\"%u\"/>", (color | 0xFF000000u)),
                    FBS(&c, t);
            FBS(&c, "<ofd:TextCode X=\"0\" Y=\"0\">");
            FBXml(&c, buf);
            FBS(&c, "</ofd:TextCode></ofd:TextObject>\n");
        }

        /* 图片：本页上所有图片 run 按段落顺序摆 */
        for (int li = 0; li < pg->n; li++)
        {
            QLine *ln = &pg->lines[li];
            if (li > 0 && pg->lines[li - 1].par == ln->par) continue;   /* 每段只摆一次图 */
            const QPara *p = &d->paras[ln->par];
            for (int ri = 0; ri < p->nrun; ri++)
            {
                const QRun *r = &p->runs[ri];
                if (r->kind != 1 || !r->img || r->imglen <= 0) continue;
                const char *ext = NULL;
                const char *fmt = ImgFormat(r->img, r->imglen, &ext);
                if (!fmt) continue;
                char nm[128];
                sprintf(nm, "Doc_0/Res/Image_%d.%s", imgId + 1, ext);
                OOZipSet(&z, nm, r->img, r->imglen);
                imgId++;
                sprintf(t, "<ofd:MultiMedia ID=\"%d\" Type=\"Image\" Format=\"%s\" MediaFile=\"Res/Image_%d.%s\"/>",
                        imgId, fmt, imgId, ext);
                FBS(&multi, t);

                double x = PX2MM(ln->x0);
                double y = PX2MM(ln->y);
                double w = PX2MM(r->imgW > 0 ? r->imgW : 64);
                double h = PX2MM(r->imgH > 0 ? r->imgH : 64);
                sprintf(t, "<ofd:ImageObject ID=\"%d\" Boundary=\"%.2f %.2f %.2f %.2f\" ResourceID=\"%d\"/>\n",
                        oid++, x, y, w, h, imgId);
                FBS(&c, t);
            }
        }

        FBS(&c, "</ofd:Layer></ofd:Content></ofd:Page>\n");
        char ent[128];
        sprintf(ent, "Doc_0/Pages/Page_%d/Content.xml", pi);
        OOZipSet(&z, ent, c.p, c.len);
        FBFree(&c);

        sprintf(t, "<ofd:Page ID=\"%d\" BaseLoc=\"Pages/Page_%d/Content.xml\"/>\n", pi + 1, pi);
        FBS(&pages, t);
    }
    FBS(&multi, "</ofd:MultiMedias></ofd:Res>\n");
    OOZipSet(&z, "Doc_0/MultiMedia.xml", multi.p, multi.len);
    FBFree(&multi);

    /* Document.xml */
    FB doc;
    FBInit(&doc);
    char t2[512];
    FBS(&doc, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              "<ofd:Document xmlns:ofd=\"http://www.ofdspec.org/2016\">\n<ofd:CommonData>");
    FBS(&doc, "<ofd:MaxUnitID>999</ofd:MaxUnitID><ofd:PageArea>");
    sprintf(t2, "<ofd:PhysicalBox>0 0 %.2f %.2f</ofd:PhysicalBox>", PX2MM(L.pw), PX2MM(L.ph));
    FBS(&doc, t2);
    FBS(&doc, "</ofd:PageArea></ofd:CommonData>\n");
    FBS(&doc, "<ofd:DocumentRes>DocumentRes.xml</ofd:DocumentRes>");
    FBS(&doc, "<ofd:MultiMedia>MultiMedia.xml</ofd:MultiMedia>\n");
    FBS(&doc, "<ofd:Pages>");
    if (pages.p) FBS(&doc, pages.p);
    FBS(&doc, "</ofd:Pages></ofd:Document>\n");
    OOZipSet(&z, "Doc_0/Document.xml", doc.p, doc.len);
    FBFree(&doc);
    FBFree(&pages);

    int ok = OOZipWrite(&z, p8);
    OOZipFree(&z);
    LayoutFree(&L);
    return ok;
}

/* ---------------- 读 ---------------- */

typedef struct {
    double y, x, size;
    wchar_t *t;
} OfdTxt;

typedef struct {
    double y, x, w, h;
    char file[128];
} OfdImg;

static void CtFree(OfdTxt *a, int n)
{
    for (int i = 0; i < n; i++) free(a[i].t);
}

/* UTF-8 → 宽字符（简单版） */
static wchar_t *U8ToW(const char *s, int n)
{
    wchar_t *w = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
    if (!w) return NULL;
    int k = 0;
    for (int i = 0; i < n;)
    {
        unsigned char c = (unsigned char)s[i];
        unsigned int cp = 0;
        int use = 1;
        if (c < 0x80) cp = c;
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; use = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; use = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; use = 4; }
        for (int j = 1; j < use && i + j < n; j++)
            cp = (cp << 6) | ((unsigned char)s[i + j] & 0x3F);
        i += use;
        if (cp == '&' && i + 4 < n)
        {
            if (!strncmp(s + i, "amp;", 4)) { cp = '&'; i += 4; }
            else if (!strncmp(s + i, "lt;", 3)) { cp = '<'; i += 3; }
            else if (!strncmp(s + i, "gt;", 3)) { cp = '>'; i += 3; }
            else if (!strncmp(s + i, "quot;", 5)) { cp = '"'; i += 5; }
        }
        w[k++] = (wchar_t)cp;
    }
    w[k] = 0;
    return w;
}

static double AttrD(const char *p, const char *end, const char *key, double def)
{
    const char *q = p;
    int kn = (int)strlen(key);
    while (q && q + kn < end)
    {
        q = strstr(q, key);
        if (!q || q >= end) break;
        const char *v = q + kn;
        while (v < end && (*v == ' ' || *v == '"' || *v == '=')) v++;
        return atof(v);
    }
    return def;
}

static int CmpTxt(const void *a, const void *b)
{
    const OfdTxt *x = (const OfdTxt *)a, *y = (const OfdTxt *)b;
    if (x->y + 2 < y->y) return -1;
    if (y->y + 2 < x->y) return 1;
    if (x->x < y->x) return -1;
    if (x->x > y->x) return 1;
    return 0;
}

int OfdLoad(QDoc *d, const OFD_PATH *path)
{
    char p8[1024];
    p8[0] = 0;
    P2U8(path, p8);

    OOZip z;
    memset(&z, 0, sizeof(z));
    if (!OOZipRead(&z, p8)) return 0;

    /* 找所有页面 Content.xml，按名字排序就是页序 */
    OfdTxt *tx = NULL;
    int ntx = 0, ctx = 0;
    OfdImg *im = NULL;
    int nim = 0, cim = 0;

    for (int i = 0; i < z.n; i++)
    {
        const char *nm = z.e[i].name;
        if (!nm || !strstr(nm, "/Pages/") || !strstr(nm, "Content.xml")) continue;
        const char *xml = (const char *)z.e[i].data;
        int xl = z.e[i].len;
        if (!xml) continue;
        const char *end = xml + xl;
        const char *q = xml;
        while ((q = strstr(q, "<ofd:TextObject")) && q < end)
        {
            const char *gt = strchr(q, '>');
            if (!gt) break;
            double by = AttrD(q, gt, "Boundary=\"", 0);
            /* Boundary 是 "x y w h"，AttrD 只取第一个数，这里手工切 */
            double bx = 0, byy = 0, bw = 0, bh = 0;
            const char *bs = strstr(q, "Boundary=\"");
            if (bs) sscanf(bs + 10, "%lf %lf %lf %lf", &bx, &byy, &bw, &bh);
            double size = AttrD(q, gt, "Size=\"", 3.5);
            (void)by;
            const char *tc = strstr(gt, "<ofd:TextCode");
            const char *tce = NULL;
            if (tc)
            {
                const char *g2 = strchr(tc, '>');
                tce = g2 ? strstr(g2, "</ofd:TextCode>") : NULL;
            }
            if (tce)
            {
                const char *s0 = strchr(tc, '>') + 1;
                wchar_t *w = U8ToW(s0, (int)(tce - s0));
                if (w)
                {
                    if (ntx + 1 > ctx)
                    {
                        ctx = ctx ? ctx * 2 : 256;
                        tx = (OfdTxt *)realloc(tx, sizeof(OfdTxt) * (size_t)ctx);
                    }
                    tx[ntx].x = bx; tx[ntx].y = byy; tx[ntx].size = size;
                    tx[ntx].t = w;
                    ntx++;
                }
                q = tce + 1;
            }
            else q = gt + 1;
        }
        /* 图片对象 */
        q = xml;
        while ((q = strstr(q, "<ofd:ImageObject")) && q < end)
        {
            const char *gt = strchr(q, '>');
            if (!gt) break;
            double bx = 0, by = 0, bw = 0, bh = 0;
            const char *bs = strstr(q, "Boundary=\"");
            if (bs) sscanf(bs + 10, "%lf %lf %lf %lf", &bx, &by, &bw, &bh);
            int rid = (int)AttrD(q, gt, "ResourceID=\"", 0);
            if (rid > 0)
            {
                char key[64];
                sprintf(key, "ID=\"%d\"", rid);
                const char *mm = OOZipText(&z, "Doc_0/MultiMedia.xml", NULL);
                if (mm)
                {
                    const char *hit = strstr(mm, key);
                    const char *mf = hit ? strstr(hit, "MediaFile=\"") : NULL;
                    if (mf)
                    {
                        char rel[128];
                        int k = 0;
                        const char *v = mf + 11;
                        while (*v && *v != '"' && k < 120) rel[k++] = *v++;
                        rel[k] = 0;
                        char full[192];
                        sprintf(full, "Doc_0/%s", rel);
                        if (OOZipFind(&z, full) >= 0)
                        {
                            if (nim + 1 > cim)
                            {
                                cim = cim ? cim * 2 : 16;
                                im = (OfdImg *)realloc(im, sizeof(OfdImg) * (size_t)cim);
                            }
                            im[nim].x = bx; im[nim].y = by; im[nim].w = bw; im[nim].h = bh;
                            strncpy(im[nim].file, full, 127);
                            im[nim].file[127] = 0;
                            nim++;
                        }
                    }
                }
            }
            q = gt + 1;
        }
    }

    if (ntx == 0 && nim == 0) { OOZipFree(&z); return 0; }

    qsort(tx, (size_t)ntx, sizeof(OfdTxt), CmpTxt);

    /* 页高按 297mm 估；每页起点从 y 最大的换页推断。这里简化：全按 mm 坐标，
       页内 y 重新起算：遇到 y 突然回到很小就换页。 */
    int pageBase = 0;
    double lastY = -1e9;
    double pageH = 297.0;
    (void)pageH;
    {
        const char *dx = OOZipText(&z, "Doc_0/Document.xml", NULL);
        if (dx)
        {
            const char *pb = strstr(dx, "<ofd:PhysicalBox>");
            if (pb)
            {
                double a = 0, b = 0, c2 = 0, d2 = 0;
                if (sscanf(pb + 18, "%lf %lf %lf %lf", &a, &b, &c2, &d2) == 4 && d2 > 10) pageH = d2;
            }
        }
    }

    for (int i = 0; i < ntx; i++)
    {
        if (tx[i].y + 5 < lastY)
        {
            pageBase++;
            lastY = -1e9;
        }
        if (tx[i].y > lastY) lastY = tx[i].y;
        (void)pageBase;
    }

    /* 按 y 聚类成行（容差 3mm），每行一个段落 */
    int i = 0;
    while (i < ntx)
    {
        int j = i;
        double y0 = tx[i].y;
        while (j < ntx && tx[j].y < y0 + 3.0) j++;
        /* 行内按 x 排（已经排好，但重排更稳） */
        for (int a = i; a < j; a++)
            for (int b2 = a + 1; b2 < j; b2++)
                if (tx[b2].x < tx[a].x) { OfdTxt t = tx[a]; tx[a] = tx[b2]; tx[b2] = t; }

        if (i > 0) QDocSplitPara(d);
        int ptsz = (int)(tx[i].size / 0.3528 + 0.5);
        if (ptsz < 4) ptsz = 12;
        for (int a = i; a < j; a++)
        {
            if (tx[a].t) QDocInsert(d, tx[a].t, (int)wcslen(tx[a].t), ptsz, 0, 0);
        }
        i = j;
    }

    /* 图片：单独成段放在最后，保证能看到 */
    for (int k = 0; k < nim; k++)
    {
        int len = 0;
        unsigned char *px = OOZipGet(&z, im[k].file, &len);
        if (!px) continue;
        QDocSplitPara(d);
        QDocInsertImageBytes(d, px, len, (int)(im[k].w / 0.2646), (int)(im[k].h / 0.2646));
        free(px);
    }

    CtFree(tx, ntx);
    free(tx);
    free(im);
    OOZipFree(&z);
    return 1;
}
