/*
 * oofile.c - GUI 与 Office 文件之间的桥（0.9.5）
 *
 *   打开：扩展名分派到 OOXlsxImport / OOPptxImport / QDocxLoad。
 *   保存：扩展名分派到 OOXlsxExport / OOPptxExport / OODocxExport，
 *         并把磁盘上原有的包当 base 传进去（原地替换正文，保住样式与媒体）。
 *   覆盖写之前先复制一份 .bak。
 */
#include "oofile.h"
#include "more27.h"
#include "uof.h"
#include "ext22.h"
#include "more.h"
#include "wpl.h"
#include "md.h"
#include "csv.h"
#include "rtf.h"
#include "pdf.h"
#include "html.h"
#include "json.h"
#include "txt.h"
#include "odf.h"
#include "epub.h"
#include "legacy.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>

#ifdef _WIN32
#include <windows.h>
#endif

/* ---------- 路径：wchar → UTF-8 ---------- */
static int W2U8(const wchar_t *w, char *out, int cap)
{
    if (!w || !out || cap < 2) return 0;
#ifdef _WIN32
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL);
    return n > 0;
#else
    size_t n = wcstombs(out, w, (size_t)(cap - 1));
    if (n == (size_t)-1) { out[0] = 0; return 0; }
    out[n] = 0;
    return 1;
#endif
}

/* ---------- 扩展名 ---------- */
static int EndsI(const wchar_t *s, const wchar_t *suf)
{
    int n = (int)wcslen(s), m = (int)wcslen(suf);
    if (n < m) return 0;
    for (int i = 0; i < m; i++)
    {
        wchar_t a = s[n - m + i], b = suf[i];
        if (a >= L'A' && a <= L'Z') a = (wchar_t)(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z') b = (wchar_t)(b - L'A' + L'a');
        if (a != b) return 0;
    }
    return 1;
}

int OFKind(const wchar_t *path)
{
    if (!path) return OO_NONE;
    /* 1.0：OOXML 变体与正体同构（宏、模板属性会丢，正文能读） */
    if (EndsI(path, L".docx") || EndsI(path, L".docm") ||
        EndsI(path, L".dotx") || EndsI(path, L".dotm")) return OO_DOCX;
    if (EndsI(path, L".xlsx") || EndsI(path, L".xlsm") ||
        EndsI(path, L".xltx") || EndsI(path, L".xltm")) return OO_XLSX;
    if (EndsI(path, L".pptx") || EndsI(path, L".pptm") ||
        EndsI(path, L".potx") || EndsI(path, L".potm") ||
        EndsI(path, L".ppsx") || EndsI(path, L".ppsm")) return OO_PPTX;
    /* 2.0：加载项与单页放映，和正体同构 */
    if (EndsI(path, L".xlam")) return OO_XLSX;
    if (EndsI(path, L".ppam") || EndsI(path, L".sldx") || EndsI(path, L".sldm")) return OO_PPTX;
    /* 2.0：flat ODF 与单文件网页 */
    if (EndsI(path, L".fodt")) return OO_FODT;
    if (EndsI(path, L".fods")) return OO_FODS;
    if (EndsI(path, L".fodp")) return OO_FODP;
    if (EndsI(path, L".mht") || EndsI(path, L".mhtml")) return OO_MHT;
    if (EndsI(path, L".md") || EndsI(path, L".markdown")) return OO_MD;
    if (EndsI(path, L".csv") || EndsI(path, L".tsv")) return OO_CSV;
    if (EndsI(path, L".rtf")) return OO_RTF;
    if (EndsI(path, L".pdf")) return OO_PDF;
    if (EndsI(path, L".html") || EndsI(path, L".htm")) return OO_HTML;
    if (EndsI(path, L".json")) return OO_JSON;
    if (EndsI(path, L".txt")) return OO_TXT;
    if (EndsI(path, L".wpl")) return OO_WPL;
    if (EndsI(path, L".odt")) return OO_ODT;
    if (EndsI(path, L".ods")) return OO_ODS;
    if (EndsI(path, L".odp")) return OO_ODP;
    if (EndsI(path, L".epub")) return OO_EPUB;
    if (EndsI(path, L".prc") || EndsI(path, L".pdb")) return OO_PRC;
    if (EndsI(path, L".wri")) return OO_WRI;
    /* 2.2：同族后缀 */
    if (EndsI(path, L".ott")) return OO_ODT;      /* ODF 模板，和 odt 同构 */
    if (EndsI(path, L".ots")) return OO_ODS;
    if (EndsI(path, L".otp")) return OO_ODP;
    if (EndsI(path, L".xhtml")) return OO_HTML;
    if (EndsI(path, L".text")) return OO_TXT;
    if (EndsI(path, L".mdown") || EndsI(path, L".mkd")) return OO_MD;
    /* 2.8：国产 UOF 流式文档 */
    if (EndsI(path, L".uof") || EndsI(path, L".uot") ||
        EndsI(path, L".uof3") || EndsI(path, L".uot3") || EndsI(path, L".uott3")) return OO_UOF;
    if (EndsI(path, L".uos") || EndsI(path, L".uos3") || EndsI(path, L".uost3")) return OO_UOS;
    if (EndsI(path, L".uop") || EndsI(path, L".uop3") || EndsI(path, L".uopt3")) return OO_UOP;
    return OO_NONE;
}

/* ---------- 备份 ---------- */
static void Backup(const wchar_t *path)
{
#ifdef _WIN32
    DWORD a = GetFileAttributesW(path);
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) return;
    wchar_t bak[MAX_PATH];
    if (wcslen(path) + 5 >= MAX_PATH) return;
    wcscpy(bak, path);
    wcscat(bak, L".bak");
    CopyFileW(path, bak, FALSE);
#else
    char u8[1024], bak[1040];
    FILE *f;
    if (!W2U8(path, u8, (int)sizeof(u8))) return;
    snprintf(bak, sizeof(bak), "%s.bak", u8);
    f = fopen(u8, "rb");
    if (!f) return;
    fclose(f);
    {   /* 简单字节复制 */
        FILE *in = fopen(u8, "rb"), *out = fopen(bak, "wb");
        if (in && out)
        {
            char buf[8192];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
        }
        if (in) fclose(in);
        if (out) fclose(out);
    }
#endif
}

