/*
 * oozip.c - OOXML zip 容器实现（读 + store 打包）
 *   平台无关；Windows 下走高精度 _wfopen，Linux 直接用 fopen。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "oozip.h"

#ifdef _WIN32
#include <windows.h>
#endif

/* ---------------- 文件读写（UTF-8 路径） ---------------- */

#ifdef _WIN32
static FILE *OpenU(const char *path, const wchar_t *mode)
{
    wchar_t w[1024];
    int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1023);
    if (n <= 0) return NULL;
    w[1023] = 0;
    return _wfopen(w, mode);
}
#define OPEN_R(p) OpenU((p), L"rb")
#define OPEN_W(p) OpenU((p), L"wb")
#else
#define OPEN_R(p) fopen((p), "rb")
#define OPEN_W(p) fopen((p), "wb")
#endif

char *OOReadAll(const char *path, int *len)
{
    *len = 0;
    FILE *f = OPEN_R(path);
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 200L * 1024 * 1024) { fclose(f); return NULL; }
    char *b = (char *)malloc((size_t)sz);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); fclose(f); return NULL; }
    fclose(f);
    *len = (int)sz;
    return b;
}

int OOWriteAll(const char *path, const void *data, int len)
{
    FILE *f = OPEN_W(path);
    if (!f) return 0;
    int ok = (fwrite(data, 1, (size_t)len, f) == (size_t)len);
    fclose(f);
    return ok;
}

/* ---------------- 缓冲 ---------------- */

typedef struct { unsigned char *p; int n, cap; } Buf;

static int BufNeed(Buf *b, int add)
{
    if (b->n + add <= b->cap) return 1;
    int nc = b->cap ? b->cap : 4096;
    while (nc < b->n + add) nc *= 2;
    unsigned char *np = (unsigned char *)realloc(b->p, (size_t)nc);
    if (!np) return 0;
    b->p = np;
    b->cap = nc;
    return 1;
}

static int BufPut(Buf *b, const void *s, int n)
{
    if (n <= 0) return 1;
    if (!BufNeed(b, n)) return 0;
    memcpy(b->p + b->n, s, (size_t)n);
    b->n += n;
    return 1;
}

static int BufC(Buf *b, unsigned char c) { return BufPut(b, &c, 1); }

static unsigned Rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}
static unsigned Rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }

static void Wr32(Buf *b, unsigned v)
{
    unsigned char t[4];
    t[0] = (unsigned char)(v & 255);
    t[1] = (unsigned char)((v >> 8) & 255);
    t[2] = (unsigned char)((v >> 16) & 255);
    t[3] = (unsigned char)((v >> 24) & 255);
    BufPut(b, t, 4);
}

static void Wr16(Buf *b, unsigned v)
{
    unsigned char t[2];
    t[0] = (unsigned char)(v & 255);
    t[1] = (unsigned char)((v >> 8) & 255);
    BufPut(b, t, 2);
}

/* ---------------- 位读取 + INFLATE ---------------- */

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
    int v = (int)(b->bitbuf & 1);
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

typedef struct { short count[16]; short sym[288]; } Huff;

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
                if (!BufC(out, (unsigned char)sym)) return 0;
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
                if (!BufC(out, c)) return 0;
            }
            if (out->n > maxOut) return 0;
        }
    }
    return 1;
}

/* ---------------- CRC32 ---------------- */

static unsigned crcTab[256];
static int crcInit = 0;

static void CrcMake(void)
{
    for (unsigned i = 0; i < 256; i++)
    {
        unsigned c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crcTab[i] = c;
    }
    crcInit = 1;
}

