/*
 * docx.c - DOCX 读取（只读，不写）
 *
 *   DOCX 就是一个 zip，里面 word/document.xml 是正文。
 *   这里不引 zlib、不引 libxml2：
 *     · zip：解析中央目录，取 document.xml 的压缩数据
 *     · 解压：自己写的 INFLATE（RFC1951，存储块 + 固定/动态哈夫曼）
 *     · XML：只认我们关心的标签（p / r / t / tab / br / tbl / tr / tc / gridSpan / jc / sz / b / u）
 *   表格映射到内核既有模型：一行 = 一个段落，格与格之间放 QCELL_CH。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "qdoc.h"
#include "oozip.h"

/* ---------------- 内存缓冲 ---------------- */

typedef struct {
    unsigned char *p;
    int n, cap;
} Buf;

static int BufPut(Buf *b, const void *src, int n)
{
    if (b->n + n > b->cap)
    {
        int nc = b->cap ? b->cap * 2 : 4096;
        while (nc < b->n + n) nc *= 2;
        unsigned char *np = (unsigned char *)realloc(b->p, (size_t)nc);
        if (!np) return 0;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, src, (size_t)n);
    b->n += n;
    return 1;
}

static int BufPutC(Buf *b, unsigned char c) { return BufPut(b, &c, 1); }

/* ---------------- INFLATE ---------------- */

typedef struct {
    const unsigned char *in;
    int n, pos;
    unsigned bitbuf;
    int bitcnt;
} Bits;

static int GetBit(Bits *b)
{
    if (b->bitcnt == 0)
    {
        if (b->pos >= b->n) return -1;
        b->bitbuf = b->in[b->pos++];
        b->bitcnt = 8;
    }
    int v = b->bitbuf & 1;
    b->bitbuf >>= 1;
    b->bitcnt--;
    return v;
}

static int GetBits(Bits *b, int k)
{
    int v = 0;
    for (int i = 0; i < k; i++)
    {
        int t = GetBit(b);
        if (t < 0) return -1;
        v |= (t << i);
    }
    return v;
}

typedef struct {
    short count[16];
    short sym[288];
} Huff;

static void HuffBuild(Huff *h, const unsigned char *len, int n)
{
    for (int i = 0; i < 16; i++) h->count[i] = 0;
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    short offs[16];
    offs[0] = 0;
    for (int i = 1; i < 16; i++) offs[i] = (short)(offs[i - 1] + h->count[i - 1]);
    for (int i = 0; i < n; i++)
        if (len[i]) h->sym[offs[len[i]]++] = (short)i;
}

/* 返回符号；-1 表示数据不对 */
static int HuffDecode(Bits *b, const Huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++)
    {
        int bit = GetBit(b);
        if (bit < 0) return -1;
        code |= bit;
        int cnt = h->count[len];
        if (code - first < cnt) return h->sym[index + (code - first)];
        index += cnt;
        first += cnt;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static const short LBASE[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const short LEXT[29]  = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const short DBASE[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                 8193, 12289, 16385, 24577 };
static const short DEXT[30]  = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static int Inflate(const unsigned char *src, int sn, Buf *out, int maxOut)
{
    Bits b;
    memset(&b, 0, sizeof(b));
    b.in = src;
    b.n = sn;

    int last = 0;
    while (!last)
    {
        last = GetBit(&b);
        int type = GetBits(&b, 2);
        if (last < 0 || type < 0) return 0;

        if (type == 0)
        {
            b.bitcnt = 0;
            if (b.pos + 4 > b.n) return 0;
            int len = b.in[b.pos] | (b.in[b.pos + 1] << 8);
            b.pos += 4;
            if (b.pos + len > b.n) return 0;
            if (!BufPut(out, b.in + b.pos, len)) return 0;
            b.pos += len;
            if (out->n > maxOut) return 0;
            continue;
        }
        if (type == 3) return 0;

        Huff lit, dist;
        if (type == 1)
        {
            unsigned char l[288];
            int i = 0;
            for (; i < 144; i++) l[i] = 8;
            for (; i < 256; i++) l[i] = 9;
            for (; i < 280; i++) l[i] = 7;
            for (; i < 288; i++) l[i] = 8;
            HuffBuild(&lit, l, 288);
            for (i = 0; i < 30; i++) l[i] = 5;
            HuffBuild(&dist, l, 30);
        }
        else
        {
            int hlit = GetBits(&b, 5);
            int hdist = GetBits(&b, 5);
            int hclen = GetBits(&b, 4);
            if (hlit < 0 || hdist < 0 || hclen < 0) return 0;
            hlit += 257;
            hdist += 1;
            hclen += 4;
            if (hlit > 286 || hdist > 30) return 0;

            static const unsigned char ord[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5,
                                                   11, 4, 12, 3, 13, 2, 14, 1, 15 };
            unsigned char cl[19];
            memset(cl, 0, sizeof(cl));
            for (int i = 0; i < hclen; i++)
            {
                int v = GetBits(&b, 3);
                if (v < 0) return 0;
                cl[ord[i]] = (unsigned char)v;
            }
            Huff ch;
            HuffBuild(&ch, cl, 19);

            unsigned char lens[320];
            int i = 0;
            while (i < hlit + hdist)
            {
                int sym = HuffDecode(&b, &ch);
                if (sym < 0) return 0;
                if (sym < 16) { lens[i++] = (unsigned char)sym; continue; }
                int rep = 0, val = 0;
                if (sym == 16)
                {
                    if (i == 0) return 0;
                    val = lens[i - 1];
                    rep = GetBits(&b, 2);
                    if (rep < 0) return 0;
                    rep += 3;
                }
                else if (sym == 17) { rep = GetBits(&b, 3); if (rep < 0) return 0; rep += 3; }
                else { rep = GetBits(&b, 7); if (rep < 0) return 0; rep += 11; }
                while (rep-- > 0 && i < hlit + hdist) lens[i++] = (unsigned char)val;
            }
            HuffBuild(&lit, lens, hlit);
            HuffBuild(&dist, lens + hlit, hdist);
        }

        for (;;)
        {
            int sym = HuffDecode(&b, &lit);
            if (sym < 0) return 0;
            if (sym < 256)
            {
                if (!BufPutC(out, (unsigned char)sym)) return 0;
                if (out->n > maxOut) return 0;
                continue;
            }
            if (sym == 256) break;
            sym -= 257;
            if (sym >= 29) return 0;
            int len = LBASE[sym] + GetBits(&b, LEXT[sym]);
            int dsym = HuffDecode(&b, &dist);
            if (dsym < 0 || dsym >= 30) return 0;
            int d = DBASE[dsym] + GetBits(&b, DEXT[dsym]);
            if (len < 0 || d <= 0 || d > out->n) return 0;
            for (int k = 0; k < len; k++)
            {
                unsigned char c = out->p[out->n - d];
                if (!BufPutC(out, c)) return 0;
            }
            if (out->n > maxOut) return 0;
        }
    }
    return 1;
}

/* ---------------- ZIP ---------------- */

static unsigned Rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}
static unsigned Rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }

