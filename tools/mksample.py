#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""生成 Linux 版验收样张 sample-linux.qrof（QROF 3）"""
import sys

table_next = [0]
out = []
out.append("QROF 3")
out.append("font=宋体")
out.append("")
out.append("HDR Quiddre Officer Linux · 第 {P} 页")
out.append("FTR 第 {P} 页 / 共 {N} 页")


def para(text, align=0, size=12, bold=0, line=0, indent=0):
    out.append(f"P align={align} line={line} indent={indent}")
    out.append(f"R b={bold} u=0 size={size}")
    out.append("T " + text)


def table(rows, cols, colw=None):
    ti = sum(1 for _ in [])  # 占位，索引由调用处通过 g_tbl 传入
    if colw is None:
        each = 602 // cols
        colw = [each] * (cols - 1) + [602 - each * (cols - 1)]
    idx = table_next[0]
    table_next[0] += 1
    out.append("TB cols=%d cw=%s" % (cols, ",".join(str(x) for x in colw)))
    for r, row in enumerate(rows):
        out.append(f"P align=0 line=0 indent=0 tbl={idx} row={r}")
        out.append("R b=%d u=0 size=12" % (1 if r == 0 else 0))
        out.append("T " + "\\a".join(row))


para("Quiddre Officer Linux 0.8.0 表格样张", align=1, size=18, bold=1)
para("同一份 QROF 3，Windows 用 GDI 排，Linux 用 Pango 排；页数可能差一页，结构必须一模一样")
para("")

table([
    ["格式", "类型", "说明"],
    ["QROF", "自有文档", "纯文本行式，可读可往返"],
    ["RTF", "交换格式", "Windows 侧走系统组件桥，只转不排版"],
    ["TXT", "纯文字", "导出用，表格按制表符分列"],
    ["DOCX", "计划中", "结构级转换，不承诺像素一致"],
], 3)

para("上面这张表就是内核排的：一行一个段落，行内用不可删的零宽分隔符切格，"
     "所以光标、选区、撤销都不用改。下面再来一张长表压到第二页，验证整行不跨页。")
para("")

rows = [["第 %d 行" % (i + 1), "分页测试：这一行如果放不下，就整行挪到下一页，不劈开"] for i in range(18)]
table(rows, 2, [220, 382])

out.append("")
sys.stdout.write("\n".join(out) + "\n")