unsigned OOCrc32(const unsigned char *p, int n)
{
    if (!crcInit) CrcMake();
    unsigned c = 0xFFFFFFFFu;
    for (int i = 0; i < n; i++) c = crcTab[(c ^ p[i]) & 255] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* ---------------- 容器读写 ---------------- */

static void EntFree(OOEnt *e)
{
    free(e->name);
    free(e->data);
    free(e->raw);
    e->name = NULL;
    e->data = NULL;
    e->raw = NULL;
    e->len = 0;
    e->rawlen = 0;
}

static int OOZipParse(OOZip *z, const unsigned char *zip, int zn)
{
    memset(z, 0, sizeof(*z));
    if (zn < 22) return 0;

    int eocd = -1;
    for (int i = zn - 22; i >= 0 && i > zn - 66000; i--)
        if (zip[i] == 'P' && zip[i + 1] == 'K' && zip[i + 2] == 5 && zip[i + 3] == 6) { eocd = i; break; }
    if (eocd < 0) return 0;

    unsigned total = Rd16(zip + eocd + 10);
    unsigned cdoff = Rd32(zip + eocd + 16);
    if (cdoff >= (unsigned)zn) return 0;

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

        if (lho + 30 <= (unsigned)zn && nlen > 0 && nlen < 512)
        {
            const unsigned char *lh = zip + lho;
            int lnlen = (int)Rd16(lh + 26);
            int lelen = (int)Rd16(lh + 28);
            const unsigned char *data = lh + 30 + lnlen + lelen;
            if (data + csize <= end)
            {
                unsigned char *out = NULL;
                int outLen = 0;
                if (method == 0)
                {
                    out = (unsigned char *)malloc(csize ? csize : 1);
                    if (out) { memcpy(out, data, csize); outLen = (int)csize; }
                }
                else if (method == 8)
                {
                    Buf b;
                    memset(&b, 0, sizeof(b));
                    int limit = (int)(usize ? usize : 64u * 1024u * 1024u);
                    if (limit > 200 * 1024 * 1024) limit = 200 * 1024 * 1024;
                    if (Inflate(data, (int)csize, &b, limit)) { out = b.p; outLen = b.n; }
                    else free(b.p);
                }
                if (out)
                {
                    /* 解压结果换成「多一个 \0」的新块：上层大量用 strstr 找标记，
                       没有终止符会读越界。用新分配而不是 realloc，指针关系更干净。 */
                    {
                        unsigned char *g = (unsigned char *)malloc((size_t)outLen + 1);
                        if (g) { memcpy(g, out, (size_t)outLen); g[outLen] = 0; free(out); out = g; }
                    }
                    if (z->n + 1 > z->cap)
                    {
                        int nc = z->cap ? z->cap * 2 : 8;
                        while (nc < z->n + 1) nc *= 2;
                        OOEnt *ne = (OOEnt *)realloc(z->e, sizeof(OOEnt) * (size_t)nc);
                        if (!ne) { free(out); break; }
                        z->e = ne;
                        z->cap = nc;
                    }
                    OOEnt *e = &z->e[z->n++];
                    memset(e, 0, sizeof(*e));
                    e->name = (char *)malloc((size_t)nlen + 1);
                    memcpy(e->name, name, (size_t)nlen);
                    e->name[nlen] = 0;
                    e->data = out;
                    e->len = outLen;
                    e->keep = 1;
                    /* 原压缩块留一份，回写时原样搬 */
                    if (method == 8 && csize > 0)
                    {
                        e->raw = (unsigned char *)malloc(csize);
                        if (e->raw) { memcpy(e->raw, data, csize); e->rawlen = (int)csize; e->method = 8; }
                    }
                    e->crc = Rd32(p + 16);
                }
            }
        }
        p += 46 + nlen + elen + clen;
    }
    z->ok = (z->n > 0);
    z->own = 1;
    return z->ok;
}

int OOZipRead(OOZip *z, const char *path)
{
    int zn = 0;
    unsigned char *zip = (unsigned char *)OOReadAll(path, &zn);
    if (!zip) { memset(z, 0, sizeof(*z)); return 0; }
    int ok = OOZipParse(z, zip, zn);
    free(zip);
    return ok;
}

int OOZipReadMem(OOZip *z, const unsigned char *buf, int len)
{
    if (!buf || len < 22) { memset(z, 0, sizeof(*z)); return 0; }
    return OOZipParse(z, buf, len);
}