/* 从 zip 里取一个文件，成功返回解压后的数据（malloc）与长度 */
static OOZip *g_dxc = NULL;   /* 当前打开的包（新 zip 库），ZipGet 优先走它 */

static unsigned char *ZipGet(const unsigned char *zip, int zn, const char *want, int *outLen)
{
    *outLen = 0;
    if (g_dxc)
    {
        unsigned char *q = OOZipGet(g_dxc, want, outLen);
        if (q && *outLen > 0) return q;
        free(q);
        *outLen = 0;
    }
    if (!zip || zn < 22) return NULL;

    /* 找中央目录结束记录（可能带注释，从尾部往前找） */
    int eocd = -1;
    for (int i = zn - 22; i >= 0 && i > zn - 66000; i--)
        if (zip[i] == 'P' && zip[i + 1] == 'K' && zip[i + 2] == 5 && zip[i + 3] == 6) { eocd = i; break; }
    if (eocd < 0) return NULL;

    unsigned total = Rd16(zip + eocd + 10);
    unsigned cdoff = Rd32(zip + eocd + 16);
    if (cdoff >= (unsigned)zn) return NULL;

    const unsigned char *p = zip + cdoff;
    const unsigned char *end = zip + zn;
    for (unsigned i = 0; i < total && p + 46 <= end; i++)
    {
        if (!(p[0] == 'P' && p[1] == 'K' && p[2] == 1 && p[3] == 2)) break;
        int method = (int)Rd16(p + 10);
        unsigned csize = Rd32(p + 20);
        unsigned usize = Rd32(p + 24);
        int nlen = (int)Rd16(p + 28);
        int elen = (int)Rd16(p + 30);
        int clen = (int)Rd16(p + 32);
        unsigned lho = Rd32(p + 42);
        const char *name = (const char *)(p + 46);

        if ((int)strlen(want) == nlen && memcmp(name, want, (size_t)nlen) == 0)
        {
            if (lho + 30 > (unsigned)zn) return NULL;
            const unsigned char *lh = zip + lho;
            int lnlen = (int)Rd16(lh + 26);
            int lelen = (int)Rd16(lh + 28);
            const unsigned char *data = lh + 30 + lnlen + lelen;
            if (data + csize > end) return NULL;

            if (method == 0)
            {
                unsigned char *o = (unsigned char *)malloc(csize + 1);
                if (!o) return NULL;
                memcpy(o, data, csize);
                *outLen = (int)csize;
                return o;
            }
            if (method != 8) return NULL;

            Buf out;
            memset(&out, 0, sizeof(out));
            int limit = (int)(usize ? usize : 64u * 1024u * 1024u);
            if (limit > 200 * 1024 * 1024) limit = 200 * 1024 * 1024;
            if (!Inflate(data, (int)csize, &out, limit)) { free(out.p); return NULL; }
            *outLen = out.n;
            return out.p;
        }
        p += 46 + nlen + elen + clen;
    }
    return NULL;
}

/* ---------------- 一个小 XML 扫描器 ---------------- */

typedef struct {
    const char *s;      /* UTF-8 文本 */
    int n, i;
} Xm;

static int XmEof(const Xm *x) { return x->i >= x->n; }

/* 找下一个 "<tag" 或 "</tag"，返回 0=找不到 1=开标签 2=闭标签 3=自闭合 */
static int XmNextTag(Xm *x, char *name, int cap, int *selfClose)
{
    while (x->i < x->n)
    {
        if (x->s[x->i] != '<') { x->i++; continue; }
        int i = x->i + 1;
        int close = 0;
        if (i < x->n && x->s[i] == '/') { close = 1; i++; }
        if (i < x->n && (x->s[i] == '?' || x->s[i] == '!'))
        {
            /* 跳过 <?xml ...?> 与 <!-- ... --> */
            while (i < x->n && x->s[i] != '>') i++;
            x->i = i + 1;
            continue;
        }
        int k = 0;
        while (i < x->n && x->s[i] != '>' && x->s[i] != ' ' && x->s[i] != '/')
        {
            if (k < cap - 1) name[k++] = x->s[i];
            i++;
        }
        name[k] = 0;
        int sc = 0;
        while (i < x->n && x->s[i] != '>')
        {
            if (x->s[i] == '/') sc = 1;
            i++;
        }
        x->i = i + 1;
        if (selfClose) *selfClose = sc;
        return close ? 2 : 1;
    }
    return 0;
}