/* ---------- 读 ---------- */
int OFDocOpen(QDoc *d, const wchar_t *path)
{
    int k = OFKind(path);
    /* 2.2：邮件存档与 StarOffice 1.x 文档 */
    /* 2.7：邮件先走 MIME 完善版，认不出再退回 2.2 的单段解析 */
    if (EndsI(path, L".eml"))
    {
        if (EmlLoad2(d, path)) return 1;
        return EmlLoad(d, path);
    }
    if (EndsI(path, L".msg")) return MsgLoad(d, path);                 /* 2.7：Outlook 只读 */
    if (EndsI(path, L".ics")) return IcsLoad(d, path);                 /* 2.7：日历 */
    if (EndsI(path, L".vcf") || EndsI(path, L".vcard")) return VcfLoad(d, path);
    if (EndsI(path, L".xps") || EndsI(path, L".oxps")) return XpsLoad(d, path);
    if (EndsI(path, L".sxw")) return SxwLoad(d, path);
    if (k == OO_UOF || k == OO_UOS || k == OO_UOP) return UofLoad(d, path);   /* 2.8 */
    if (k == OO_FODT) return FodtLoad(d, path);
    if (k == OO_MHT)  return MhtLoad(d, path);
    if (k == OO_NONE && XmlProbe(path) == 1) return WmlLoad(d, path);
    if (k == OO_DOCX) return QDocxLoad(d, path) ? 1 : 0;
    if (k == OO_ODT)  return OdtLoad(d, path);
    if (k == OO_EPUB) return EpubLoad(d, path);
    if (k == OO_PRC)  return PrcLoad(d, path);
    if (k == OO_WRI)  return WriLoad(d, path);
    return 0;
}

int OFSheetOpen(QRef *s, const wchar_t *path)
{
    char u8[1024];
    int k = OFKind(path);
    /* 2.2：表格交换格式、dBASE、StarOffice Calc、Lotus 1-2-3 */
    if (EndsI(path, L".slk")) return SlkLoad(s, path);
    if (EndsI(path, L".dif")) return DifLoad(s, path);
    if (EndsI(path, L".dbf")) return DbfLoad(s, path);
    if (EndsI(path, L".sxc")) return SxcLoad(s, path);
    if (EndsI(path, L".wk1") || EndsI(path, L".wk3") || EndsI(path, L".123")) return LotusLoad(s, path);
    if (k == OO_ODS) return OdsLoad(s, path);
    if (k == OO_FODS) return FodsLoad(s, path);
    if (k == OO_NONE && XmlProbe(path) == 2) return SpmlLoad(s, path);
    if (k != OO_XLSX) return 0;
    if (!W2U8(path, u8, (int)sizeof(u8))) return 0;
    return OOXlsxImport(s, u8);
}