void OOZipFree(OOZip *z)
{
    if (z->own)
        for (int i = 0; i < z->n; i++)
        {
            /* 两个条目万一指向同一块内存，只能释放一次 */
            for (int j = 0; j < i; j++)
            {
                if (z->e[i].data && z->e[j].data == z->e[i].data) z->e[i].data = NULL;
                if (z->e[i].raw && z->e[j].raw == z->e[i].raw) z->e[i].raw = NULL;
            }
            EntFree(&z->e[i]);
        }
    else
        for (int i = 0; i < z->n; i++) { /* 借用：只清指针，不释放 */ }
    free(z->e);
    memset(z, 0, sizeof(*z));
}

int OOZipFind(const OOZip *z, const char *name)
{
    if (!z || !name) return -1;
    for (int i = 0; i < z->n; i++)
        if (z->e[i].name && strcmp(z->e[i].name, name) == 0) return i;
    return -1;
}

unsigned char *OOZipGet(const OOZip *z, const char *name, int *len)
{
    int i = OOZipFind(z, name);
    if (i < 0) { if (len) *len = 0; return NULL; }
    unsigned char *b = (unsigned char *)malloc((size_t)z->e[i].len + 1);
    if (!b) { if (len) *len = 0; return NULL; }
    memcpy(b, z->e[i].data, (size_t)z->e[i].len);
    b[z->e[i].len] = 0;
    if (len) *len = z->e[i].len;
    return b;
}

const char *OOZipText(const OOZip *z, const char *name, int *len)
{
    int i = OOZipFind(z, name);
    if (i < 0) { if (len) *len = 0; return NULL; }
    if (len) *len = z->e[i].len;
    return (const char *)z->e[i].data;
}

int OOZipSet(OOZip *z, const char *name, const void *data, int len)
{
    int i = OOZipFind(z, name);
    if (i < 0)
    {
        if (z->n + 1 > z->cap)
        {
            int nc = z->cap ? z->cap * 2 : 8;
            while (nc < z->n + 1) nc *= 2;
            OOEnt *ne = (OOEnt *)realloc(z->e, sizeof(OOEnt) * (size_t)nc);
            if (!ne) return 0;
            z->e = ne;
            z->cap = nc;
        }
        i = z->n++;
        memset(&z->e[i], 0, sizeof(OOEnt));
        size_t sl = strlen(name);
        z->e[i].name = (char *)malloc(sl + 1);
        if (!z->e[i].name) { z->n--; return 0; }
        memcpy(z->e[i].name, name, sl + 1);
    }
    else
    {
        if (z->own) free(z->e[i].data);
        if (z->own) free(z->e[i].raw);   /* 借用的容器里 raw 归 base，只作废不释放 */
        z->e[i].raw = NULL;              /* 必须置空：否则收尾时会对同一块再 free 一次 */
        z->e[i].rawlen = 0;              /* 内容要重写，旧压缩块不再复用 */
        z->e[i].method = 0;
        z->e[i].data = NULL;
        z->e[i].len = 0;
    }
    unsigned char *cp = (unsigned char *)malloc((size_t)(len ? len : 1));
    if (!cp) return 0;
    if (len) memcpy(cp, data, (size_t)len);
    z->e[i].data = cp;
    z->e[i].len = len;
    z->e[i].keep = 1;
    return 1;
}

int OOZipDel(OOZip *z, const char *name)
{
    int i = OOZipFind(z, name);
    if (i < 0) return 0;
    if (z->own) EntFree(&z->e[i]);
    else { z->e[i].name = NULL; z->e[i].data = NULL; z->e[i].len = 0; }
    memmove(&z->e[i], &z->e[i + 1], sizeof(OOEnt) * (size_t)(z->n - i - 1));
    z->n--;
    return 1;
}