/* 从开标签里取属性值；找不到返回 0 */
static int XmAttr(const char *tagText, int len, const char *attr, char *val, int cap)
{
    int alen = (int)strlen(attr);
    for (int i = 0; i + alen < len; i++)
    {
        if (memcmp(tagText + i, attr, (size_t)alen) != 0) continue;
        int j = i + alen;
        while (j < len && (tagText[j] == ' ' || tagText[j] == '=')) j++;
        if (j >= len || tagText[j] != '"') continue;
        j++;
        int k = 0;
        while (j < len && tagText[j] != '"' && k < cap - 1) val[k++] = tagText[j++];
        val[k] = 0;
        return 1;
    }
    return 0;
}

static wchar_t *Utf8ToW(const char *s, int n, int *wn)
{
    int len = MultiByteToWideChar(CP_UTF8, 0, s, n, NULL, 0);
    if (len <= 0) { *wn = 0; return NULL; }
    wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(len + 1));
    if (!w) { *wn = 0; return NULL; }
    MultiByteToWideChar(CP_UTF8, 0, s, n, w, len);
    w[0] = w[0];
    *wn = len;
    return w;
}

/* 取 <xxx ...> 整段文本（含属性），返回长度 */
static int TagBody(Xm *x, int start, char *out, int cap)
{
    int i = start;
    while (i < x->n && x->s[i] != '>') i++;
    int len = i - start;
    if (len > cap - 1) len = cap - 1;
    memcpy(out, x->s + start, (size_t)len);
    out[len] = 0;
    return len;
}

/* ---------------- 正文解析 ---------------- */

typedef struct {
    QDoc *d;
    int tbl;          /* 当前表号，-1 不在表里 */
    int cols, rows;
    int cell;         /* 当前行第几格（从 0 开始） */
    int curPar;       /* 当前表格行段落号 */
    int size, bold, under, align;
    int italic, vert, face;       /* 1.2 */
    unsigned int color;           /* 1.2 */
    wchar_t row[4096];    /* 当前行累积：格与格之间 QCELL_CH */
    int rowLen;
    int rowDirty;
    int skipCell;     /* gridSpan 后要跳过的格数 */
    int rowExtra;     /* 本行被合并吃掉的列数 */
    int firstPara;    /* 文档第一个段落不拆，直接用已有的空段 */
    unsigned char *zip;   /* 整个 zip 内容，取 media 用 */
    int zsz;
    int extW, extH;   /* 最近一个 <wp:extent> 的像素尺寸 */
    /* 表格行里读到的图片：先在 row 里占一个 QIMG_CH，行收尾时再贴回 run */
    unsigned char *pimg[16];
    int pimgLen[16], pimgW[16], pimgH[16];
    int npimg;
    int rev;          /* 3.2：正在读的 run 是否处在 w:ins / w:del 里（0/1/2） */
} Ctx;

/* 3.2：批注 id → 段落号（从 w:commentRangeStart 记下来） */
static int g_cmtPar[1024];

/* ---------- rels：r:id -> 包内部件路径 ---------- */
typedef struct { char id[16]; char target[300]; } Rel;

static Rel g_rel[128];
static int g_nrel = 0;
static unsigned char *g_docxZip = NULL;
static int g_docxZipN = 0;

static void ReadRels(unsigned char *zip, int zsz)
{
    g_nrel = 0;
    int rn = 0;
    unsigned char *x = ZipGet(zip, zsz, "word/_rels/document.xml.rels", &rn);
    if (!x || rn <= 0) { free(x); return; }
    const char *s = (const char *)x;
    int i = 0;
    while (i < rn - 12 && g_nrel < 128)
    {
        const char *p = NULL;
        for (int k = i; k + 15 < rn; k++)
            if (!memcmp(s + k, "<Relationship ", 14)) { p = s + k; break; }
        if (!p) break;
        const char *e = (const char *)memchr(p, '>', (size_t)(rn - (int)(p - s)));
        if (!e) break;
        int bl = (int)(e - p) + 1;
        char body[600];
        if (bl > (int)sizeof(body) - 1) bl = (int)sizeof(body) - 1;
        memcpy(body, p, (size_t)bl);
        body[bl] = 0;
        char id[32] = "", tg[300] = "";
        if (XmAttr(body, bl, "Id", id, sizeof(id)) && XmAttr(body, bl, "Target", tg, sizeof(tg)))
        {
            strncpy(g_rel[g_nrel].id, id, sizeof(g_rel[g_nrel].id) - 1);
            strncpy(g_rel[g_nrel].target, tg, sizeof(g_rel[g_nrel].target) - 1);
            g_nrel++;
        }
        i = (int)(e - s) + 1;
    }
    free(x);
}