int OFDeckOpen(QSl *d, const wchar_t *path)
{
    char u8[1024];
    int k = OFKind(path);
    if (EndsI(path, L".sxi")) return SxiLoad(d, path);       /* 2.2：StarOffice Impress */
    if (k == OO_ODP) return OdpLoad(d, path);
    if (k == OO_FODP) return FodpLoad(d, path);
    if (k != OO_PPTX) return 0;
    if (!W2U8(path, u8, (int)sizeof(u8))) return 0;
    int ok = OOPptxImport(d, u8);
    if (ok) QSlSetSrc(d, u8);
    return ok;
}

/* ---------- 写 ----------
   office 目标：先把原包读成 base（没有就 NULL = 从零生成），只换正文。
   .qrof / .qref / .qrsl 目标：交给调用方原来的写法，这里不管。 */
static int ExportDoc(const QDoc *d, const wchar_t *path)
{
    char u8[1024];
    OOZip base;
    int ok, r;
    if (!W2U8(path, u8, (int)sizeof(u8))) return 0;
    memset(&base, 0, sizeof(base));
    ok = OOZipRead(&base, u8);
    Backup(path);
    r = OODocxExport(d, u8, ok ? &base : NULL);
    if (ok) OOZipFree(&base);
    return r;
}

static int ExportSheet(const QRef *s, const wchar_t *path)
{
    char u8[1024];
    OOZip base;
    int ok, r;
    if (!W2U8(path, u8, (int)sizeof(u8))) return 0;
    memset(&base, 0, sizeof(base));
    ok = OOZipRead(&base, u8);
    Backup(path);
    r = OOXlsxExport(s, u8, ok ? &base : NULL);
    if (ok) OOZipFree(&base);
    return r;
}

/* 1.9：能不能只改 slideN.xml、别的条目原样搬回。
   判据从"一个字节都没动"放宽成"结构没变"：允许原框改文字、挪位置、改大小，
   也允许每页末尾多出新框；只有删框、加图片框、改字号/加粗/对齐这类要动
   run 属性的改动才退回整包重建。 */
static int DecksIncremental(const QSl *d, const QSl *old)
{
    if (!old || old->np != d->np || d->np <= 0) return 0;
    for (int pg = 0; pg < d->np; pg++)
    {
        int on = old->p[pg].nb;
        if (d->p[pg].nb < on) return 0;              /* 删了框，增量不好表达 */
        for (int i = 0; i < on; i++)
        {
            const QSlBox *a = &old->p[pg].b[i], *b = &d->p[pg].b[i];
            if (a->kind != b->kind) return 0;
            if (!a->raw || a->rawLen <= 0) return 0; /* 来源不是 OOXML，定位不了 */
            if (a->pt != b->pt || a->bold != b->bold || a->align != b->align) return 0;
        }
        for (int i = on; i < d->p[pg].nb; i++)
        {
            int k = d->p[pg].b[i].kind;
            if (k != 0 && (k < 2 || k > 6)) return 0;   /* 新增的只能是文字框或基本形状 */
        }
    }
    return 1;
}

static int ExportDeck(const QSl *d, const wchar_t *path)
{
    char u8[1024];
    OOZip base;
    int ok, r;
    if (!W2U8(path, u8, (int)sizeof(u8))) return 0;

    /* 先看原文件：结构没变就走增量回写，保住原版式 */
    QSl old;
    QSlInit(&old);
    int hasOld = OOPptxImport(&old, u8);
    if (hasOld && DecksIncremental(d, &old))
    {
        Backup(path);
        int r = OOPptxPatch(u8, d, &old);
        QSlFree(&old);
        if (r) return 1;
    }
    else QSlFree(&old);

    memset(&base, 0, sizeof(base));
    ok = OOZipRead(&base, u8);
    /* 另存为新文件：目标还没有包，就拿"从哪儿打开的"那份当底，
       母版、版式、主题、图片、备注都不会丢 */
    int fromSrc = 0;
    if (!ok)
    {
        const char *src = QSlSrc(d);
        if (src && OOZipRead(&base, src)) { ok = 1; fromSrc = 1; }
    }
    Backup(path);
    r = OOPptxExport(d, u8, ok ? &base : NULL);
    (void)fromSrc;
    if (ok) OOZipFree(&base);
    return r;
}

