# -*- coding: utf-8 -*-
"""生成 0.9.0 验收样张：页面设置、段距、列表、表格合并/边框/表头跨页"""
import sys

def esc(s):
    return s.replace('\\', '\\\\').replace('\a', '\\a')

def para(text, size=12, bold=0, align=1, sb=0, sa=0, listk=0, indent=0):
    o = []
    extra = ''
    if sb: extra += ' sb=%d' % sb
    if sa: extra += ' sa=%d' % sa
    if listk: extra += ' list=%d' % listk
    o.append('P align=%d line=0 indent=%d%s' % (align, indent, extra))
    o.append('R b=%d u=0 size=%d' % (bold, size))
    o.append('T ' + esc(text))
    return '\n'.join(o)

def row(cells, tbl, r, align=1, size=11, cells_meta=None):
    o = []
    s = 'P align=%d line=0 indent=0 tbl=%d row=%d' % (align, tbl, r)
    if cells_meta:
        s += ' cells=' + ','.join('%d/%d/%d' % m for m in cells_meta)
    o.append(s)
    o.append('R b=0 u=0 size=%d' % size)
    o.append('T ' + '\a'.join(esc(c) for c in cells))
    return '\n'.join(o)

out = []
out.append('QROF 4')
out.append('font=宋体')
out.append('page w=794 h=1123 ml=72 mt=80 mr=72 mb=80')
out.append('')
out.append('HDR Quiddre Officer 0.9.0 · 第 {P} 页 / 共 {N} 页')
out.append('FTR QROF 4 样张 · 页面设置与表格合并')
out.append('')

out.append(para('Quiddre Officer 0.9.0 验收样张', 20, 1, 1, 0, 12))
out.append(para('这一份同时验四件事：页面设置（四边距 72/80/72/80 而不是 96）、段前段后距、项目符号与编号、表格的合并单元格与表头跨页重复。', 11, 0, 0, 0, 8))

out.append(para('一、列表与段距', 14, 1, 0, 14, 6))
out.append(para('项目符号第一项：段前 0 段后 0，靠列表缩进对齐。', 11, 0, 0, 0, 0, 1))
out.append(para('项目符号第二项：左边距 30px，符号挂在 8px 处。', 11, 0, 0, 0, 0, 1))
out.append(para('项目符号第三项：长句要能换行，换行后仍然跟正文左边界对齐，不会顶到符号下面去，这一条是悬挂缩进的判断点。', 11, 0, 0, 0, 0, 1))
out.append(para('编号第一项：数字从 1 开始递增。', 11, 0, 0, 6, 0, 2))
out.append(para('编号第二项：编号与正文之间留 8px，右对齐贴着正文。', 11, 0, 0, 0, 0, 2))
out.append(para('编号第三项：编号列宽按两位数字预留，到 10 也不会挤。', 11, 0, 0, 0, 10, 2))
out.append(para('上面这段是普通段落，段前 10 磅、段后 6 磅，用来比对间距是否生效。', 11, 0, 0, 10, 6))

out.append(para('二、表格：跨列与选区边框', 14, 1, 0, 12, 6))
out.append('TB cols=3 cw=240,190,220 hdr=1')

# 第 0 行：第一格跨两列
out.append(row(['合并跨两列的标题格', '空占位', '第三列'], 0, 0, 1, 12,
               [(2, 1, 15), (1, 1, 15), (1, 1, 15)]))
# 第 1 行：普通三格，中间格上下无框线
out.append(row(['第一列', '中间格无上下框', '第三列'], 0, 1, 0, 11,
               [(1, 1, 15), (1, 1, 9), (1, 1, 15)]))
# 第 2 行：第一格跨两行
out.append(row(['竖着跨两行', '右上', '右中'], 0, 2, 0, 11,
               [(1, 2, 15), (1, 1, 15), (1, 1, 15)]))
out.append(row(['占位', '左下', '右下'], 0, 3, 0, 11,
               [(1, 1, 15), (1, 1, 15), (1, 1, 15)]))
# 第 4 行：第一格无框线（模拟三线表的表体）
out.append(row(['无框线的格', '无框线的格', '无框线的格'], 0, 4, 0, 11,
               [(1, 1, 0), (1, 1, 0), (1, 1, 0)]))

out.append(para('上面这张表的第四行三格全部关掉边框，看起来应该只剩文字、没有网格线；第二行中间格去掉了上下框线。', 11, 0, 0, 8, 10))

out.append(para('三、表头跨页重复', 14, 1, 0, 12, 6))
out.append('TB cols=2 cw=200,450 hdr=1')
out.append(row(['行号', '内容（这一行是表头，翻页后应该再出现一次）'], 1, 0, 0, 11))
for i in range(1, 26):
    out.append(row(['第 %d 行' % i, '这一格故意写长一点，让表体足够高、必然跨页：表格跨页时整行不劈开，表头在新页顶部重复。'], 1, i, 0, 11))

sys.stdout.write('\n'.join(out) + '\n')