/* 图片 run：段落里独占一段（表格里一行就是一段，不能再拆，直接塞进当前格末尾） */
static void AppendImageRel(Ctx *c, const char *rid)
{
    QDoc *d = c->d;
    const char *tg = NULL;
    for (int i = 0; i < g_nrel; i++)
        if (!strcmp(g_rel[i].id, rid)) { tg = g_rel[i].target; break; }
    if (!tg || !*tg) return;

    char full[400];
    if (tg[0] == '/') snprintf(full, sizeof(full), "%s", tg + 1);
    else snprintf(full, sizeof(full), "word/%s", tg);

    int in = 0;
    unsigned char *img = ZipGet(c->zip, c->zsz, full, &in);
    if (!img || in <= 0) { free(img); return; }

    int w = c->extW > 0 ? c->extW : 200;
    int h = c->extH > 0 ? c->extH : 150;

    if (c->tbl >= 0)
    {
        /* 表格里：正文缓冲是 c->row，段落 run 会被整行重写，
         * 所以这里只放一个占位字符，图片本体挂到 Ctx 上，FlushRow 时贴回 */
        if (c->rowLen >= 4000 || c->npimg >= 16) { free(img); return; }
        c->row[c->rowLen++] = QIMG_CH;
        c->rowDirty = 1;
        c->pimg[c->npimg] = img;
        c->pimgLen[c->npimg] = in;
        c->pimgW[c->npimg] = w;
        c->pimgH[c->npimg] = h;
        c->npimg++;
        return;
    }

    if (d->paras[d->npar - 1].len > 0) { d->pos = d->anchor = QDocTotal(d); QDocSplitPara(d); }
    QPara *qp = &d->paras[d->npar - 1];
    if (qp->nrun == qp->caprun)
    {
        int nc = qp->caprun ? qp->caprun * 2 : 4;
        QRun *nr = (QRun *)realloc(qp->runs, sizeof(QRun) * (size_t)nc);
        if (!nr) { free(img); return; }
        qp->runs = nr;
        qp->caprun = nc;
    }
    QRun *r = &qp->runs[qp->nrun++];
    memset(r, 0, sizeof(*r));
    r->kind = 1;
    r->img = img;
    r->imglen = in;
    r->imgW = w;
    r->imgH = h;
    r->size = c->size > 0 ? c->size : 12;
    qp->len += 1;                                /* 图片在段落里占一个位 */
}

/* 页眉 / 页脚：只取纯文本，压进 d->header / d->footer */
static void ReadHeaderFooter(QDoc *d, unsigned char *zip, int zsz, const char *name, wchar_t *out, int cap)
{
    int n = 0;
    unsigned char *x = ZipGet(zip, zsz, name, &n);
    if (!x || n <= 0) { free(x); return; }
    const char *s = (const char *)x;
    int o = 0;
    for (int i = 0; i + 3 < n; i++)
    {
        if (!memcmp(s + i, "<w:t", 4) && (s[i + 4] == '>' || s[i + 4] == ' '))
        {
            i += 4;
            while (i < n && s[i] != '>') i++;
            i++;
            int ts = i;
            while (i < n && memcmp(s + i, "</w:t", 5) != 0) i++;
            int wn = 0;
            wchar_t *w = Utf8ToW(s + ts, i - ts, &wn);
            if (w)
            {
                for (int k = 0; k < wn && o < cap - 1; k++) out[o++] = w[k];
                free(w);
            }
        }
    }
    out[o] = 0;
    free(x);
}

/* 段落里第 cell 格的内容末尾（偏移） */
static int CellEnd(QDoc *d, int par, int cell)
{
    if (par < 0 || par >= d->npar) return 0;
    QPara *p = &d->paras[par];
    int acc = 0, idx = 0;
    for (int r = 0; r < p->nrun; r++)
    {
        for (int k = 0; k < p->runs[r].len; k++)
        {
            if (p->runs[r].text[k] == QCELL_CH)
            {
                if (idx == cell) return acc;
                idx++;
            }
            acc++;
        }
    }
    return acc;
}

static int CountCellSep(QDoc *d, int par)
{
    if (par < 0 || par >= d->npar) return 0;
    QPara *p = &d->paras[par];
    int idx = 0;
    for (int r = 0; r < p->nrun; r++)
        for (int k = 0; k < p->runs[r].len; k++)
            if (p->runs[r].text[k] == QCELL_CH) idx++;
    return idx;
}

static void AppendAt(QDoc *d, int par, const wchar_t *s, int n)
{
    if (par >= 0 && par < d->npar)
        d->pos = d->anchor = QDocOffset(d, par, d->paras[par].len);
    for (int i = 0; i < n; i++) QDocAppendChar(d, s[i]);
}

/* 列表：numId → 1 项目符号 / 2 编号（读 numbering.xml 判断 numFmt） */
static int g_numb[4096];

static void ReadNumbering(unsigned char *zip, int zsz)
{
    static unsigned char absB[4096];
    memset(g_numb, 0, sizeof(g_numb));
    memset(absB, 0, sizeof(absB));

    int n = 0;
    unsigned char *x = ZipGet(zip, zsz, "word/numbering.xml", &n);
    if (!x || n <= 0) { free(x); return; }
    const char *s = (const char *)x;
    const char *p = s;

    /* 第一遍：abstractNum 里有没有 bullet */
    while ((p = strstr(p, "<w:abstractNum ")) != NULL)
    {
        char body[320], v[32];
        int e = (int)(strchr(p, '>') ? (strchr(p, '>') - p) : 0);
        if (e <= 0 || e >= (int)sizeof(body)) { p += 14; continue; }
        memcpy(body, p, (size_t)e + 1);
        body[e + 1] = 0;
        int aid = -1;
        if (XmAttr(body, e + 1, "w:abstractNumId", v, sizeof(v))) aid = atoi(v);
        const char *end = strstr(p, "</w:abstractNum>");
        if (aid >= 0 && aid < 4096 && end)
        {
            const char *f = p;
            while ((f = strstr(f, "<w:numFmt")) != NULL && f < end)
            {
                char b2[220], v2[32];
                const char *g2 = strchr(f, '>');
                int e2 = g2 ? (int)(g2 - f) : 0;
                if (e2 > 0 && e2 < (int)sizeof(b2) - 1)
                {
                    memcpy(b2, f, (size_t)e2 + 1);
                    b2[e2 + 1] = 0;
                    if (XmAttr(b2, e2 + 1, "w:val", v2, sizeof(v2)) && !strcmp(v2, "bullet"))
                    {
                        absB[aid] = 1;
                        break;
                    }
                }
                f++;
            }
        }
        p += 14;
    }

    /* 第二遍：num → abstractNumId */
    p = s;
    while ((p = strstr(p, "<w:num ")) != NULL)
    {
        char body[320], v[32];
        int e = (int)(strchr(p, '>') ? (strchr(p, '>') - p) : 0);
        if (e <= 0 || e >= (int)sizeof(body)) { p += 7; continue; }
        memcpy(body, p, (size_t)e + 1);
        body[e + 1] = 0;
        int nid = -1;
        if (XmAttr(body, e + 1, "w:numId", v, sizeof(v))) nid = atoi(v);
        const char *end = strstr(p, "</w:num>");
        const char *ab = strstr(p, "<w:abstractNumId");
        if (nid > 0 && nid < 4096 && ab && (!end || ab < end))
        {
            char b2[220], v2[32];
            const char *g2 = strchr(ab, '>');
            int e2 = g2 ? (int)(g2 - ab) : 0;
            if (e2 > 0 && e2 < (int)sizeof(b2) - 1)
            {
                memcpy(b2, ab, (size_t)e2 + 1);
                b2[e2 + 1] = 0;
                if (XmAttr(b2, e2 + 1, "w:val", v2, sizeof(v2)))
                {
                    int aid = atoi(v2);
                    g_numb[nid] = (aid >= 0 && aid < 4096 && absB[aid]) ? 1 : 2;
                }
            }
        }
        p += 7;
    }
    free(x);
}