int OOZipWrite(const OOZip *z, const char *path)
{
    Buf out;
    memset(&out, 0, sizeof(out));

    int *offs = (int *)calloc((size_t)(z->n ? z->n : 1), sizeof(int));
    int *crcs = (int *)calloc((size_t)(z->n ? z->n : 1), sizeof(int));
    if (!offs || !crcs) { free(offs); free(crcs); return 0; }

    int cnt = 0;
    for (int i = 0; i < z->n; i++)
    {
        const OOEnt *e = &z->e[i];
        if (!e->keep || !e->name) continue;
        int reuse = (e->raw && e->rawlen > 0);
        unsigned crc = reuse ? e->crc : OOCrc32(e->data, e->len);
        const unsigned char *blob = reuse ? e->raw : e->data;
        int blobLen = reuse ? e->rawlen : e->len;
        crcs[cnt] = (int)crc;
        offs[cnt] = out.n;
        int nlen = (int)strlen(e->name);
        Wr32(&out, 0x04034b50u);      /* 本地头 */
        Wr16(&out, 20);               /* 需要版本 */
        Wr16(&out, 0x0800);           /* 标志：UTF-8 文件名 */
        Wr16(&out, (unsigned)(reuse ? e->method : 0));
        Wr16(&out, 0);                /* 时间 */
        Wr16(&out, 0x21);             /* 日期 1980-01-01 */
        Wr32(&out, crc);
        Wr32(&out, (unsigned)blobLen);
        Wr32(&out, (unsigned)e->len);
        Wr16(&out, (unsigned)nlen);
        Wr16(&out, 0);
        BufPut(&out, e->name, nlen);
        BufPut(&out, blob, blobLen);
        cnt++;
    }

    int cdStart = out.n;
    for (int i = 0, k = 0; i < z->n; i++)
    {
        const OOEnt *e = &z->e[i];
        if (!e->keep || !e->name) continue;
        int nlen = (int)strlen(e->name);
        Wr32(&out, 0x02014b50u);      /* 中央目录 */
        Wr16(&out, 20);               /* 生成版本 */
        Wr16(&out, 20);               /* 需要版本 */
        Wr16(&out, 0x0800);
        Wr16(&out, (unsigned)((e->raw && e->rawlen > 0) ? e->method : 0));
        Wr16(&out, 0);
        Wr16(&out, 0x21);
        Wr32(&out, (unsigned)crcs[k]);
        Wr32(&out, (unsigned)((e->raw && e->rawlen > 0) ? e->rawlen : e->len));
        Wr32(&out, (unsigned)e->len);
        Wr16(&out, (unsigned)nlen);
        Wr16(&out, 0);
        Wr16(&out, 0);
        Wr16(&out, 0);
        Wr16(&out, 0);
        Wr32(&out, 0);
        Wr32(&out, (unsigned)offs[k]);
        BufPut(&out, e->name, nlen);
        k++;
    }
    int cdSize = out.n - cdStart;

    Wr32(&out, 0x06054b50u);          /* EOCD */
    Wr16(&out, 0);
    Wr16(&out, 0);
    Wr16(&out, (unsigned)cnt);
    Wr16(&out, (unsigned)cnt);
    Wr32(&out, (unsigned)cdSize);
    Wr32(&out, (unsigned)cdStart);
    Wr16(&out, 0);

    int ok = OOWriteAll(path, out.p, out.n);
    free(out.p);
    free(offs);
    free(crcs);
    return ok;
}

int OOKindOf(const char *path)
{
    if (!path) return OO_NONE;
    int n = (int)strlen(path);
    if (n < 5) return OO_NONE;
    const char *ext = path + n;
    while (ext > path && ext[-1] != '.' && ext[-1] != '/' && ext[-1] != '\\') ext--;
    if (ext <= path) return OO_NONE;
    #define EQ4(a,b,c,d) (ext[0]=='a'&&ext[1]==b&&ext[2]==c&&ext[3]==d)
    if (EQ4('d','o','c','x')) return OO_DOCX;
    if (EQ4('x','l','s','x')) return OO_XLSX;
    if (EQ4('p','p','t','x')) return OO_PPTX;
    #undef EQ4
    return OO_NONE;
}