int OFDocSave(const QDoc *d, const wchar_t *path)
{
    int k = OFKind(path);
    if (EndsI(path, L".eml")) { Backup(path); return EmlSave2(d, path); }  /* 2.7：MIME 版头部回写 */
    if (EndsI(path, L".ics")) { Backup(path); return IcsSave(d, path); }
    if (EndsI(path, L".vcf") || EndsI(path, L".vcard")) { Backup(path); return VcfSave(d, path); }
    if (EndsI(path, L".msg") || EndsI(path, L".xps") || EndsI(path, L".oxps")) return 0;  /* 只读 */
    if (EndsI(path, L".sxw")) return 0;                                    /* StarOffice 1.x 只读导入 */
    if (k == OO_UOF) { Backup(path); return UofSave(d, path); }             /* 2.8：UOF 文字处理回写 */
    if (k == OO_UOS || k == OO_UOP) return 0;                               /* UOF 表格/演示暂只读 */
    if (k == OO_FODT) return OdtSaveFlat(d, path);
    if (k == OO_DOCX) return ExportDoc(d, path);
    if (k == OO_MD) return MdSave(d, path);
    if (k == OO_RTF) return RtfSave(d, path);
    if (k == OO_HTML) return HtmlSave(d, path);
    if (k == OO_TXT) return TxtSaveEnc(d, path, TXT_UTF8);
    if (k == OO_WPL) return WplSave(d, path);
    if (k == OO_ODT)
    {
        Backup(path);
        return OdtSave(d, path);
    }
    if (k == OO_EPUB)
    {
        Backup(path);
        return EpubSave(d, path);
    }
    if (k == OO_ODS || k == OO_ODP || k == OO_PRC || k == OO_WRI) return 0;
    if (k == OO_XLSX || k == OO_CSV || k == OO_JSON) return 0;   /* 文档模型写不了表格，交给调用方拦 */
    if (k == OO_PPTX || k == OO_PDF) return 0;
    return QrofSave((QDoc *)d, path) ? 1 : 0;
}

int OFSheetSave(const QRef *s, const wchar_t *path)
{
    int k = OFKind(path);
    if (EndsI(path, L".slk")) { Backup(path); return SlkSave(s, path); }
    if (EndsI(path, L".dif")) { Backup(path); return DifSave(s, path); }
    if (EndsI(path, L".dbf")) { Backup(path); return DbfSave(s, path); }
    if (EndsI(path, L".sxc") || EndsI(path, L".wk1") || EndsI(path, L".wk3") ||
        EndsI(path, L".123")) return 0;                                    /* 只读导入 */
    if (k == OO_FODS) return OdsSaveFlat(s, path);
    if (k == OO_XLSX) return ExportSheet(s, path);
    if (k == OO_CSV) return QCsvSave(s, path, QCsvSepFor(path), 1);
    if (k == OO_JSON) return JsonSaveSheet(s, path);
    if (k == OO_ODS)
    {
        Backup(path);
        return OdsSave(s, path);
    }
    if (k == OO_DOCX || k == OO_PPTX || k == OO_MD || k == OO_RTF || k == OO_PDF ||
        k == OO_HTML || k == OO_TXT || k == OO_WPL ||
        k == OO_ODT || k == OO_ODP || k == OO_EPUB || k == OO_PRC || k == OO_WRI) return 0;
    return QRefSave((QRef *)s, path) ? 1 : 0;
}

int OFDeckSave(const QSl *d, const wchar_t *path)
{
    int k = OFKind(path);
    if (k == OO_FODP) return OdpSaveFlat(d, path);
    if (k == OO_PPTX) return ExportDeck(d, path);
    if (k == OO_ODP)
    {
        Backup(path);
        return OdpSave(d, path);
    }
    if (k == OO_DOCX || k == OO_XLSX || k == OO_RTF || k == OO_PDF ||
        k == OO_HTML || k == OO_JSON || k == OO_TXT || k == OO_WPL ||
        k == OO_ODT || k == OO_ODS || k == OO_EPUB || k == OO_PRC || k == OO_WRI) return 0;
    return QSlSave((QSl *)d, path) ? 1 : 0;
}