static void AppendText(Ctx *c, const char *s, int n)
{
    int wn = 0;
    wchar_t *w = Utf8ToW(s, n, &wn);
    if (!w) return;
    QDoc *d = c->d;
    d->curSize = c->size;
    d->curBold = c->bold;
    d->curUnder = c->under;
    d->curItalic = c->italic;
    d->curVert = c->vert;
    d->curFace = c->face;
    d->curColor = c->color;
    if (c->tbl >= 0)
    {
        for (int i = 0; i < wn && c->rowLen < 4000; i++) c->row[c->rowLen++] = w[i];
        if (wn > 0) c->rowDirty = 1;
    }
    else
    {
        int off0 = QDocTotal(d);
        d->pos = d->anchor = QDocTotal(d);
        for (int i = 0; i < wn; i++) QDocAppendChar(d, w[i]);
        if (c->rev) QDocSetRevRange(d, off0, QDocTotal(d), c->rev);   /* 3.2：保住修订标记 */
    }
    free(w);
}

/* 正文新段落 */
static void NewPara(Ctx *c)
{
    QDoc *d = c->d;
    if (c->firstPara) { c->firstPara = 0; d->paras[0].align = c->align; return; }
    d->pos = d->anchor = QDocTotal(d);
    QDocSplitPara(d);
    d->paras[d->npar - 1].align = c->align;
}

static void TableStart(Ctx *c, int cols)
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
    if (cols < 1) cols = 1;
    if (cols > QTBL_MAXCOL) cols = QTBL_MAXCOL;
    d->tbls[t].cols = cols;

    int w = (d->pw > 0 ? d->pw : PAGE_W) - d->ml - d->mr;
    for (int i = 0; i < cols; i++) d->tbls[t].colw[i] = w / cols;

    c->tbl = t;
    c->cols = cols;
    c->rows = 0;
    c->cell = 0;

    /* 表从新段落开始：先断一段，再把它变成第一行 */
    d->pos = d->anchor = QDocTotal(d);
    QDocSplitPara(d);
    int p = d->npar - 1;
    QPara *qp = &d->paras[p];
    qp->inTable = 1;
    qp->tbl = t;
    qp->row = c->rows++;
    d->tbls[t].rows = c->rows;
    c->curPar = p;
    c->rowLen = 0;
    c->rowDirty = 0;
    c->skipCell = 0;
    c->rowExtra = 0;
}

static void TableRow(Ctx *c)
{
    QDoc *d = c->d;
    if (c->tbl < 0) return;
    int np = QDocTableAddRow(d, c->curPar);
    if (np < 0) return;
    c->curPar = np;
    c->rows++;
    c->cell = 0;
    c->rowLen = 0;
    d->tbls[c->tbl].rows = c->rows;
}

/* 把段落里 QIMG_CH 占位换成真正的图片 run（表格单行插图用） */
static void AttachRowImages(QDoc *d, int par, Ctx *c)
{
    if (c->npimg <= 0) return;
    if (par < 0 || par >= d->npar) { for (int i = 0; i < c->npimg; i++) free(c->pimg[i]); c->npimg = 0; return; }
    QPara *qp = &d->paras[par];
    int cnt = 0;
    for (int i = 0; i < qp->nrun; i++)
        if (qp->runs[i].kind == 0 && qp->runs[i].text)
            for (int j = 0; j < qp->runs[i].len; j++)
                if (qp->runs[i].text[j] == QIMG_CH) cnt++;
    if (cnt <= 0) { for (int i = 0; i < c->npimg; i++) free(c->pimg[i]); c->npimg = 0; return; }
    if (cnt > c->npimg) cnt = c->npimg;

    QRun *nr = (QRun *)malloc(sizeof(QRun) * (size_t)(qp->nrun + cnt + 2));
    if (!nr) { for (int i = 0; i < c->npimg; i++) free(c->pimg[i]); c->npimg = 0; return; }

    int nn = 0, pi = 0;
    for (int i = 0; i < qp->nrun; i++)
    {
        QRun *r = &qp->runs[i];
        if (r->kind != 0 || !r->text) { nr[nn++] = *r; continue; }
        int st = 0;
        for (int j = 0; j <= r->len; j++)
        {
            if (j != r->len && r->text[j] != QIMG_CH) continue;
            int seg = j - st;
            if (seg > 0)
            {
                QRun t = *r;
                t.text = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(seg + 1));
                if (t.text)
                {
                    memcpy(t.text, r->text + st, sizeof(wchar_t) * (size_t)seg);
                    t.text[seg] = 0;
                    t.len = seg;
                    t.cap = seg + 1;
                    nr[nn++] = t;
                }
            }
            if (j < r->len && pi < cnt)
            {
                QRun t;
                memset(&t, 0, sizeof(t));
                t.text = (wchar_t *)malloc(sizeof(wchar_t) * 2);
                if (t.text) { t.text[0] = QIMG_CH; t.text[1] = 0; }
                t.len = 1;
                t.cap = 2;
                t.size = r->size;
                t.kind = 1;
                t.img = c->pimg[pi];
                t.imglen = c->pimgLen[pi];
                t.imgW = c->pimgW[pi];
                t.imgH = c->pimgH[pi];
                nr[nn++] = t;
                pi++;
            }
            st = j + 1;
        }
        free(r->text);
    }
    free(qp->runs);
    qp->runs = nr;
    qp->nrun = nn;
    qp->caprun = nn + 2;

    for (int i = pi; i < c->npimg; i++) free(c->pimg[i]);
    c->npimg = 0;
}

/* 一行收尾：把缓冲写进表格行段落，格数不足就补齐分隔符 */
static void FlushRow(Ctx *c)
{
    if (c->tbl < 0 || c->curPar < 0 || c->curPar >= c->d->npar) return;
    if (!c->rowDirty) return;
    c->rowDirty = 0;
    QDoc *d = c->d;
    d->curSize = c->size > 0 ? c->size : 12;
    d->curBold = c->bold ? 1 : 0;
    d->curUnder = c->under ? 1 : 0;
    d->curItalic = c->italic;
    d->curVert = c->vert;
    d->curFace = c->face;
    d->curColor = c->color;

    int cols = d->tbls[c->tbl].cols;
    int need = cols - 1 - c->rowExtra;
    if (need < 0) need = 0;
    int sep = 0;
    for (int i = 0; i < c->rowLen; i++) if (c->row[i] == QCELL_CH) sep++;
    while (sep < need && c->rowLen < 4000) { c->row[c->rowLen++] = QCELL_CH; sep++; }

    QDocRowSetText(d, c->curPar, c->row, c->rowLen);
    AttachRowImages(d, c->curPar, c);
    c->rowLen = 0;
    c->rowDirty = 0;
    c->skipCell = 0;
    c->rowExtra = 0;
}

/* 表格结束后要有一个普通段落接着写正文：表行不能 SplitParagraph，
 * 这里临时摘掉最后一行表格标记再拆，拆完恢复 */
static void ParaAfterTable(Ctx *c)
{
    QDoc *d = c->d;
    if (c->curPar < 0 || c->curPar >= d->npar) { c->tbl = -1; return; }
    int last = QDocTableEnd(d, c->curPar);
    int si = d->paras[last].inTable, st = d->paras[last].tbl, sr = d->paras[last].row;
    d->paras[last].inTable = 0;
    d->pos = d->anchor = QDocOffset(d, last, d->paras[last].len);
    QDocSplitPara(d);
    d->paras[last].inTable = si;
    d->paras[last].tbl = st;
    d->paras[last].row = sr;
    int np = last + 1;
    d->paras[np].inTable = 0;
    d->paras[np].tbl = -1;
    d->paras[np].row = 0;
    c->tbl = -1;
    c->cols = c->rows = 0;
    c->cell = 0;
    c->curPar = np;
}

static void ParseDocXml(QDoc *d, const char *xml, int n)
{
    Xm x;
    x.s = xml;
    x.n = n;
    x.i = 0;
    for (int i = 0; i < 1024; i++) g_cmtPar[i] = -1;

    Ctx c;
    memset(&c, 0, sizeof(c));
    c.d = d;
    c.tbl = -1;
    c.size = 12;
    c.firstPara = 1;
    c.zip = g_docxZip;
    c.zsz = g_docxZipN;
    c.extW = 0;
    c.extH = 0;

    QDocClear(d);
    d->paras[0].align = 0;

    int tableCols = 0;
    int inTable = 0;

    char name[64];
    int sc = 0;
    while (!XmEof(&x))
    {
        int start = x.i;
        int kind = XmNextTag(&x, name, sizeof(name), &sc);
        if (!kind) break;

        if (kind == 1)
        {
            if (!strcmp(name, "w:tbl")) { inTable = 1; tableCols = 0; }
            else if (!strcmp(name, "w:gridCol") && inTable)
            {
                tableCols++;
            }
            else if (!strcmp(name, "w:tr") && inTable)
            {
                if (c.tbl < 0) TableStart(&c, tableCols > 0 ? tableCols : 1);
                else TableRow(&c);
            }
            else if (!strcmp(name, "w:tc") && inTable)
            {
                if (c.skipCell > 0) c.skipCell--;
                else if (c.cell > 0 && c.rowLen < 4000) c.row[c.rowLen++] = QCELL_CH;
                c.cell++;
                c.rowDirty = 1;
            }
            else if (!strcmp(name, "w:gridSpan") && inTable)
            {
                char body[256], v[32];
                int bl = TagBody(&x, start + 1, body, sizeof(body));
                if (XmAttr(body, bl, "w:val", v, sizeof(v)))
                {
                    int span = atoi(v);
                    if (span > 1 && c.curPar >= 0 && c.curPar < d->npar)
                    {
                        if (span > c.cols) span = c.cols;
                        int idx = c.cell - 1;
                        if (idx >= 0 && idx < QTBL_MAXCOL)
                            d->paras[c.curPar].cspan[idx] = (unsigned char)span;
                        c.skipCell = span - 1;
                        c.rowExtra += span - 1;
                    }
                }
            }
            else if (!strcmp(name, "w:p"))
            {
                c.align = 0;
                if (!inTable) NewPara(&c);
            }
            else if (!strcmp(name, "w:numId"))
            {
                char body[256], v[32];
                int bl = TagBody(&x, start + 1, body, sizeof(body));
                if (XmAttr(body, bl, "w:val", v, sizeof(v)) && c.tbl < 0)
                {
                    int id = atoi(v);
                    if (id > 0 && id < 4096 && d->npar > 0)
                        d->paras[d->npar - 1].list = g_numb[id] ? g_numb[id] : 2;
                }
            }
            else if (!strcmp(name, "w:jc"))
            {
                char body[256], v[32];
                int bl = TagBody(&x, start + 1, body, sizeof(body));
                if (XmAttr(body, bl, "w:val", v, sizeof(v)))
                    c.align = !strcmp(v, "center") ? 1 : (!strcmp(v, "right") ? 2 : 0);
            }
            else if (!strcmp(name, "w:sz"))
            {
                char body[256], v[32];
                int bl = TagBody(&x, start + 1, body, sizeof(body));
                if (XmAttr(body, bl, "w:val", v, sizeof(v)))
                {
                    int half = atoi(v);
                    if (half >= 16 && half <= 200) c.size = half / 2;
                }
            }
            else if (!strcmp(name, "w:b")) c.bold = 1;
            else if (!strcmp(name, "w:u")) c.under = 1;
            else if (!strcmp(name, "w:i")) c.italic = 1;
            else if (!strcmp(name, "w:color"))
            {
                char body[128], v[32];
                int bl = TagBody(&x, start + 1, body, sizeof(body));
                if (XmAttr(body, bl, "w:val", v, sizeof(v)) && strcmp(v, "auto"))
                    c.color = (unsigned int)strtoul(v, NULL, 16) & 0xFFFFFFu;
            }
            else if (!strcmp(name, "w:vertAlign"))
            {
                char body[128], v[32];
                int bl = TagBody(&x, start + 1, body, sizeof(body));
                if (XmAttr(body, bl, "w:val", v, sizeof(v)))
                {
                    if (!strcmp(v, "superscript")) c.vert = 1;
                    else if (!strcmp(v, "subscript")) c.vert = -1;
                    else c.vert = 0;
                }
            }
            else if (!strcmp(name, "w:rFonts"))
            {
                char body[256], v[64];
                int bl = TagBody(&x, start + 1, body, sizeof(body));
                if (XmAttr(body, bl, "w:eastAsia", v, sizeof(v)))
                {
                    int wn = 0;
                    wchar_t *ws = Utf8ToW(v, (int)strlen(v), &wn);
                    if (ws) { c.face = QDocFaceFromName(ws); free(ws); }
                }
            }
            else if (!strcmp(name, "w:tab")) AppendText(&c, " ", 1);
            else if (!strcmp(name, "w:br"))
            {
                if (inTable) AppendText(&c, " ", 1);
                else NewPara(&c);
            }
            else if (!strcmp(name, "wp:extent"))
            {
                char body[256], v[32];
                int bl = TagBody(&x, start + 1, body, sizeof(body));
                if (XmAttr(body, bl, "cx", v, sizeof(v))) c.extW = atoi(v) / 9525;
                if (XmAttr(body, bl, "cy", v, sizeof(v))) c.extH = atoi(v) / 9525;
            }
            else if (!strcmp(name, "a:blip"))
            {
                char body[512], v[40];
                int bl = TagBody(&x, start + 1, body, sizeof(body));
                if (XmAttr(body, bl, "r:embed", v, sizeof(v))) AppendImageRel(&c, v);
            }
            else if (!strcmp(name, "w:ins")) c.rev = 1;              /* 3.2：修订 */
            else if (!strcmp(name, "w:del")) c.rev = 2;
            else if (!strcmp(name, "w:commentRangeStart"))
            {
                char body[128], v[32];
                int bl = TagBody(&x, start + 1, body, sizeof(body));
                if (XmAttr(body, bl, "w:id", v, sizeof(v)))
                {
                    int id = atoi(v);
                    if (id >= 0 && id < 1024 && d->npar > 0) g_cmtPar[id] = d->npar - 1;
                }
            }
            else if (!strcmp(name, "w:t") || !strcmp(name, "w:delText"))
            {
                int ts = x.i, te = ts;
                while (te + 4 < x.n && memcmp(x.s + te, "</w:t", 4) != 0 &&
                       memcmp(x.s + te, "</w:delText", 11) != 0) te++;
                int len = te - ts;
                char *tmp = (char *)malloc((size_t)len + 1);
                if (tmp)
                {
                    int o = 0;
                    for (int i = 0; i < len; i++)
                    {
                        if (x.s[ts + i] == '&')
                        {
                            if (!strncmp(x.s + ts + i, "&amp;", 5)) { tmp[o++] = '&'; i += 4; continue; }
                            if (!strncmp(x.s + ts + i, "&lt;", 4)) { tmp[o++] = '<'; i += 3; continue; }
                            if (!strncmp(x.s + ts + i, "&gt;", 4)) { tmp[o++] = '>'; i += 3; continue; }
                            if (!strncmp(x.s + ts + i, "&quot;", 6)) { tmp[o++] = '"'; i += 5; continue; }
                            if (!strncmp(x.s + ts + i, "&apos;", 6)) { tmp[o++] = '\''; i += 5; continue; }
                        }
                        tmp[o++] = x.s[ts + i];
                    }
                    AppendText(&c, tmp, o);
                    free(tmp);
                }
                x.i = te;
            }
        }
        else
        {
            if (!strcmp(name, "w:tbl"))
            {
                FlushRow(&c);
                inTable = 0;
                if (c.tbl >= 0 && c.tbl < d->ntbl) d->tbls[c.tbl].rows = c.rows;
                ParaAfterTable(&c);
                c.tbl = -1;          /* 表格结束：后面的图片、正文不再是表格内容 */
            }
            else if (!strcmp(name, "w:tr") && c.tbl >= 0) FlushRow(&c);
            else if (!strcmp(name, "w:ins") || !strcmp(name, "w:del")) c.rev = 0;
            else if (!strcmp(name, "w:r")) { c.bold = 0; c.under = 0; c.italic = 0; c.vert = 0; c.face = 0; c.color = 0; }
        }
    }

    if (c.tbl >= 0 && c.tbl < d->ntbl) d->tbls[c.tbl].rows = c.rows;
    d->pos = d->anchor = 0;
    d->curSize = 12;
    d->curBold = 0;
    d->curUnder = 0;
}

/* 3.2：读 word/comments.xml，把批注挂到对应段落 */
static void ReadComments(QDoc *d, unsigned char *zip, int sz)
{
    int cn = 0;
    unsigned char *cx = ZipGet(zip, sz, "word/comments.xml", &cn);
    if (!cx || cn <= 0) { free(cx); return; }
    const char *s = (const char *)cx;
    int n = cn, pos = 0;

    while (pos + 11 < n)
    {
        const char *p = NULL;
        for (int k = pos; k + 11 < n; k++)
            if (!memcmp(s + k, "<w:comment ", 11)) { p = s + k; break; }
        if (!p) break;
        const char *e = (const char *)memchr(p, '>', (size_t)(n - (int)(p - s)));
        if (!e) break;
        int bl = (int)(e - p) + 1;
        char body[512], v[96];
        if (bl > (int)sizeof(body) - 1) bl = (int)sizeof(body) - 1;
        memcpy(body, p, (size_t)bl);
        body[bl] = 0;

        int id = -1;
        if (XmAttr(body, bl, "w:id", v, sizeof(v))) id = atoi(v);
        char author[128] = "";
        if (XmAttr(body, bl, "w:author", v, sizeof(v)))
        {
            int o = 0;
            for (int i = 0; v[i] && o < 120; i++) author[o++] = v[i];
            author[o] = 0;
        }

        wchar_t wtxt[512];
        int tn = 0;
        const char *cq = e;
        for (int guard = 0; guard < 64 && cq && cq < s + n; guard++)
        {
            const char *ts = strstr(cq, "<w:t");
            if (!ts) break;
            const char *tagEnd = strchr(ts, '>');
            if (!tagEnd) break;
            const char *te = strstr(tagEnd, "</w:t");
            if (!te) break;
            int len = (int)(te - tagEnd - 1);
            char tmp[600];
            int o = 0;
            for (int i = 0; i < len && o < 590; i++)
            {
                if (tagEnd[1 + i] == '&')
                {
                    if (!strncmp(tagEnd + 1 + i, "&amp;", 5)) { tmp[o++] = '&'; i += 4; continue; }
                    if (!strncmp(tagEnd + 1 + i, "&lt;", 4)) { tmp[o++] = '<'; i += 3; continue; }
                    if (!strncmp(tagEnd + 1 + i, "&gt;", 4)) { tmp[o++] = '>'; i += 3; continue; }
                    if (!strncmp(tagEnd + 1 + i, "&quot;", 6)) { tmp[o++] = '"'; i += 5; continue; }
                }
                tmp[o++] = tagEnd[1 + i];
            }
            int wn = 0;
            wchar_t *w = Utf8ToW(tmp, o, &wn);
            if (w)
            {
                for (int i = 0; i < wn && tn < 511; i++) wtxt[tn++] = w[i];
                free(w);
            }
            cq = te + 6;
        }
        wtxt[tn] = 0;

        int par = (id >= 0 && id < 1024) ? g_cmtPar[id] : -1;
        if (par >= 0 && par < d->npar)
        {
            int aw = 0;
            wchar_t *wa = Utf8ToW(author, (int)strlen(author), &aw);
            QDocCmtAdd(d, par, 0, d->paras[par].len, wa, wtxt);
            free(wa);
        }
        pos = (int)(e - s) + 1;
    }
    free(cx);
}

int QDocxLoad(QDoc *d, const wchar_t *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == 0 || sz == 0xFFFFFFFFu || sz > 100u * 1024u * 1024u)
    {
        CloseHandle(h);
        return 0;
    }
    unsigned char *zip = (unsigned char *)malloc(sz);
    if (!zip) { CloseHandle(h); return 0; }
    DWORD got = 0;
    BOOL ok = ReadFile(h, zip, sz, &got, NULL);
    CloseHandle(h);
    if (!ok || got != sz) { free(zip); return 0; }

    OOZip oz;
    memset(&oz, 0, sizeof(oz));
    if (OOZipReadMem(&oz, zip, (int)sz)) g_dxc = &oz;

    int xn = 0;
    ReadRels(zip, (int)sz);
    ReadNumbering(zip, (int)sz);
    unsigned char *xml = ZipGet(zip, (int)sz, "word/document.xml", &xn);
    if (!xml || xn <= 0) { free(xml); free(zip); return 0; }

    g_docxZip = zip;          /* 图片字节要靠整包取，解析期间先挂着 */
    g_docxZipN = (int)sz;
    ParseDocXml(d, (const char *)xml, xn);
    free(xml);

    d->header[0] = 0;
    d->footer[0] = 0;
    ReadComments(d, zip, (int)sz);      /* 3.2：批注 */
    ReadHeaderFooter(d, zip, (int)sz, "word/header1.xml", d->header, 256);
    ReadHeaderFooter(d, zip, (int)sz, "word/footer1.xml", d->footer, 256);

    g_docxZip = NULL;
    g_dxc = NULL;
    OOZipFree(&oz);
    free(zip);
    return 1;
}
