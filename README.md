# Quiddre Officer

纯 C 实现的 Windows 文档工作台。目标不是替代 WPS，而是把「按规范排版 + 批量产出」这件事做准。

单文件 exe，只依赖系统 DLL，免安装、不联网。

## 当前状态

**4.8 — .xlsb 列宽能写出来了，百分比补到两位小数（Windows / Linux 同一版号）**

### 一、.xlsb 的列宽：从只读变读写

以前 `.xlsb` 只有导入侧认列宽，导出侧一条 `BrtColInfo` 都不写，所以：自己拉宽的列存成 `.xlsb` 再打开，宽度全回到默认，数字一长就被挤成 `###`。现在导出时按表取 `s->cw[]`，在 `BrtWsDim` 之后、`BrtBeginSheetData` 之前逐列写 `BrtColInfo`（记录号 60，18 字节）：

| 字段 | 值 |
| --- | --- |
| `colFirst` / `colLast` | 同一个列号（每列一条） |
| `coldx` | `((px - 5) * 256 + 3) / 7`，夹在 700–14000 之间（1/256 字符，与 `.xls` 同口径） |
| `ixfe` | 15（默认样式） |
| `flags` | `0x0002`，即 `fUserSet` |

`flags` 里那一位不是摆设：先写成 0 试过，读侧会把这条当「默认宽」直接忽略。

导入侧同步把 `coldx → px` 从 `dx / 256 * 7 + 5` 改成 `(dx * 7 + 128) / 256 + 5`（四舍五入）。不改这个，写出去的 112px 回读会是 110px，来回存几遍宽度就一路往下缩。

**验证到什么程度**：自家读回链路是闭合的——200px 写成 `coldx` 7131，回读还是 200px；112px 回读还是 112px。外部验证只做到「文件仍是合法 `.xlsb`」：LibreOffice 能打开、能转出 `.ods`，但 LO 的 `.xlsb` 导入本身不认列宽（转出来的 `content.xml` 里所有列都挂 `co1` 默认样式），而这台机器上没装 Excel，所以「Excel 里宽度真的显示出来了」这一步没在本机验过。

### 二、百分比补到两位小数

`QRefFormatNum` 的百分比分支以前是 `%.1f%%`，屏幕上 `37.5%`，可是同一格存成 `.xlsx` / `.xlsb` 用的是 `numFmtId 10`（`0.00%`）、存成 `.ods` 声明 `number:decimal-places="2"`——自己在 Excel / LibreOffice 里打开就变成 `37.50%`，同一份文件在两个软件里宽度不一样。现在统一成 `%.2f%%`，显示与文件声明一致。

### 三、校验

- `tests/test33` 双端 269 项 `ALL OK`（新增 10 项：列宽记录条数与列号、两列 `coldx` 数值、读写宽度一致、默认宽不漂、百分比显示文本）；
- Linux `--ledger-check` = `export=1 import=1 sheet=1 cmt2=2 track=1 rev=1`，`--ods-check` = `export=1 import=1 sheet=2 cmt2=2 track=1 rev=1`，与 4.7 一致。

### 这一版没碰的

- `.xlsb` 的行高：导入不读、导出不写，仍然是统一 300 twips；
- 对齐、字体、底色：模型里还是没有字段，`.xlsb` 也不写这些；
- 列宽的「最佳适应」：只按模型里存的像素宽写，不按内容算。

**4.7 — Linux 稳定版：字体兜底、命令行、每 60 秒自动备份（Windows / Linux 同一版号）**

这一版不添格式，专门修 Linux 上的稳定性短板，并把上架应用商店要的材料备齐。

### 一、中文字体兜底链

以前 Linux 外壳把字体名写死成 `Noto Sans CJK SC`，发行版没装这套字就整屏方块。现在换成一条兜底链，Pango 会顺着往后找：

`Noto Sans CJK SC → Source Han Sans SC → Noto Sans SC → WenQuanYi Micro Hei → WenQuanYi Zen Hei → Microsoft YaHei → DejaVu Sans`

deb 里同时加了 `Recommends: fonts-noto-cjk, fonts-wqy-microhei`，装包时能顺手把字体带上。

### 二、命令行先解析，再开窗口

```
quiddre-officer --version      # Quiddre Officer 4.7，不需要图形界面
quiddre-officer --help         # 用法与全部开关
quiddre-officer --nope         # 不认这个参数：--nope，退出码 2
```

三处是真 bug 的修法：

- `--help` / `--version` 在 `XOpenDisplay` 之前处理，没有 DISPLAY 的服务器上也能看到版本，不会卡死；
- 以前不认的开关会被 `DoOpenPath()` 当成文件名去打开，现在先查白名单，不在白名单里就报错退出（退出码 2）；
- 没有 DISPLAY 时不再只甩一句 `cannot open display`，分「没设 DISPLAY」和「设了但连不上」两套提示，并给出三条出路（`--version` / `--help` / `--printpdf`）。

### 三、自动备份：每 60 秒，崩溃后捞回来

Linux 主循环是 500ms 一跳，每 120 跳（60 秒）比一次内容指纹（FNV-1a，跑段落文字 / 单元格文字 / 幻灯文字框）：

- 备份目录 `$XDG_DATA_HOME/quiddre-officer/autosave`（缺省 `~/.local/share/quiddre-officer/autosave`），文件名 `autosave.qrof` / `autosave.qref` / `autosave.qrsl`；
- 只备份自家的三种格式，`.docx` / `.xls` 这些回原格式写风险太大，不碰；
- 改动过才写，指纹没变不落盘；
- 下次启动时没带文件名、且三份内容都还是空的，就把备份捞回来，状态栏提示「已把上次未保存的内容从自动备份里捞回来，记得另存」；
- 存盘成功后把备份删掉，不会下次又拿旧内容来问。

Windows 侧同一套逻辑，走 `WM_TIMER`（530ms × 113 跳），备份落在 `%LOCALAPPDATA%\QuiddreOfficer\autosave`，启动时发现备份就直接捞回，标题栏改成「已从自动备份捞回（记得另存）」，捞完即删备份。

### 四、上架 Linux 应用商店的材料

- 新增 `packaging/linux/quiddre-officer.metainfo.xml`（AppStream 元信息，含中文介绍、两张截图、分类与关键字），deb 会装到 `/usr/share/metainfo/`；
- 新增 `packaging/linux/flathub/io.github.lzm_python.QuiddreOfficer.yml`（flatpak-builder manifest）与 `packaging/linux/snap/snapcraft.yaml`（Snap，classic 授权）；
- 新增 `packaging/linux/STORE.md`，写清深度商店 / 星火商店、Snap Store、Flathub 三条路的提交流程与审稿会问什么；
- 截图落在 `docs/shot-sheet.png`、`docs/shot-doc.png`；
- deb 依赖从 6 个补到 18 个：以前缺 `libxext6`、`libxrender1`、`libpng16-16`、`libharfbuzz0b`、`libfontconfig1` 这些间接依赖，干净 Debian 上装完会缺库起不来；`libjpeg` 写成 `libjpeg62-turbo | libjpeg-turbo8` 两种发行版名都认；`Section` 从 `editors` 改成 `office`。

### 五、这一版没碰的

- `.xlsb` 仍不写 `BrtColInfo`（列宽只读不写，数字长了会被挤成 `###`）；
- `QRefFormatNum` 的百分比还是 `%.1f`，显示 `37.5%`，与 Excel/LO 的 `37.50%` 差一位；
- 模型仍只有数字格式，对齐 / 字体 / 底色没有字段；
- AppImage 与本地 flatpak 构建没做：这台机器 `apt` 装不上 `squashfs-tools`，等换能装的机器再打。

**4.6 — `.xlsb` 的数字格式：导出带得走、导入认得出（Windows / Linux 同一版号）**

4.5 收尾时把 `.xlsb` 挂着「排到 4.6」，这版就补它。`.xlsb` 的 `styles.bin` 一直是最小样式表：`cellXfs` 只有一条、`ifmt` 恒为 0、格子的 `iStyleRef` 恒为 0，数字格式在这条路上等于不存在。

### 一、导出：`cellXfs` 六条，下标就是格式号

`BrtBeginCellXFs` 组里按需写到 6 条 `BrtXF`（`ixfeParent` + `ifmt` + 位域），`ifmt` 直接用内建号，不必再写 `numFmts`：

| `iStyleRef` | `ifmt` | 显示 | 模型里的格式号 |
| --- | --- | --- | --- |
| 0 | 0 | 常规 | 0 |
| 1 | 2 | `0.00` | 1 两位小数 |
| 2 | 4 | `#,##0.00` | 2 千分位 |
| 3 | 10 | `0.00%` | 3 百分比 |
| 4 | 7 | `$#,##0.00`（中文 Excel 显示 `￥`） | 4 货币 |
| 5 | 1 | `0` | 5 整数 |

一格都没用格式的表只写一条 XF，不会凭空变胖。单元格记录 `BrtCellReal` / `BrtCellIsst` 的第 5–6 字节是 `iStyleRef`，填上面的下标就能对上。

### 二、导入：`numFmts` 与 `cellXfs` 两段都要扫

- 只有 `BrtBeginCellXFs` 与 `BrtEndCellXFs` 之间那一组是格子能索引的；`cellStyleXFs` 里的 XF 与格子无关，混进来会整体错位。
- `BrtFmt`（记录号 46）是 `ifmt(2) + XLWideString(cch 4 字节 + UTF-16LE)`；别人家的自定义格式号一律 164 起跳，只认内建号会整片落空，所以按 `CodeFmt` 同口径认格式串（货币 > 百分比 > 千分位 > 小数 > 纯整数）。
- UTF-16 里的 `¥`/`$` 高位字节先压成 `0x81` 再进判定，否则 `¥#,##0.00` 会被当成普通数字格式。
- 格式仍要落在 `QRefSetCell` 之后，先设格式再写值会被写值归零（4.4 踩过一次）。

### 三、互认实测

- 我们导出的六格 `.xlsb` 交 LibreOffice 直接打开转 PDF：`1,234.50`、`37.50%`、`88`、`12.30`、`$3.00`，常规格 `1234.5`。
- 同一份 `.xlsb` 让 LibreOffice 转成 `.xlsx`，`styles.xml` 里的 `cellXfs` 依次是 `#,##0.00`、`0.00%`、`0`、`0.00`、`\$#,##0.00_);...`、`General`，与写出去的下标一一对上。
- 反向：手工把 `styles.bin` 换成 164 起跳的自定义号（`General` / `#,##0.00` / `0.00%` / `0` / `0.00` / `¥#,##0.00`），读回模型是 `5 / 1 / 0 / 3 / 4 / 2`，与改后的表一一对上。

### 四、自检

- `tests/test33.c` 249 → 259 项，双端 `ALL OK`。新增 10 项：写出六格带格式的 `.xlsb` → `styles.bin` 的 `cellXfs` 里正好 6 条 XF → 读回 `2 / 3 / 5 / 1 / 4`、常规格 0 → 一张全不带格式的表只写 1 条 XF。
- `--ledger-check`、`ods-check` 与前几版一致。

### 五、这一版没碰的

- `.xlsb` 仍不写列宽（`BrtColInfo`），列宽只读不写，数字长了会被列宽挤成 `###`。
- 模型仍只有数字格式，对齐、字体、底色依旧没有字段。

**上一版 4.5 记录如下。**

**4.5 — `.ods` 的数字格式：导出带得走、导入认得出（Windows / Linux 同一版号）**

4.4 把 `.xlsx` 这条路的数字格式补上了，`.ods` 还是一条死路：`odf.c` 里 `number:` 样式数为 0，导出的表在 LibreOffice 里永远是常规，读别人家的 `.ods` 也一律读成常规。

### 一、导出：五条数据样式 + 十五条格子样式

自动样式区里按需写出（这一版只有真用了格式才写，不用的表不会凭空多出样式）：

- 两位小数 → `<number:number-style>` 里 `number:decimal-places="2" number:min-decimal-places="2"`
- 千分位 → 同上再挂 `number:grouping="true"`
- 百分比 → `<number:percentage-style>`，里面 `<number:number>` 加 `<number:text>%</number:text>`
- 货币 → `<number:currency-style>`，`<number:currency-symbol>¥</number:currency-symbol>` + 带千分位的 `<number:number>`
- 整数 → `number:decimal-places="0"`

格子样式 `ce<格式号>_<修订号>`（1–5 与 0/1/2 三层修订底色交叉，共 15 条），都挂 `style:data-style-name` 指到上面那条数据样式；单元格写 `table:style-name="ce2_0"` 就能对上。这样格式与修订底色可以同时存在，不用二选一。

两个坑：百分比里的 `%` 必须写 `<number:text>`，写成 `<text:p>` LibreOffice 不认（实测显示成 `0.38` 而不是 `37.50%`）；`xmlns:number` 与 `xmlns:text` 各只能声明一次，重复声明会让整份 XML 直接打不开。

### 二、导入：两份文件都扫

- 先扫 `styles.xml` 的 `office:styles`，再扫 `content.xml` 的 `office:automatic-styles`——LibreOffice 把货币样式这类共用的数据样式放在 `styles.xml` 里，只扫 `content.xml` 会漏。
- 数据样式按标签认：`percentage-style` → 百分比、`currency-style` → 货币；`number-style` 的小数位与千分位挂在里面那层 `<number:number>` 上，不在外层 `style:style` 标签上，要往里看一层。`number:grouping` 的值是 `true`/`false`，不能当数字读。
- 再由 `style:style` 的 `style:data-style-name` 把格子样式名对到格式号，单元格的 `table:style-name` 一查就得。格式仍然落在 `QRefSetCell` 之后。

### 三、互认实测

- 我们导出的五格 `.ods` 交 LibreOffice 转 PDF，渲出来是 `1,234.50`、`37.50%`、`88`、`12.30`、`¥3.00`，常规格仍是 `1234.5`。
- 反向：把我们的 `.xlsx` 用 LibreOffice 转成 `.ods`（数据样式在 `styles.xml` 里的 `N1`/`N4`/`N11`/`N123`）读回模型，五个格式是 `2 / 3 / 5 / 1 / 4`，常规仍是 0。

### 四、自检

- `tests/test33.c` 239 → 249 项，双端 `ALL OK`。新增 10 项：写出五格带格式的 `.ods` → `content.xml` 里有 `number:percentage-style`、`number:currency-style`、`number:grouping="true"`，格子样式 `ce2_0` 定义与引用都在 → 读回 `2 / 3 / 5 / 1 / 4`、常规格 0。
- `--ledger-check` 与 `ods-check` 与前几版一致。

### 五、这一版没碰的

- `.xlsb` 的数字格式仍不处理，排到 4.6。
- 模型仍只有数字格式，没有对齐、字体、底色字段；`.ods` 里的那些属性读进来照旧不保留。

**上一版 4.4 记录如下。**

**4.4 — `.xlsx` 的数字格式：导出带得走、导入认得出（Windows / Linux 同一版号）**

4.4 补的是 4.3 收尾时列过的缺口：数字格式（千分位、百分比、整数、货币、两位小数）在 `.xlsx` 这条路上一直是断的——导出端的 `styles.xml` 是固定串，`fonts` 与 `cellXfs` 各一条、`numFmtId` 全是 0、单元格连 `s` 属性都不写；导入端也不读 `s`，存什么读回来都是常规。只有 `.xls` 靠 `FmtOf()` / `XfIdx()` 写得出格式。

### 一、导出：`cellXfs` 从 1 条扩到 6 条

下标直接就是模型的格式号，单元格只要写 `s="k"` 就能对上：

| `s` | `numFmtId` | 显示 | 模型里的格式号 |
| --- | --- | --- | --- |
| 0 | 0 | 常规 | 0 |
| 1 | 2 | `0.00` | 1 两位小数 |
| 2 | 4 | `#,##0.00` | 2 千分位 |
| 3 | 10 | `0.00%` | 3 百分比 |
| 4 | 7 | `$#,##0.00`（中文 Excel 显示 `￥`） | 4 货币 |
| 5 | 1 | `0` | 5 整数 |

内建格式号与 `.xls` 侧 `FmtOf()` 的取号一一对应，同一张表另存 `.xlsx` 与 `.xls` 显示一致。每条都带 `applyNumberFormat="1"`，Excel 才会认这个数格式。单元格写出有五个分支（公式、布尔公式、文本公式、纯数字、`inlineStr`），五个分支都补了 `s="k"`。

### 二、导入：内建号反查 + 自定义格式串也认

- 先按 BIFF 内建号反查：1→5、2→1、4→2、7→4、10→3，其余按常规。
- 再读 `<numFmts>` 里的 `formatCode`：有 `%` 认百分比，有 `#,##` 认千分位，有 `0.00` 认两位小数，只有 `0` 认整数，带 `$` `¥` 或高位字节的认货币。这一步不能省——LibreOffice 把格式一律写成 164 起跳的自定义号（165 = `#,##0.00`、166 = `0.00%` …），只认内建号的话别人家文件的格式会整片落空。
- 格式必须落在 `QRefSetCell` 之后：先设格式再写值，写值会把格式归零，这是这一版踩到的坑。

### 三、互认实测

- 我们导出的 `.xlsx`（五格：千分位 / 百分比 / 整数 / 两位小数 / 货币）交给 LibreOffice 转 `.pdf` 渲出来是 `1,234.50`、`37.50%`、`88`、`12.30`、`$3.00`，常规那一格原样是 `1234.5`；转 `.ods` 后 `content.xml` 里数字样式也齐全：`number:grouping` 1 处、`number:percentage-style` 2 处、`number:decimal-places` 3 处，A2 显示成 `1,234.50`，千分位和两位小数都被认了。
- 反向也通：LibreOffice 重写回来的 `.xlsx`（自定义号 165–169）读回来是 `2 / 3 / 5 / 1 / 4`，五个格式一个不差。

### 四、自检

- `tests/test33.c` 229 → 239 项，双端 `ALL OK`。新增 10 项：写一份五格带格式的 `.xlsx` → `styles.xml` 里 `cellXfs count="6"` 且 `numFmtId` 是 4 / 10 / 7 → 单元格上有 `s="2"`、`s="5"` → 读回五个格子的格式号 2 / 3 / 5 / 1 / 4 → 常规格子仍是 0。
- `--ledger-check` 与前几版一致：`export=1 import=1 sheet=1 cmt2=2 track=1 rev=1`，`ods-check` 同样。

### 五、这一版没碰的

- `.ods` 与 `.xlsb` 的数字格式仍然不处理（`odf.c` 里 `number:` 样式数为 0，`.xlsb` 侧没有格式处理）。这两条各自要一套样式表，不是顺手能补的，另开一版。
- 模型里仍然只有数字格式，没有对齐、字体、底色字段——`.xlsx` 里那些属性读进来照旧不保留。

**上一版 4.3 记录如下。**

**4.3 — `.xls` 的行高写得出、读得回（Windows / Linux 同一版号）**

4.3 接着 4.2 补 `.xls` 上的第二处缺口：`.xlsx` 侧早就带着行高走，`.xls` 存回去会把改过的行高丢成默认。

### 一、写出去的是一条 `ROW`

改过行高的行各写一条 `ROW`（`0x0208`，16 字节）：行号、`colMic = 0`、`colMac = 表宽`、`miyRw`、`irwMac = 0`、两个保留字、`grbit`、`ixfe = 15`。

- `miyRw` 以 1/20 点（twips）计，模型里行高是 px，换算就是 `px × 15`：40px → 600、60px → 900。
- `grbit` 固定写 `0x0140`，这一位组合是照 LibreOffice 自产的 `.xls` 反查出来的（它的每一行都是 `0x0140`，改过行高的行只靠 `miyRw` 区分）。
- 默认行高（24px）的行一条都不写，免得整张表凭空多出几万条记录。

### 二、读回来的口径

读侧见 `ROW` 就把 `miyRw` 除以 15 还原成 px，交给 `QRefSetRowH`，与 `.xlsx` 读进来落在同一个字段上；`miyRw` 为 0 的记录跳过（那是被隐藏行的写法，这一版不认隐藏）。上下限夹在模型自己的范围里（最小 24px、最大 600px）。

### 三、实测互认

把 40px 行高的 `.xls` 交给 LibreOffice 转 `.xlsx`，`sheet1.xml` 里那一行是：

`<row r="2" customFormat="false" ht="30" hidden="false" customHeight="true" ...>`

30pt = 40px × 0.75，`customHeight="true"` 说明 LibreOffice 认了这条 `ROW` 是「手工改过的高度」，而不是自己的默认值。

### 四、自检

- `tests/test33.c` 224 → 229 项，双端 `ALL OK`。新增 5 项：写一份第 2 行 40px、第 3 行 60px 的 `.xls` → 记录级正好两条 `ROW` 且行号对得上 → `miyRw` 是 600 / 900 → `XlsLoad` 读回 `QRefRowH` 得 40 / 60 → 没改过的第 1 行读回仍是 24。
- `--ledger-check` 与前两版一致。

### 五、这一版没碰的

- 隐藏行没写：模型里 `hid` 目前只由筛选产生，`.xls` 与 `.xlsb` 的读入都不带隐藏状态，这一版不单开一条只有写没有读的路。
- 列宽只有「全表统一」那套 `COLINFO`，单列自定义宽度仍按默认写（老账，未变）。
- `.xlsb` 的冻结窗格与行高都还没有；`.xls` 的批注形状层（Escher）仍在排队。

**上一版 4.2 记录如下。**

**4.2 — `.xls` 的冻结窗格写得出、读得回**

4.2 补的是「冻结窗格」在老 `.xls` 上的一块缺口：`.xlsx` 与 `.ods` 侧早就带着冻结走，只有 `.xls` 存回去会把冻结丢掉。

### 一、写出去两条记录

冻结行/列不是靠单元格标记，而是靠工作表子流末尾的两条记录：

- `PANE`（`0x0041`）：`x` = 冻结的列数、`y` = 冻结的行数，后面跟 `rwTop`（首个可滚动行）、`colLeft`（首个可滚动列），激活窗格写 `0`。冻 1 行 2 列就是 `x=2 y=1 rwTop=1 colLeft=2`。
- `WINDOW2`（`0x023E`）：`grbit` 的 bit3 就是 `fFrozen`，不带这一位的话 `PANE` 会被当成「只分栏不冻结」；后面同样写 `rwTop`/`colLeft`。

两条记录写在自己那张表子流的 `EOF` 之前；没冻的表一条都不写，免得白塞零值。

### 二、读回来的口径

读侧见 `PANE` 就直接把 `x`/`y` 收成 `frzR`/`frzC`，跟 `.xlsx`、`.ods` 读进来落到同一组字段上，所以打开就冻着、存别的格式也跟着走。

### 三、实测互认

把冻 1 行 2 列的 `.xls` 交给 LibreOffice 转 `.xlsx`，`xl/worksheets/sheet1.xml` 里得到的是：

`<pane xSplit="2" ySplit="1" topLeftCell="C2" activePane="bottomRight" state="frozen"/>`

`state="frozen"`、`topLeftCell="C2"` 都对得上 —— 也就是 Excel / LibreOffice 打开这份 `.xls` 看到的冻结位置与本程序一致。

### 四、自检

- `tests/test33.c` 219 → 224 项，双端 `ALL OK`。新增 5 项：写一份冻 1 行 2 列的 `.xls` → 记录级数出正好一条 `PANE` 且 `x=2`/`y=1`、`WINDOW2` 的 `fFrozen` 位置上了 → CFB 取流 `XlsLoad` 读回 `frzR=1`/`frzC=2`；另写一份不冻的，确认一条 `PANE` 都没有。
- `--ledger-check` 与 4.1 一致：`ledger-check export=1 import=1 sheet=1 cmt2=2 track=1 rev=1`、`ods-check export=1 import=1 sheet=2 cmt2=2 track=1 rev=1`。

### 五、这一版没碰的

- `.xlsb`（BIFF12）还没有冻结窗格的读写，存回去仍会丢。
- `.xls` 的批注形状层（Escher）仍在排队：4.1 只写了批注记录本体，Excel / LibreOffice 打开看不到批注三角。这一版试过把 `MSODRAWING`/`MSODRAWINGGROUP` + `DgContainer`/`SpgrContainer` + `ClientAnchor` 整套照 LibreOffice 自产文件的布局写出去，LibreOffice 回读时无论单形状、逐条交错、加组形状还是加收尾标记，都只认「第一条批注的形状」，多批注文件转 `.ods` 后 `office:annotation` 数恒为 1（单批注文件为 1，属正确）。形状层的写法还没摸对，宁可不发也不发半成品，留到下一版继续。

**上一版 4.1 记录如下。**

**4.1 — `.xls` 的批注写得出**

4.1 收 3.9 留下的那条尾巴：老 `.xls`（BIFF8）以前只能把批注读进来、存回去就丢，现在能写出去。

### 一、写出去的是一条一条的 BIFF8 记录

每条批注写成四段，顺序固定：

- `OBJ`（`0x5D`）：批注形状的占位，只填 `ftCmo`（`ot = 0x19` 就是批注）和一个自增的 `idObj`，形状本身的几何不在这一版里。
- `TXO`（`0x1B6`）：正文头，偏移 10 写字符数。
- `CONTINUE`（`0x3C`）：正文本体，首字节 `01` 表示 UTF-16LE；超过 3000 字会再开一条 `CONTINUE` 接上。
- `NOTE`（`0x1C`）：落格（行、列）+ `idObj`（与 `OBJ` 那个对上）+ 作者（字符数、`01` 标志、UTF-16）。

作者空着不写空名字，读回来按 3.8 的规矩兜「未署名」，跟 `xlsx` / `ods` 侧同一套。

### 二、写到什么程度

- **本程序读得回**：存 `.xls` 再打开，格子、作者、正文、同格多条都在，打开不让标题顶「* 未保存」。
- **别的办公软件打开看不到批注三角**：BIFF8 的批注除了上面四段记录，还要一份 Escher 形状层（`MSODRAWING` / `MSODRAWINGGROUP` + `ClientAnchor` + `ClientData` 里再放一份 `OBJ`），Excel 与 LibreOffice 都靠形状才知道「这条批注该画在哪个格子上」。这一版只写记录本体，没写形状层 —— 实测把写出来的 `.xls` 用 LibreOffice 转成 `.ods`，`office:annotation` 数是 0。所以这份文件在 LibreOffice / Excel 里打开只是普通表格，没有批注；回到本程序才有。形状层留给下一版。
- 同格多条：每条各写一组 `OBJ`/`TXO`/`NOTE`（`idObj` 逐条加一），本程序读得回两条；Excel 一格只认一条，用 Excel 打开只会剩一条。
- 多工作表：每张表的批注写在自己那段子流的 `EOF` 之前，`idObj` 每张表各自从 1 编号，互不影响。

### 三、自检

- `tests/test33.c` 207 → 219 项，双端 `ALL OK`。新增 12 项：写出一份带三条批注的 `.xls`（A1 两条、D3 一条作者空着），再用 CFB 取流读回 —— 验「文件真写出来了」「读得回」「单元格内容没被批注顶掉」「一格两条都在」「作者与两条正文各自对」「空作者兜未署名」「别的格子没被污染」「读进来不顶脏」「记录级数一遍正好三组 `OBJ`/`TXO`/`NOTE`」。
- `--ledger-check` 与 4.0 一致：`ledger-check export=1 import=1 sheet=1 cmt2=2 track=1 rev=1`、`ods-check export=1 import=1 sheet=2 cmt2=2 track=1 rev=1`。

**上一版 4.0 记录如下。**

**4.0 — Excel 365 的线程批注能读进来（Windows / Linux 同一版号）**

4.0 只推进一件事：Excel 365 那套「线程批注」（在 Excel 里叫「对话」）以前打开是空的，现在读得出来。

### 一、线程批注放在包的哪里

跟老式批注不是一个地方，是两处新部件：

- `xl/threadedComments/threadedCommentN.xml`：每条一条 `<threadedComment ref="A1" personId="{GUID}">`，手下有 `<text>`；**回复也各占一条**，靠 `parentId` 串起父子关系。
- `xl/persons/person.xml`：人名表，`<person id="{GUID}" displayName="张三" userId=… providerId=…/>`。批注里只存 GUID，人名要来这里查。
- 工作表自己的 `_rels` 里多一条 `Type` 尾段为 `threadedComment` 的关系，指向上面的 XML —— 这一步不能漏，否则不知道这份表有没有线程批注。

### 二、怎么读

- 扫 `xl/persons/` 下所有 `person.xml` 建 `id → displayName` 表（人名是 UTF-8，转宽字符存）。
- 对每条 `<threadedComment>` 按 `ref` 落到格子，**每条（含回复）各变成一条普通批注**，正文取 `<text>` 里的内容，作者按 `personId` 查人名表，查不到按 3.8 的规矩兜「未署名」。
- 同一格如果既带线程批注、又带老式 `commentsN.xml`（Excel 保存时会同时留一份给旧版兼容），先读线程的，老式那份在同格上跳过，不出现「一句话挂两遍」。

### 三、顺手修掉一个真 bug：老式 `.xlsx` 批注正文一直是空的

以前从 `<comment ` 起找第一个 `<t` 就当正文，可第一个命中的其实是 `<text>` 自己（`<text>` 前四个字符就是 `<tex`），于是 `<text><r><rPr>…</rPr><t>正文</t></r></text>` 这种带格式的批注全被读成空。

现在统一走一个 `XmlText`：先定位 `<text>…</text>`，再从它内部拼各段 `<t>`，一个都没拼到才回退取整段。老式批注和线程批注共用这一套，所以这次不只是新功能，是把旧功能的一个静默错误也修了。

### 四、打开时会说明一句

线程批注摊平以后，回复关系就没了。所以打开带线程批注的 `.xlsx` 时给一句说明：Windows 弹框、Linux 状态栏 —— 「每条（含回复）都按普通批注摊平显示，回复关系会丢；重存成 .xlsx 后也不再是线程批注」。

### 五、写回：变回普通批注

重存 `.xlsx` 时不写 `threadedComments` / `persons`，原来那几条线程批注按普通批注写进 `xl/commentsN.xml` 和 `vmlDrawingN.vml`，Excel 打开能看到批注，但不再是「对话」形态。

### 六、自检

- `tests/test33.c` 187 → 207 项，双端 `ALL OK`。新增 20 项：线程批注的端到端 18 项（造一份带 `threadedComment` 部件和 `persons` 的包 —— A1 一条提问一条回复、B2 一条正文分两个 `<t>` 片段且作者不在人名表里 —— 验证「一条线程摊成两条批注」「同格不重复」「分片段能拼起来」「查不到作者兜未署名」「重存后不带 threadedComments/persons」「摊平后写回普通批注」「普通包不算线程批注」），另加 2 项老式批注正文的回归（带格式的 `<text><r><t>` 现在读得出正文和作者）。
- 老式 `.xls` 的部分仍是 3.9 的 13 项，全部继续绿。

**上一版 3.9 记录如下。**

**3.9 — `.xls`（Excel 97-2003）里的批注读得出来了（Windows / Linux 同一版号）**

3.9 只做一件事：老 `.xls` 文件里的批注，以前打开是看不见的，现在能读进来。

### 一、老 `.xls` 的批注长什么样

`.xls` 是 BIFF8 记录流，一条批注在流里是三段，而且三段的顺序就是配对关系：

- `OBJ`：那个「批注形状」对象，本软件不用它的内容，只当分隔符。
- `TXO`：正文头。字符数在记录体偏移 10（`cchText`），正文不在它自己身上。
- `CONTINUE`：紧跟 `TXO` 的那条 CONTINUE 才是正文。首字节是压缩标志（`01` = UTF-16LE，`00` = 单字节 CP1252），后面才是字符，字符可能跨好几条 CONTINUE。
- `NOTE`：落点。记录体开头是行、列，偏移 8 是作者字符数，偏移 10 起是「标志字节 + 作者」。

所以实现就按「`NOTE` 取最近一条 `TXO` 的正文」配对：`TXO` 记下字符数并开缓冲，`CONTINUE` 往里填，`NOTE` 落到 `QRefCmtAdd`。

### 二、跟别处一致的两个细节

- 作者空着不写空名字，一律兜成 `未署名`，跟 3.8 定的规矩同一套。
- 一格挂多条批注照样留得住：同一格来第二条 `NOTE` 就再 `QRefCmtAdd` 一次，不做覆盖。
- 打开 `.xls` / `.xlsb` 之后把 `dirty` 清零：批注一进来模型就被标脏，标题会顶着「* 未保存」，这一条按 3.7 的规矩补上（`XlsLoad` 收尾、`XlsbLoad` 收尾各一处）。

### 三、写回的限制没变

`.xls` 的写出侧仍然不带批注（BIFF8 写批注要在 CFB 里补 `OBJ`/`TXO`/`NOTE` 和形状流，属于后面版本的事）。所以这份文件如果带批注，存回 `.xls` 时会照 3.7 的规矩提醒一句「这个格式放不下修订和一格多条批注」，不会闷声丢掉。

### 四、自检

- `tests/test33.c` 174 → 187 项，双端 `ALL OK`。新增 13 项：三段字节级解码 6 项（含空记录、短记录不崩），端到端 7 项——用一对最小 BIFF8 工作簿（BOF + BOUNDSHEET + 工作表区）造两个批注落在同一格，验证格子位置、正文、空作者兜底、一格两条，以及打开后 `dirty` 为 0。
- 真文件核对：用 LibreOffice 把带批注的 `.ods` 转成 `.xls`，读出来是 `1 条批注 @(0,0) 作者=未署名 正文=没写作者的一条`，跟原 `.ods` 一致。

**上一版 3.8 记录如下。**

## 当前状态

**3.8 — 批注作者空着有兜底，Excel 共享工作簿不再静悄悄地被断开（Windows / Linux 同一版号）**

3.8 收两件跟别人家文件有关的事：别人文件里批注作者是空的、别人把工作簿设成了共享。

### 一、批注作者空着时统一写「未署名」

- 以前的写法各说各话：`.ods` 空作者写成「批注」，`.xlsx` 空作者写成「Quiddre」，账本读回又兜一次「Quiddre」。同一个空格，三种名字。
- 现在读、写两头都用 `未署名`：`src/odf.c` 的两处读入与 `<dc:creator>` 写出，`src/ooxlsx.c` 的 `CmtAuthorId` 与两处读入。
- 关键点是**不写空元素**：`<author></author>` 和 `<dc:creator></dc:creator>` 在 Excel / WPS / LibreOffice 里会显示成空名字或干脆不显示作者，所以写出前就兜住。
- 实测：导出一份空作者批注的 `.ods`，用 LibreOffice 转成 `.xlsx`，`xl/comments1.xml` 里是 `<author>未署名</author>`。

### 二、共享工作簿读进来时提示一句

- Excel / WPS 的「共享工作簿」会在包里留 `<fileSharing>` 和 `xl/revisions/*`。本软件按普通工作簿读写，重存之后共享关系和「合并工作簿」的修订一定断——以前一声不响，用户以为还连着。
- 新增 `OOXlsxSharedIn()`（纯字符串判断，可单测）与 `OOXlsxWasShared()`（上一次导入的结果）。`OOXlsxImport` 收尾记下这件事；打开 `.xlsx` 时，Windows 弹一次消息框，Linux 在状态栏后面补一句。普通工作簿、`.ods` 都不多嘴。
- 写出侧本来就不带共享痕迹，3.8 把它变成断言：导出的 `.xlsx` 里不含 `<fileSharing>`，也不含任何 `xl/revisions/` 条目。

### 三、自检

- `tests/test33.c` 161 → 174 项，双端 `ALL OK`。新增 13 项：空作者 `.ods` / `.xlsx` 写出与读回 5 项、共享判定 3 项、导出包干净 2 项、包能读回 1 项等。
- `--ledger-check` 输出不变：`export=1 import=1 sheet=1 cmt2=2 track=1 rev=1` / `ods-check export=1 import=1 sheet=2 cmt2=2 track=1 rev=1`。
- 造样本验证：把正常 `.xlsx` 拆包塞进 `<fileSharing>` 与 `xl/revisions/sheet1.xml` 再读，`shared=1`；普通包 `shared=0`。

**上一版 3.7 记录如下。**

## 当前状态

**3.7 — 把 3.6 的三处「说得不对、看着不对、存完没提醒」收掉（Windows / Linux 同一版号）**

3.6 交付时有三个小尾巴：`.fods` 的边界写错了、刚打开的文件顶着「未保存」、存到装不下审阅信息的格式时一声不响。3.7 只做这三件，不加新功能。

### 一、`.fods` 其实早就跟着走了

- `OdsSaveFlat` 一直走的是 `OdsSave` 的同一段正文构建（`g_flatOut=1` 时改走 `FlatWrite` 落成单个 XML）。3.6 重写正文时，多工作表、`<office:annotation>` 批注、`qrNew`/`qrDel` 底色、隐藏账本表全部一起带到了 `.fods`，只是当时那句「.fods 本版没动」写错了。
- 3.7 实测确认：`.fods` 导出后是纯 XML（首字节 `<?xml`，不是 zip），两张用户表 + 账本表都在，账本仍是 `table:display="false"`，批注与修订底色都在；原样读回，表数、表名、一格两条批注、开关、新增 / 删除标记、第二表内容全部还原。
- 这套进 `tests/test33.c`，14 项。

### 二、打开文件后不再显示「未保存」

- 以前的毛病：`QRef` 的 `dirty` 在账本回写（`QRefRevMark` / `QRefCmtAdd` / 3.6 新加的 `QRefEnsure`）里被置 1，导入流程没人清它，于是一打开 `.ods` / `.xlsx` 标题就带 `*`，状态栏写「未保存」——明明什么都没改。
- 3.7 在 `OdsLoadBody` 和 `OOXlsxImport` 收尾各加一句 `s->dirty = 0`。打开是干净的，动手改才变脏。测试里有两条直接断言 `dirty == 0`。

### 三、存到装不下审阅信息的格式时，把话说清

- `.xls` / `.xlsb` / `.et` 这三种容器里没有放修订和「一格多条批注」的位置，以前存完只报「已存回」，用户以为审阅信息也存住了。
- 现在存完先判一次：本表有修订标记，或某格挂了不止一条批注，就多说一句「这个格式放不下修订和一格多条批注，只保住了内容；要留住审阅信息请存 .xlsx / .ods / .qref」。Linux 版走状态栏，Windows 版走消息框。没事的时候不多嘴。

### 四、自检

- `tests/test33.c` 143 → 161 项，双端 `ALL OK`（新增 18 项：`.fods` 14 项 + `dirty` 归零 2 项 + ODS 读入 1 项，另 1 项为分表校验）。
- `--ledger-check` 输出不变：`export=1 import=1 sheet=1 cmt2=2 track=1 rev=1` / `ods-check export=1 import=1 sheet=2 cmt2=2 track=1 rev=1`。
- 界面没有功能变化，不出新截图；`ui36.png` 那张仍然是当前界面。

**上一版 3.6 记录如下。**

## 当前状态

**3.6 — ODS 也能带多工作表、批注和修订（Windows / Linux 同一版号）**

3.4 只把 xlsx 读成多表，3.5 只给 xlsx 补了账本。`src/odf.c` 里的 `.ods` 导出一直是「一张表、不带批注、不带修订」——审阅信息整体静默丢掉，比 xlsx 更狠。3.6 把这条补齐，并顺手修掉三个会让真实文件读错的 ODS 解析问题。

### 一、ODS 写出去：多表 + 批注 + 账本 + 底色

- 多工作表：按 `QREF_MAXSHEET` 上限循环写，每张表自己的列宽 / 行高样式名带表号（`co{表}_{列}`、`ro{表}_{行}`），不再互相串。
- 批注写成 ODF 标准的 `<office:annotation><dc:creator>作者</dc:creator><text:p>正文</text:p>`，放在该格 `<text:p>` 之前。LibreOffice 打开的批注框里能直接看到作者和正文。
- 修订底色：新增 `qrNew`（`#E9F7EC`）、删除 `qrDel`（`#FCF0EF`），与界面上那两个颜色是同一组十六进制值。
- 隐藏账本表 `_qrev`：口径与 xlsx 完全一致（七列「类型 / 表 / 行 / 列 / 作者或类型 / 已处理 / 正文」，`T` 开关、`R` 修订、`C` 批注明细），触发条件也一样。**但隐藏方式换成 ODF 的正解**：`<style:table-properties table:display="false" table:print="false"/>` —— LibreOffice 只认这个，`table:visibility="collapse"` 它另存时会直接丢掉。两个属性一起写，别的阅读器也照顾到。
- 读入按账本还原：切表 → 设开关 → 逐格 `QRefRevMark` → 该格批注删空后按序重建并回填「已处理」。账本不占用户工作表位，读完就丢，认证表头防误吞，用户自己有一张 `_qrev` 就不写账本。
- 只写有内容的范围：以前整块 24 行空白也照写，LibreOffice 打印会多出空白页（实测 4 页变 2 页）。

### 二、顺手修的三个 ODS 解析问题（都会让真实文件读错）

- **重复列 / 重复行被读成 1**：`table:number-columns-repeated` 挂在开标签上，旧代码在关标签路径上取这个属性，永远取不到、退回 1。LibreOffice、Excel 另存出来的 ODS 大量用重复列折叠空格，一错就是整行往左错位。
- **数字判定太松**：`1-3` 这种文本被当成数字，写成 `office:value="1-3"`。LibreOffice 读进来当 1，原文彻底丢。现在改成「整串真能解析成一个数」才按数字写，并且 `office:value` 用 `%.17g` 重新格式化，不拿原文硬塞。
- **空转义**：写批注时把长度传了 -1，`Bw()` 判 `n <= 0` 直接返回，结果是空批注框。改成 `wcslen`。

### 三、实测（这次不是「按结构保证」，真跑了 LibreOffice）

- 本机装了 LibreOffice，用 `soffice --headless --convert-to ods` 把导出的文件**真另存了一遍**：`_qrev` 仍在且仍是隐藏表（`table:display="false"` 被保留）、3 条批注的作者与正文都在、坐标一条不错、`1-3` 与 `S24` 原样还在；再把另存后的文件读回，21 项全过。
- 渲染成 PDF 核对版式：两张用户表各一页，账本表不出现在打印里。
- `tests/test33.c` 从 115 项涨到 143 项，Linux 侧 `ALL OK`。新增 28 项覆盖：两张表都写出去、`_qrev` 存在且折叠不打印、账本表走 `table:display=false`、批注与作者写成 annotation、修订底色样式在、`1-3` 没被写坏、账本记了明细 / 修订行、没写多余空白行、读回表数与表名、一格两条批注、第二条作者正文分开还原、开关与新增 / 删除标记、第二表批注，以及一组「重复列 / 重复行样例」的直接回归。
- `--ledger-check` 多打一行：`ods-check export=1 import=1 sheet=2 cmt2=2 track=1 rev=1`（同一份样例走 ODS，两表、一格两条批注、开关、新增+删除）。

### 四、边界

- **ODS 一格只能挂一条批注**。一格两条时写成一条，正文里用换行把两条接起来、作者取第一条；两条各自的作者、已处理标记只在账本 `_qrev` 里，靠 Quiddre Officer 自己读回来才完整。别的软件看到的是合并后的那一条。
- **ODS 没有 veryHidden**。账本表默认不显示、不打印，但在 LibreOffice 的「工作表 → 显示工作表」里能翻出来。xlsx 那边是 veryHidden，连右键都列不出来。
- `.fods`（flat ODS）跟 `.ods` 共用同一套正文构建，多表 / 批注 / 账本跟着一起走（3.6 交付时这条边界写错了，3.7 更正并补了测试）。
- `.ods` 里多一张表这件事，Excel 打开会当普通工作表列出（无 veryHidden 概念）。

**上一版 3.5 记录如下。**

## 当前状态

**3.5 — 表格修订与一格多条批注改成「隐藏账本表」，扛得住 Excel 另存（Windows / Linux 同一版号）**

3.4 交付时把话说透了：修订和「一格两条批注」写进 xlsx，靠的是私有 `extLst` 和一段合并的 note，Excel / WPS 另存时有权把 `extLst` 整段删掉。3.5 不再跟它抢那段扩展位，换到 Excel 自己一定保留的地方记账。

### 一、账本写进一张 veryHidden 工作表

- 触发条件：工作簿里有任意一格带修订标记、修订开关是开的，或某格挂了不止一条批注。满足就额外写一张 `_qrev` 工作表，`state="veryHidden"`——界面上翻不出来（右键「取消隐藏」里也不列），但另存会原样跟着走。
- 账本一张表七列，每条一行：`T` 记某张表的修订开关、`R` 记某格（表/行/列）的修订类型、`C` 记每条批注的原作者、已处理标记和全文。表头固定「类型 / 表 / 行 / 列 / 作者或类型 / 已处理 / 正文」。
- 读入按账本还原：切到对应表 → `QRefSetTrack` 设开关 → 逐格 `QRefRevMark` → 该格原有批注删空后按账本顺序重新 `QRefCmtAdd` 并回填 `solved`。账本不占用户工作表位，读完就丢掉，二次保存不会越滚越长（连存两次仍是 2 张表、2 条批注、2 处修订）。
- 认表头，防误吞：末位表虽然叫 `_qrev`，但表头对不上就当普通表原样装回去。用户自己就有一张叫 `_qrev` 的表时干脆不写账本（免得同名两张表把文件写坏），退回只靠 `extLst`。
- 两条通道都留着：`extLst` 里的私有 `qr:revs` 照旧写。账本被手工删了还能靠 `extLst` 救回来，反之亦然。
- 边界说清：`.xls` / `.xlsb` 是二进制老格式，没有能放账本的位置，修订在那两种格式里仍然不保留；`.xlsx` 里多一张隐藏表，VBA 能看见它。

### 二、自检

- `tests/test33.c` 从 98 项涨到 115 项，双端 `ALL OK`。新增 17 项都在账本上：账本部件存在、`_qrev` 确为 veryHidden、账本里记了批注明细 / 修订行 / 开关行、抠掉私有 `extLst` 模拟另存、另存写盘、另存后读回仍是一张表、表名照旧、修订开关与新增标记靠账本活下来、一格两条批注靠账本活下来、第二条作者与正文逐条分开还原。
- 新增无头开关 `--ledger-check`（双端）：造一份「一格两条批注 + 修订开关 + 一处新增」的 xlsx，导出再读回，打印 `export=1 import=1 sheet=1 cmt2=2 track=1 rev=1` 就退出。Windows 版把这一行写进 `%TEMP%\qo-ledger-check.txt`，Linux 版打 stderr。
- 界面这一版没有改动，视觉与 3.4 一致，所以不出新截图。
- 顺手修了一处版本号债：Linux 侧 `APP_VER` 在 3.4 漏改，一直停在 `"3.3"`（deb 的版本号来自打包参数，所以只有「关于」和窗口标题错），3.5 双端一起到 3.5。

**上一版 3.4 记录如下。**

## 当前状态

**3.4 — 收掉 3.3 剩下的两处（Windows / Linux 同一版号）**

3.3 交付时留了两处没做透：xlsx 只读第一个工作表、表格修订只活在 QREF 和界面里。3.4 把这两处一起补上。

### 一、xlsx 读入全部工作表

- 新增 `LoadSheetList`：从 `xl/workbook.xml` 的 `<sheet name= r:id=>` 取表名，再去 `xl/_rels/workbook.xml.rels` 把 rId 换成部件路径（相对 `xl/` 解析），最多 `QREF_MAXSHEET` 张。
- 新增 `ReadOneSheet`：把原来只处理 sheet1 的那套（量行列、列宽、行高、合并、格内图片、批注）收成一个函数，按表逐个读进 `QRef` 的工作表槽；读完 `QRefSheetRename` 保留原表名，最后 `QRefSheetSelect(0)` 回到第一张。
- 批注改成按表读：`XlsxReadComments` 不再扫全包第一个 `comments*.xml`，而是从当前 sheet 的 rels 找它自己的 `comments` 关系，多表各挂各的。
- 读不到 `workbook.xml` 时退回原来的 `PickSheet`（sheet1 或第一个工作表），老包照旧能读。

### 二、表格修订写进 xlsx

- Excel 没有单元格级的修订模型，硬造 `w:ins` 那套没有对应物，所以走私有扩展：`BuildSheet` 在工作表末尾写 `<extLst><ext uri="{7D1A3C64-…}" xmlns:qr="https://quiddre.dev/ns/rev"><qr:revs>r,c,k;…</qr:revs><qr:track>0/1</qr:track></ext></extLst>`。
- 读入时 `XlsxReadRevs` 认这段，`QRefRevMark` 逐格还原、`QRefSetTrack` 还原修订开关。往返测试里两张表的包读回来，修订开关、两格修订、表名、第二表内容与批注全部对得上。
- 口径说明：这段是 Quiddre 私有扩展，Excel / WPS 打开时忽略、不影响显示，但它们重新保存后可能把这段删掉；要长久保留修订，存 `.qref`（`QREF 7`）或 `.xlsx` 后别再让 Excel 另存。
- 顺手修了多表导出时每张表都写 `tabSelected="1"` 的小毛病，现在只有第一张表带选中标记，其余是普通 `sheetView`。

### 三、自检

- `tests/test33.c`：98 项，双端 `ALL OK`。新增十项：多表 xlsx 读回、读回两张表、第二张表名、当前表是第一张、修订开关、修订格数、新增格还原、删除格还原、切到第二表内容还在、第二表批注带回来。
- 无头 `--sheet-demo` 现在会多造一张「第二表」（A1=分店、A2=南山、A1 一条批注），打 `sheet-demo cmt=2 cell2=2 rev=2 track=1 sheet=2`；`--sheet2` 启动即停在第二张表，方便截图。
- 截图 `ui34.png`（1360×940，切到「第二表」后的表格视图，A1 带批注红三角，上方仍是表格页命令组）。

**上一版 3.3 记录如下。**

## 当前状态

**3.3 — 修 3.2 的四个边界（Windows / Linux 同一版号）**

3.2 交付时自己列了四处「还没做透」的边界，3.3 按那张清单收干净，不添新功能。

### 一、一格能放多条批注

- `QRefCmt` 的作者放到 32 字、正文放到 512 字；`QRefCmtAdd` 改成永远追加，返回该表批注总数，不再按格覆盖。
- 新增 `QRefCmtCountAt` / `QRefCmtIdxAt` / `QRefCmtDelLast`；`QRefCmtAt` 保留，返回该格第一条的全局下标。
- 界面「删除批注」删当前格最后一条，删完提示「还剩 N 条」；批注列表多条时标「第 k/N 条」。

### 二、批注列表给全文

- 双端都不再截 96 字：Windows 按内容长度动态分配、逐条显示全文；Linux 同样动态拼串，并把全文另写 `/tmp/qo-comments.txt`（状态栏只有 220 字节，装不下长批注）。

### 三、XLSX 一个包带所有工作表

- 导出按 `s->nslots`（上限 `QREF_MAXSHEET`）循环：每表 `xl/worksheets/sheetN.xml` + Content Types override + 自己的 `commentsN.xml` / `vmlDrawingN.vml` / `drawingN.xml`（媒体名 `qimgN_i.ext`），每表 rels 用 rId100/101/102；`workbook.xml` 与 `xl/_rels/workbook.xml.rels` 按表序动态拼 `sheetId`/`rId`，styles 关系排到 `rId(nsheet+1)`。
- 一格多条批注在 OOXML 传统批注里只能是同一个 note：多条按换行合并进一个 `<comment>`，已处理的带 `[已处理] ` 前缀。
- 读入仍是第一个 worksheet（`PickSheet` 未改），多表回读只保留第一表，这是留给后续的边界。

### 四、表格也记修订

- `QRefCellT` 加 `rev`（1 新增 / 2 删除），`QRef` 与 `QRefSheet` 加 `track`；新增 `QRefRevMark` / `QRefCellRev` / `QRefRevCount` / `QRefRevAcceptAll` / `QRefRevRejectAll` / `QRefSetTrack` / `QRefTrack`。
- `.qref` 升到 `QREF 7`：SHEET 块里多 `MARK track=1` 与每处一格 `REV r,c,kind`；CMT 行正文上限放到 511 字、作者 31 字，老文件照旧能读。
- 界面：修订开关打开时改动过的格子自动标新增；删除键/退格在开关打开时把格子标删除（文字留着、变灰加红线），新增格浅绿底、删除格浅红底；接受全部把新增转正、把删除清空，拒绝全部反之。
- 表格视图也补上「审阅」页签（3.2 只有文档页有），六个命令（插入批注、批注列表、删除批注、修订开关、接受全部、拒绝全部）在表格里同样可用；`APP_VER` 双端升 `3.3`。

### 五、自检

- `tests/test33.c`：88 项，双端 `ALL OK`。新增覆盖一格两条批注的计数与索引、删到空再删、300 字长批注、track + 两处 rev、`QREF 7` 往返、接受/拒绝在同一份文件的两次读入上分别验证、两张工作表导出后 `workbook.xml` 有第二表与 `r:id="rId2"`、`sheet2.xml` / `comments2.xml` 存在、`comments1.xml` 里 `ref="B1"` 只出现一次且含两条合并正文。
- 无头 `--sheet-demo`：造 5×4 商品表，同一格两条批注（其中一条 100 多字），修订打开，一格标新增一格标删除，打 `sheet-demo cmt=2 cell2=2 rev=2 track=1`；Linux `--printpdf` 出 66,235 B PDF。
- 截图 `ui33.png`（1360×940，表格审阅页 + 浅绿新增格 + 浅红删除格 + D2 右上红三角）、`ui33d.png`（文档审阅页，同 3.2 视觉）。

## 3.1 — 文档样式与目录（Windows / Linux 同一版号）

3.1 只做两件事：一套能套用的段落样式，一份 Word 认得的目录。

### 一、样式是「写进段落的实际格式」

- 六种内置样式：正文（12pt 宋体，首行缩进）、标题 1（18pt 加粗黑体，段前 18 段后 12）、标题 2（16pt，14/8）、标题 3（14pt，12/6）、目录标题（16pt 加粗居中）、目录条目（12pt，段前段后 2）。
- 套用样式不是挂个名字，而是把这一套字号、加粗、字体、对齐、行距、缩进、段距、颜色直接写进段落与 run。这样排版层、PDF、打印、DOCX 导出都不用认样式表，改完立刻见效果。
- 样式默认值与套用逻辑在 `src/qstyle.c`，模型字段（`QStyle` 六项 + `QPara.sty/tocSrc` + `QDoc.stys[]/tocPar/tocN/tocLv`）在 `src/qdoc.h`。
- `.qrof` 升到 `QROF 6`：新增 `STY <i> size= … name=` 六行记样式表、`TOC par= n= lv=` 一行记目录位置、段落行的 ` sty=` 记样式号；老文件照旧能读，读不到样式就用内置默认。

### 二、目录：点线、页码，加一份 Word 的 TOC 域

- 目录结构是「目录标题段 + N 个目录条目段」，条目文字 = 标题文字 + 点线 + 页码，`tocSrc` 指回标题段，`tocPar/tocN/tocLv` 记账。
- 页码不是估的：`QDocTocUpdate` 拿排版结果 `LayoutTopLine(L, 标题段)` 取该标题落在第几页，再用 `LayoutRangeW` 与 `LayoutCharWEx` 反算点线要填多少个，逐段 `QDocRowSetText` + `QDocApplyStyOne` 写回。
- 重排目录是整体删了重建：新增 `QDocInsPara/QDocDelPara`（会同步平移 `pos/anchor`，删到最后至少保留一段），所以标题改了、正文长度变了，点一次「更新目录」就重新算页码。
- 导出 DOCX 时（`src/oodocx.c`）：段落按 `p->sty` 写 `<w:pStyle w:val="HeadingN"/>`，`styles.xml` 里补 Heading1–3（带 `w:outlineLvl`，Word 才当成大纲级别），目录块前后写 `fldChar begin` + `instrText TOC \o "1-3" \h \z \u` + `separate` … `end`。Word / WPS 打开是真目录，按 F9 能重排。原包自带 `styles.xml` 时只往 `</w:styles>` 前插我们的标题样式，不覆盖别人的整套定义。

### 三、入口与自检

- Windows（`src/main.c`）：开始页新增「样式」组（正文 / 标题 1 / 标题 2 / 标题 3），插入页新增「目录」组（插入目录 / 更新目录），图标为四档长短不同的横线加一份点线条目。
- Linux（`src/platform/linux/main_linux.c`）：同一套按钮与图标；`Makefile.linux` 加 `qstyle.o`，`qdoc.o` 依赖补 `qstyle.h`。
- `tests/test32.c`：31 项，覆盖六种样式默认值、套用后字号/加粗真的落到字符格式、插目录得到 3 条且带点线与 `tocSrc`、`QROF 6` 存读后 `sty/tocSrc/tocPar/tocN/tocLv` 都在、DOCX 导出里有 `pStyle`、`Heading1/3`、`outlineLvl`、TOC 域标记且 `styles.xml` 只闭合一次。Windows 与 Linux 两端都 `ALL OK`。
- 无头自检通道：`--toc-demo --printpdf <出.pdf>`（两端都有）。造一份带标题 1/2/3 的长文档并插目录再出 PDF。Linux（Xvfb）出 145,419 B / 3 页，`pdftotext` 抽出「目录」标题、5 条带点线的条目（Quiddre Officer 3.1、一、段落样式表、1.1、1.2、二、目录）与页码；Windows 出 127,541 B PDF。

## 3.0 — 公式引擎带值类型 + .xlsx/.xls 写活公式 + 三个视图都能打印（同版号）

3.0 按定好的两条主线走：表格公式引擎，打印直出。

### 一、公式引擎（`src/qcalc.c` 整篇重写）

- 值类型从"只有 double"扩成 `数字 / 文本 / 布尔 / 错误` 四类，错误码 `#DIV/0! #VALUE! #NAME? #REF! #NUM! #N/A #CIRC!` 逐格向上传播。
- 函数补齐：`SUM AVERAGE AVG MIN MAX COUNT ABS INT ROUND SQRT IF AND OR NOT MOD MID LEN LEFT TRIM COUNTIF SUMIF VLOOKUP INDEX MATCH IFERROR`，比较运算给布尔值，`&` 拼文本，`%` 取百分。
- 修掉老实现的硬伤：循环引用判定原来用 `s_visit[4096]`、下标 `r*QREF_MAXCOL+c`，行数一过 128 就越界并把环形判定搞错；现在按 `rows*cols` 在堆上开访问状态，环路里所有格一起标 `#CIRC!`。
- 单格引用在标量上下文返回该格的值（原来恒给 0，`IFERROR(A1,…)` 永远走不到备用值）。

### 二、写出去的是活公式

- `.xlsx`（`src/ooxlsx.c`）：公式格写 `<c r=".."><f>公式</f><v>缓存值</v></c>`，普通数字格写 `<v>`，并在 `workbook.xml` 加 `<calcPr calcId="0" fullCalcOnLoad="1"/>`——Excel / WPS 打开是真公式，不是一串文本。
- `.xls`（`src/xlspg.c` 新建 + `src/xlsw.c`）：新增公式文本 → BIFF8 `ptg` 翻译器，认得数字、文本、引用/区域、`+ - * / ^ &`、比较、正负号、百分号，以及 `COUNT IF SUM AVERAGE MIN MAX SQRT ABS INT ROUND MID LEN AND OR NOT MOD`，统一用 `ptgFuncVar` 带参数个数；翻得动就写 `FORMULA (0x0006)` 记录（带缓存结果），跨表引用和冷门函数翻不动就退成"只写数值"，文本结果写字符串。
- 顺手修了 `.xlsx` 读取端一个老 bug：`<c>` 属性解析没有限定在本格范围内，`A1` 这种没写 `t=` 的数字格会被后面格子的 `t="inlineStr"` 顶掉，公式格的 `<f>` 还被当文本读。现在每格先切出本格 XML 段再取属性。

### 三、打印直出（三个视图各一套分页）

- 文档沿用原来的 `PrintPages`：按版心把排版结果映射到打印机 DC，矢量字。
- 表格（`PrintSheetPages`）：自己分页——先按可用宽度切列组、再按可用高度切行组，每页带列标、行号、格线、右对齐数字，页脚写文件名与"第 N / M 页"。逻辑页按纸张方向取 A4（纵向 794×1123、横向 1123×794 @96dpi），再等比映射到整张可打印区，不会被裁掉。
- 幻灯片（`PrintSlidePages`）：一页幻灯一页纸，按长边缩放进版心，框、形状、图片、文字都走矢量绘制。
- 这两个新绘制同时被「导出 PDF」复用：表格和幻灯片在各自视图里导出 PDF 得到的就是打印那份页面，`.xlsx/.qrsl` 不用先转文档。
- Linux（`src/platform/linux/main_linux.c`）：文档仍走 cairo PDF 后端；表格 `PrintSheetPdf`、幻灯 `PrintDeckPdf` 各写一份 cairo PDF，再 `lp` 交系统打印、没装打印机时 `xdg-open` 打开预览。打印文字必须给 PDF 的 cr 单独建 PangoLayout（屏幕那个 `g_uiLay` 绑在 `g_cr` 上，拿去画 PDF 会崩），并补了漏掉的 `<cairo/cairo-pdf.h>`。

验证：
- `tests/test30.c` 引擎自检 24 项 `ALL OK`（含 SUM/AVERAGE/COUNTIF/SUMIF/VLOOKUP/INDEX/MATCH/MID/LEN/LEFT/TRIM/错误传播/IFERROR/循环引用/缓存数值）。
- `tests/test31.c` 落盘自检：`.qref` 存读后公式还在、值还对；`.xlsx` 解包确认 `<f>`/`<v>` 都在且读回 `SUM=6 / SUM*2=12 / IF=便宜`；`.xls` 字节流里确有 `0x0006` FORMULA 记录且 `XlsLoad` 读回值一致。Windows 与 Linux 两端都 `ALL OK`。
- `--printpdf <出.pdf>` 自检通道（两端都有）：Windows 用「Microsoft Print to PDF」静默出页，表格 2 页、幻灯 2 页；Linux 在 Xvfb 下出表 67,956 B、幻灯 122,985 B，`pdftotext` 能抽出格内容与页码。

已知边界：合并单元格在打印里按普通格画（字在左上格、格线照旧穿过）；`.xlsb` 尚未写公式记录；跨表引用在 `.xls` 里只保数值。

**2.9.5 — 另存为下拉直接能选 WPS 模板后缀（Windows / Linux 同一版号）**

2.9 解决了"打开 .wps/.wpt/.et/.ett/.dps/.dpt 时按容器认路"，但另存为只能选 QROF/QREF/QRSL 或 Office 壳，想把当前文档存成 WPS 模板得手打后缀。本版把模板后缀进过滤器。

Windows（`src/main.c`、`src/slwin.h`）：
- 三个另存为过滤器抽成 `FILTER_DOC_SAVE / FILTER_SHEET_SAVE / FILTER_DECK_SAVE`，文档组在 `qrof` 之后插 `WPS 文字 (*.wps;*.wpt)`，表格组插 `WPS 表格 (*.et;*.ett)`，演示组插 `WPS 演示 (*.dps;*.dpt)`（`PowerPoint (*.pptx)` 保留成第三项）。
- 后缀不再靠 `lpstrDefExt` 兜底，改成 `PickPath` 记下 `nFilterIndex`，再用 `ApplyPickExt` 从第 idx 组通配里取后缀补上：`*.*` 这类不补，已经带后缀的一律不改。
- 修 `SlideSave` 的老写法：原来只要路径不以 `.qrsl` 结尾就 `wcscat`，用户选 `abc.dps` 会变成 `abc.dps.qrsl`；改成 `ApplyPickExt` + 只为"完全没有后缀"补 `.qrsl`。
- 新增 `WpsForgetDoc / WpsForgetSheet / WpsForgetDeck`：上一份文件认到的壳不能沿用。打开过 `.wps`（DOCX 壳）再新建文档存 `.wpt`，原先会把 DOCX 写进 `.wpt`；现在 `DoNew`、`SheetNew`、`SlideNew`，以及 `LoadAny` 顶部每开一份文件都先清三家记忆。
- 内部自检 `--picktest`：三份过滤器各跑 idx=1..4，验证"选 WPS 文字补 `.wps`、选 WPS 表格补 `.et`、选 WPS 演示补 `.dps`，自带后缀不动"。

Linux（`src/platform/linux/main_linux.c`）：Linux 端另存为是文本输入提示、没有过滤器对话框，所以做的是同一件事的两处对齐——
- 三条保存提示改成列全后缀：文档 `.qrof / .wps / .wpt / .docx / .odt / .pdf …`，表格 `.qref / .et / .ett / .xlsx`，演示 `.qrsl / .dps / .dpt / .pptx`。
- 补后缀判据由 `strstr(path, ".qrof")` 换成 `PathHasDotExt(path)`：只在整条路径完全没有扩展名时才补默认后缀，手打的 `.wpt/.ett/.dpt` 不会再被叠一层。
- `DoNew`、`DoOpenPath` 同样先 `WpsForget*`。

验证：
- Windows `--picktest` 输出 `doc idx=1→abc.qrof, 2→abc.wps, 3→abc.docx, 4→abc.odt`；`sheet 1→abc.qref, 2→abc.et, 3→abc.xlsx`；`deck 1→abc.qrsl, 2→abc.dps, 3→abc.pptx`；三组"自带后缀 idx=2"保持 `abc.qrof`。
- `tests/test29.c` 追加"新建文档直接另存为模板后缀"：`.wpt / .ett / .dpt` 各存一次、读回一次，文件头必须 `D0 CF 11 E0`（Word / Excel / PPT 97 二进制，不能是 ZIP），两端都打印 `模板另存为：.wpt 存=1 读=1 OLE2=1；.ett 存=1 读=1 OLE2=1；.dpt 存=1 读=1 OLE2=1` 并 `ALL OK`。
- `--save` 回归不变：`w1.wps exit=0`、`w2.wps exit=0`、`s1.et exit=0`、`p1.dps exit=0`、`w5.wps exit=2`（私有只读）。

**2.9 — WPS 家族格式按容器认路（Windows / Linux 同一版号）**

`.wps / .wpt / .et / .ett / .dps / .dpt` 这六个后缀不能当格式看：同一个后缀背后可能是 OLE2 老二进制、ZIP 包、RTF、HTML / MHT、纯文本五种壳。本版不做"按后缀硬套"，改成先认容器。

认的顺序（`src/wps.c`）：
- 文件头 `D0CF11E0` → OLE2。开目录看流名：`WordDocument` 走 Word 97 通道，`Workbook / Book` 走 Excel 97 通道，`PowerPoint Document` 走 PPT 97 通道；三条都没有就是老 WPS 私有二进制。
- 文件头 `PK` → ZIP。看部件：`word/document.xml` 是 DOCX 壳，`xl/workbook.xml` 是 XLSX 壳，`ppt/presentation.xml` 是 PPTX 壳。
- `{\rtf` → RTF；头 512 字节里有 `MIME-Version` / `Content-Type: multipart` → MHT；有 `<!doctype html` / `<html` → HTML；其余按纯文本（UTF-8 / GBK / UTF-16 自动判）。

私有二进制（OLE2 里没有上面三条 Office 流）只读导入，按流提取文字：
- 流名像文字的先要（`Text / Content / Document / Word / Body / Main / Doc`），只要这类流里有收成就只用它，避免把图片、属性流里的碎片一起倒出来；一条都没有才退回"所有流尽力提取"。
- 每条流先按 UTF-16LE 扫，扫不出再按 GBK 扫；扫描时全角标点（`：` `，`）不再被当成非法字符切断，行内标点原样保留。
- 每行还要过两道筛：中文行至少两个汉字，英文行至少八个字母、两个空格、有小写且字母加空格占八成；前面带一串二进制残渣的，从第一个汉字起截掉。整条流有一句像真文字才收，随机二进制凑出来的字母串带不进来。
- 提取结果排成段落；表格私有二进制排成一行一条、落在 A 列。

存回：
- 打开时认到哪种容器，保存就写回哪种，后缀不变：Word / Excel / PPT 97 二进制各自回写，DOCX / XLSX / PPTX 壳写回同族 OOXML，RTF / HTML / 纯文本按原样写回。
- 私有二进制只读，保存返回失败，提示另存为 `.docx / .xlsx / .pptx / .qrof / .qref / .qrsl`。
- 没打开过就直接「另存为」这六个后缀的，按 Word 97 / Excel 97 / PPT 97 写（和 WPS 自己的别名习惯一致）。

接线：`main.c` 的 `LoadAny` 与文档 / 表格 / 演示三个保存分支、`slwin.h` 的 `SlideSave`、Linux 壳的 `DoOpenPath / QrefOpenPath / QslOpenPath` 与 `DoSavePath / QrefSavePath / QslSavePath` 都加了 WPS 分支；两端 `APP_VER` 升 `2.9`。

端上自检：`--save` 通道不再绕开 WPS 分支，直接走和界面保存同一套分派（`.wps/.et/.dps` 交给 `wps.c`，其余仍回老路径），私有二进制在自检里同样拒绝保存、退出码 2；Windows 与 Linux 各跑一遍，`.wps/.et` 的失败提示改成「私有二进制只读，请另存为」而不是笼统的「无法写入文件」。

验证：`tests/mk29.c` 造十份样本（五种壳各一份，Word / Excel / PPT 二进制一份，私有二进制两份），`tests/test29.c` 逐个打开（两端共用同一份 `mk29.c`，靠 `CFBP()` 宏在 Windows 拿宽路径、Linux 拿 UTF-8）：十份全认出；`w1.wps`（Word 二进制）读→存→再读段落 4、字 39 一致；`w2.wps`（DOCX 壳）存回后仍是 ZIP 壳、段落 3 一致；`w5.wps`（私有二进制）读出 3 段中文、存回按约定失败。

**2.8 — 国产 UOF 流式文档（标文通）文字处理读写（Windows / Linux 同一版号）**

补上国内标准这条线：UOF 是中文元素名的 XML 文档格式，1.x 单文件、2.0 / 3.0 起 zip 装包，本版做文字处理部分。

格式识别（`src/uof.c`）：
- 先看文件头一个非空字节是不是 `<`：是就当单文件 XML（UOF 1.0 / 1.1，也兼容被人改了后缀的单文件包）；不是就按 zip 解。
- zip 里优先取根 `content.xml`；没有就按 `worksheets/sheet%d/content.xml` 逐张吃（`.uos` 系列落到这条路）。
- 后缀认 `.uof / .uot / .uof3 / .uot3 / .uott3`（文字）、`.uos / .uos3 / .uost3`（表格）、`.uop / .uop3 / .uopt3`（演示）。

读（按标签扫描，不做完整 XML 解析）：
- `字:段落` 断段，`字:文本串` 收文字，`字:制表符` 转 `\t`；表格单元格里出现 `字:数据` 也当文字收。
- 换行符 `字:换行符 / 字:换行`：模型没有"段内软换行"，段外断成新段落，格内退化成空格（不然会把表格行拆坏）。
- `字:文字表 / 字:行 / 字:单元格` 三层先攒在内存里，攒完一次 `QDocInsertTable` 建成真表格（行超 64 或列超上限就退回"一行一段落、格用 `QCELL_CH` 隔开"），不会像早先那样一行一个表。
- `字:段落属性 / 字:字体_4128 / 字:大纲级别` 这类"属性"元素整段跳过，不把 `1` 这种级别值当正文吃进来（这是第一版真踩到的坑）。
- XML 实体与数字引用（`&amp;` `&#x4E2D;`）自解，UTF-8 多字节按整字转宽字。

写（UOF 3.0 包，store 打包）：
- `uof.xml`（顶层信息，`uof:版本="3.0" uof:类型="文字处理"`）+ `content.xml`（`字:文字处理文档` / `字:正文` 下逐段 `字:段落`）+ `_meta/meta.xml`。
- 连续含 `QCELL_CH` 的段落合并成一个 `字:文字表`，每段一行；行尾空单元格剪掉。
- 尾部空段落是模型的收尾空行，不写出去，否则来回一趟多一段。
- 存回原文件前先备份 `.bak`。

口径（写进本版边界，后面别当成 bug 报）：
- UOF 的字符属性（字体、字号、颜色）、式样继承、页眉页脚、脚注、图片一律不读不写，正文文字与表格结构是全部。
- `.uos* / .uop*` 只读：把工作表 / 演示里的文字按行取出来排成表格或段落，单元格结构与幻灯片版式不保。
- `.uof*` 写出去的是 UOF 3.0 结构；UOF 1.x 的文件读进来后另存也按 3.0 出（1.x 单文件不再生成）。

接线：`oofile.c` 的 `OFKind / OFDocOpen / OFDocSave`、`main.c` 的 `LoadAny` 与另存过滤器、Linux 壳 `OpenFile` 与 `DoSavePath` 都加了 UOF 分支；两端 `APP_VER` 升 `2.8`。

验证：`tests/test28.c`（dump / 读后存回 / 转 QROF），Linux 侧样本三份——单文件 `.uot`（含标题级别、实体、换行、制表、两行两列表格）、同构的 `.uot3` zip 包、`.uos3`（工作表目录 + `表:数据` 单元格）——三份都读出；`.uot3` 做了"读→存 UOF 3.0→再读"回环比对，段落数 6、字数 54 一致；转 `.qrof` 后用 `qrender` 出图确认表格按真表格画（表=1，两行两列带边框）。

本版体积：Windows exe 1,895,913 B、Setup 2,579,416 B、portable 1,361,976 B；Linux 二进制 827,040 B、tar.gz 1,167,779 B、deb 855,652 B。

**2.7 — 邮件、日历名片、固定页与两个画布尾巴（Windows / Linux 同一版号）**

这一版补齐 Office 常打交道但本程序此前没有的四类文件，文件本体一律当成"能读能改的文本流"，不追原版排版几何。

邮件 `src/more27.c` 的 `EmlLoad2 / EmlSave2`：
- 真 MIME 递归：`multipart/*` 按 `boundary` 逐段下钻（深度上限 8），`text/plain` 优先落正文，只有 `text/html` 时才用 `HtmlToText()` 去标签兜底；其余段按 `Content-Disposition: filename=` 或 `Content-Type: name=` 记成附件清单，只记名字与体积。
- `base64 / quoted-printable` 自解，`=?UTF-8?B?...?=` 头部编码自解（裸 UTF-8 按整字解码，不逐字节切）。
- 打开后文档开头就是 `主题：/发件人：/收件人：/抄送：/日期：`，下面正文；存回 `.eml` 时把这几个头还原成 MIME 头，`Content-Type: text/plain; charset=UTF-8`，附件清单段不写回（附件本体已经不在文档里，写回去是假的）。

Outlook `.msg`（只读）：走既有 `cfb.h` 直接读复合文档里的 `__substg1.0_0037 / 1000 / 1013 / 0C1A / 0C1F / 0E04 / 0E03` 流，正文没有纯文本就用 HTML 流去标签；附件按流名 `_3707`（名字）+ `_3704`（体积）配对成 `附件：名字  体积` 一行。

日历 `.ics` 读写：先做折行还原（RFC 5545 续行），`BEGIN:VEVENT` / `BEGIN:VTODO` 之间收 `SUMMARY / DTSTART / DTEND / DUE / LOCATION / ORGANIZER / ATTENDEE / DESCRIPTION / RRULE / UID / STATUS / CATEGORIES`；`20261225T100000` 显示成 `2026-12-25 10:00`，转义 `\n \; \, \\` 还原。待办认 `VTODO`，只写 `DUE:`，不写 `DTSTART/DTEND`。存回时按文档里的标签反向拼属性，原有的 `UID` 沿用，没有才现生成 `qo-YYYYMMDDTHHMMSS-NNN@quiddre`。`RRULE` 只原样保留字符串，不展开实例。

名片 `.vcf` 读写：`BEGIN:VCARD` 块收 `FN / N / ORG / TITLE / TEL / EMAIL / ADR / URL / NOTE`，多电话多邮箱用 `；` 合并在同一段，存回时再拆成多条 `TEL:` / `EMAIL:`；`ADR` 的七段结构空段直接丢掉，写回用分号分隔。

固定页 `.xps / .oxps`（只读）：`oozip` 解包后逐张 `.fpage` 扫 `<Glyphs UnicodeString="...">`，按 `OriginY` 变化断行、同一行小段补空格；`<ImageBrush ImageSource="...">` 的图取出来追加到文末（620×440 档）。不做 XAML 几何/Path 渲染，口径是"文字重排 + 图片后置"，和 `.pdf` 导入一致。

两个画布尾巴：
- 插文档图不再写死 700×420，改成按版心自适应（宽取 `QDocCW()-12`，高按画布比例，超高反过来按高缩，下限 120×90）。
- 插幻灯按住 `Ctrl` 点按钮 = 铺满画布档（宽度顶满，高度按画布比例算），不按则还是 84%/78% 居中；状态栏分别提示"铺满画布档"/"按住 Ctrl 可铺满"。

接线：`oofile.c` 读写分派、`main.c` 的 `LoadAny`、Linux 壳 `OpenFile` 与 `DoSavePath` 三处都加了口径；`.msg / .xps / .oxps` 存回明确拒绝（只读格式）。

验证：`tests/test27.c` 单独测试器，Linux 侧五个样本（两事件一待办的 `.ics`、两张卡的 `.vcf`、嵌套 multipart + base64 正文 + RFC2047 主题 + 附件的 `.eml`、`cfbw` 现造的 `.msg`、两行文字一张图的 `.xps`）全部读出，`.ics / .vcf / .eml` 做了"读→存→再读"回环比对；Windows 侧用自建 `shot.exe` 抓图确认 `.eml` 主题、`.ics` 版式、`.msg` 头与附件清单。

### 2.6

**2.6 — 图表联动：导图一键转幻灯大纲、图插文档、图插幻灯片（Windows / Linux 同一版号）**

图表不再只是"导出一张图"，三条出口都接到成品文档上。

模型层（`src/qrdm.c` / `src/qrdm.h`）：
- `QdOutlineSlides(const Qd *d, QSl *s)`：只吃思维导图（`kind==1`），流程图返回 0。根节点当封面（标题=根文字，正文=`一级分支 N 条 · 节点 M 个`），每个一级分支各开一页（标题=分支文字），分支下的后代按层级缩进两格、`· ` 前缀当要点写进正文框。
- 内部 `QdParentOfId` 沿 `parent` 链上溯算后代深度，带环保护；`qrdm.h` 为此 `#include "qsl.h"`，图表层第一次反向依赖幻灯片模型。

两个外壳（`src/diawin.h` / `src/platform/linux/dia_linux.h`）都加三个按钮「转幻灯 / 插文档 / 插幻灯」，共 17 个：
- 转幻灯：先把导图渲成 PNG 存进内存，转完把 `g_pageTab` 切到幻灯片页，页数按大纲算（4 节点样本 → 3 页）。幻灯片还是初始空页时先当空白处理，转完顶掉那页，不留"幻灯片标题"。
- 插文档：`QDocInsertImageBytes` 700×420 档插在文档光标处，插完切回文档页并 `AfterEdit()` 记一次撤销。
- 插幻灯：图按 84%/78% 居中放进当前页；**当前页已经有文字就自动在后面新起一页**再放图，免得图压着正文（这条两端同步）。

两行工具栏：17 个按钮在 1064 宽的客户区一行放不下（14 个到 1026 已经贴边），`DIA_BAR` / `DBAR` 从 46 提到 82，绘制时一行放不下（`bx + bw > 宽 - 10`）就回绕到下一行（`bx=10, by+=37`）。按钮命中判断必须连 `y` 一起判，否则两行 x 区间重叠后永远命中第一行。

提示方式也改了：导入成功、转幻灯、插文档、插幻灯这些"做成了"的反馈从模态 `MessageBox` 改成状态栏文字（Windows 拼在 `节点 N · 连线 M · …` 后面，Linux 走 `Say()`），不再打断操作；出错的警告仍弹框。

踩过的坑：
- Windows 按钮命中只比 `x`：点「转幻灯」实际命中第一行「打开」，弹的是打开文件对话框，一度被当成"功能没生效"。补 `my >= top && my <= bottom` 后正常。
- 导入成功弹的模态框把整条链路挡住：验收时点在图表窗口上的点击全被模态框吃掉，看上去像按钮没反应。提示改状态栏后彻底消失。
- Linux 想删掉初始空白页曾写成 `while (g_deck.p[0].nb > 0) QSlDelBox(&g_deck, 0, 0);`，但 `QSlDelBox` 在 `pg->nb <= 1` 时直接 `return -1` 不删，循环永不退出 → 主线程挂死、窗口整片空白。改成清空文字 `QSlSetText(..., L"")`。
- `fresh` 判据一开始用 `!g_deckInit`，但 Linux 启动阶段 `g_deckInit` 已被置 1，导致多出一页空白；改成按内容判（`np==1 && 第 0 页第 0 框 == L"幻灯片标题"`）。
- Windows 侧 `diawin.h` 调 `AfterEdit` 时它还没定义（在 `main.c` 3833 行），补前置声明才编过。

实测（两端真点）：
- Windows：`x.opml`（根/甲/乙/乙1）→ 点「转幻灯」状态栏出"已转成 3 页大纲"，主窗口切幻灯片页、第 1 页 `根 / 一级分支 2 条 · 节点 4 个`；点「插文档」回文档页、第 1 页出现 700×420 导图；点「插幻灯」自动新起第 4 页、748×421 居中图，右侧面板显示 `图片 960×540 px / 框大小 748×421`。`QuiddreOfficer.exe` 1,838,688 B。
- Linux（Xvfb :78 + xdotool）：同一份 `x.opml` 三步走通，转完标题变 `未命名.qrsl`、缩略栏 4 页，插幻灯落在第 2 页（页 1 有字 → 自动新起一页）。`build/linux/quiddre-officer` 776,032 B。

**2.5 — 图表往外走：正交避障走线 / 吸附对齐 / 键盘流 / 导图与 FreeMind、Markdown、PDF 互通（Windows / Linux 同一版号）**

图表从"画得出来"变成"画得住、换得出去"。模型层（`src/qrdm.c` / `src/qrdm.h`）：
- 正交避障走线 `QdRouteOrtho`：流程图连线先按起止边中点算直角折线，中途撞到节点矩形就往上下或左右让一格再绕，箭头落点始终贴在目标节点边框上。
- 吸附对齐 `QdSnap`：拖节点时坐标按 4 像素网格取整，靠近别的节点的边或中线（阈值 6 像素）自动贴上去，松手就是对齐的。
- 导出 FreeMind `.mm` `QdExportMm`：按 `parent` 还原树，写 `<map version="1.0.1">` 嵌套 `<node TEXT="...">`，`"` `&` `<` `>` 都转义。
- 导出 Markdown `QdExportMd`：一级标题当根，缩进 `-` 出子树，末尾 `## 连线` 收连线清单（`A --标签→ B`，无标签就 `A → B`）。
- 导出 PDF：把当前画布按 DIB / cairo 位图嵌进单页 PDF `QdWritePdfImage`，不引 PDF 库，手写文件头、XObject、流长度。
- 导入 `QdImportMm` / `QdImportOpml` / `QdImportDrawio`：都是只读导进模型，`.mm` 与 `.opml` 按思维导图重排，`.drawio` 保留 XML 里的原始坐标按流程图打开，`&amp;` `&lt;` 一类实体在解析时就还原。

界面（`src/diawin.h` / `src/platform/linux/dia_linux.h`）：
- 工具栏加到 14 个按钮：新建 / 打开 / 保存 / 思维导图 / 流程图 / 加子节点 / 加兄弟 / 改文字 / 删除节点 / PNG / `.mm` / MD / PDF / 导入。
- Tab 走选中框到下一个节点，回车就改名（`QPromptBox` 输入框，能进中文）；Esc 退出编辑，删节点连带删掉它的连线。
- 导图导入后父子线靠连线补：导入完按 `parent` 逐条 `DiaEnsureEdge`，否则节点是散着的（只带 parent 不带 edge 的文件尤其明显）。

踩过的坑（都在 Windows 验收里抓出来的）：
- 工具栏按钮数组还是 2.3 的 `[10]`，2.5 加到 14 个就数组越界，把视图参数 `g_diaScale / g_diaOx / g_diaOy` 写坏，症状是日志算出来 `scale=1.067 ox=20 oy=63`、画布实际落在 `x=897`，节点全被推到窗口右边裁掉；扩到 `[16]` 后正常。
- `.drawio` 导入在 Windows 上直接崩（`c0000374` 堆损坏），栈落在 `QdImportDrawio → free`：`Qd tmp;` 没初始化就传进去，导入函数末尾 `QdFree(d)` 等于 free 栈上垃圾指针。改成导入前先 `QdInit(&tmp, 目标 kind)`；Linux 之前"能跑"只是栈上恰好为零。
- `kind` 语义反了：`0` 才是流程图、`1` 才是思维导图（判据在工具栏高亮 `id==5 && kind==0`），导入时按格式定成 `.drawio → 0`、`.mm` / `.opml → 1`，并按目标 kind 初始化，否则 `.mm` 会被当成流程图排成一列。

实测（两端都跑）：4 节点 3 连线的 `g25.qrdm` 依次点 PNG / `.mm` / MD / PDF → `.mm` 184 B、`.md` 143 B、`.pdf` 1,555,843 B，两端字节数完全一致；`x.opml` / `x.mm` 导入后是横向树 + 曲线分支（`根 → 子一`、`根 → 子二`、`子二 → 孙`）；`x.drawio` 导入保留原坐标、正交折线 + 箭头。Tab / 回车键盘流真点通：点节点出虚线框 → Tab 跳到下一个节点 → 回车弹改名框 → 改完标题挂 `*`。


表格页从"能填数"变成"能整理"。模型层（`src/qref.c` / `src/qref.h`）：
- 排序 `QRefSortRows`：按当前列整行搬移，数字按数值、文字按字典序，空行永远沉底；首行当表头不参与排序，排完把合并区清掉重算。
- 筛选 `QRefFilter`：按当前列做包含匹配、不区分大小写，只隐藏不符合的行（行号不重排，取消筛选原样还原）；首行当表头永远显示。
- 冻结窗格 `QRefSetFreeze`：冻结行数 / 列数随工作表存盘，滚动时冻结带不动；冻结区与滚动区在绘制上分成四个象限分别裁剪，列标与行号也跟着分段画，分界处一条深线。
- 合并单元格：表格页「合并右 / 合并下 / 拆开合并」直接落在选区，合并区画出来是一整块、里面的分隔线被盖掉。
- 文件头升到 `QREF 5`，新增 `freeze R C` 与 `hide r1,r2,...` 两行；旧文件没有这两行照常读。

图表：表格页「图表」弹出图表面板，A 列当标签、B 列当数字（表头那行跳过，筛选掉的行不画），柱状 / 折线一键切换，`存 PNG` 把 1400×800 白底图存到文档旁边（`<名字>-图表.png`）。

踩过的坑：排序时先把整行 `memcpy` 到新数组、再把源格指针置 NULL，否则释放旧表头会 double free；输入框开着时按键原先会漏到格子里（`OnKey` 先分页签再判 `g_promptId`），现在输入框先接管，Esc / 回车 / 退格 / 字符全在框里；冻结窗格第一次把按钮加到了文档表格那一支，页面根本不显示，改到表格页自己那支才出来。

实测（Linux，Xvfb + xdotool 真点）：12 行 3 列样本 → 点 B 列标点「升序」数量变 5,7,8,10,12,20,26,30,33 且商品整行跟着走 → 筛选 `5` 只剩橙子 45 / 柠檬 5（行号跳号保留）→ 留空回车还原 → 冻结首行首列后滚动表头不动 → 合并 A1:B1 存盘字节里有 `MERGE 0,0,0,1`、重开还是一块 → 拆开后该行消失 → 柱状 / 折线切换正常，导出 `sales-图表.png` 1400×800。

**2.3 — QRDM 图表窗口双端落地：思维导图与流程图能开、能改、能存、能导出（Windows / Linux 同一版号）**

自有图表格式正式接进程序。`QRDM`（Quiddre Diagram）按"Q + 三字母"的老规矩命名，流程图和思维导图共用一套模型，靠 `kind=flow|mind` 区分默认布局。

模型层（`src/qrdm.h` / `src/qrdm.c`，零第三方库）：
- 节点存 id / parent / 坐标 / 宽高 / 形状 / 填充色 / 描边色 / 分支色 / 文字；连线存起止 / 走线方式 / 标签；八种节点形状（矩形、圆角、菱形、椭圆、平行四边形、文档形、数据库柱、注释框）。
- 落盘 `QRDM 1` + `kind=` + `nextid=` + 每节点一行 + 每连线一行；引号内支持 `\"` `\\` `\n` 三种转义。
- 颜色字段改成十进制写入：原先写 `%08X`、读 `wcstol` 十进制，`00FFFFFF` 会被当八进制截成 0，存一次颜色就丢；现在两端口径一致。
- 思维导图布局 `QdLayoutMind`：左右发散紧凑树，子树高度递归、同级不重叠、一级分支交替左右并按分支配色，父子连线自动补全。
- 流程图布局 `QdLayoutFlow` 改成按层级 BFS：从根出发一层一列（列距 280 / 行距 120），断开的节点接在最后一层，不再是原来的三列网格。
- 0 字节 `.qrdm` 当空白图打开，没有 `QRDM` 头的文件拒收。

界面：独立的图表窗口（不是第三个页签，避免动主窗口那套 `g_pageTab` 的四十来处判断），自带工具栏十个按钮与状态栏（`节点 N · 连线 M · 思维导图/流程图 · 缩放 · 未保存`）；双击节点、F2、工具栏「改文字」都能改名，走主程序的输入框（能用中文输入法，不再自己吃 WM_CHAR）；画布支持滚轮缩放、按住拖节点、点空白取消选中。
- 加子节点 / 加兄弟都会自动补父子连线；在根上点「加兄弟」按加子节点处理（根没有兄弟），不再凭空多出一个不连线的根。
- 切换模式（思维导图 ↔ 流程图）会把坐标清零按新布局重排，切过去就真的是那个样子。
- 导出 PNG：Windows 走自带的 `pngenc`，Linux 走 cairo 存 `~/文档/图表.png`，1:1、白底、960×540。
- 关联：Windows `register.bat` 里 `.qrdm` 抢默认 + 专用图标（第 11 号），Linux 双击同样进图表窗口。

实测（Linux，Xvfb + xdotool 真点）：开 6 节点样本 → 加子节点 6→7 且连线补上 → 改名成功 → 拖动节点连线跟随 → 删节点 → 导出 PNG 内容正确 → 保存后字节里 `node 7 ... 0 0 4` 位置与颜色都对 → 重开文件布局与拖动结果原样还原 → 切流程图后按层级重排。Windows 侧用 PrintWindow 抓图核对工具栏、节点、连线、分支色（74,144,217 / 67,160,71 / 251,140,0）全部画出来了；模型往返 8 节点 7 连线，`QdSave`→`QdLoad` 0 处不一致。

**2.2 — 一二三档新格式一次接完：模板后缀、表格交换、邮件、StarOffice 1.x、Lotus 1-2-3（Windows / Linux 同一版号）**

这一版按"一二三档全做"的要求，把能自己实现的冷门格式全部落地，新增 `src/ext22.c / ext22.h`（零第三方库，纯 C）。

第一档 · 同族后缀（容器和正体一样，读写都通）：
- 老模板 `.dot .xlt .pot` —— 走 doc / xls / ppt 的同一套二进制通道，打开和存回原格式都认。
- ODF 模板 `.ott .ots .otp` —— 走 ODT / ODS / ODP 同一套读写。
- 别名后缀 `.text`（纯文本）、`.mdown / .mkd`（Markdown）、`.xhtml`（HTML）。

第二档 · 表格交换与邮件：
- `.slk`（SYLK）、`.dif`（DIF）、`.dbf`（dBASE III）读写双向，进 QREF 表格模型，改完能存回原格式。
- `.eml` 邮件：读头部 Subject/From/Date（含 RFC2047 编码、base64、quoted-printable、charset 判定），正文进文档；写侧输出 `text/plain; charset=UTF-8` + `8bit`。

第三档 · StarOffice 与 Lotus：
- `.sxw / .sxc / .sxi`（StarOffice 1.x）：读 zip 里的 `content.xml`，分别喂 Writer / Calc / Impress 的正文解析。
- `.wk1 / .wk3 / .123`（Lotus 1-2-3）：记录式二进制，opcode 0x0D INTEGER / 0x0E NUMBER / 0x0F LABEL / 0x10 FORMULA 取结果值，v3 走多表字节，`.123` 先按 CFB 容器找记录流。

只读导入的格式（`.sxw .sxc .sxi .wk1 .wk3 .123`）在保存时会被明确拦住并提示"请另存为"，不会把自家格式塞进别人的容器。

实测：新格式自测 35 项全绿（SYLK / DIF / dBASE 各写再读回、单元格逐格比对；EML 写再读回；SXW / SXC / SXI 用 ODF 产物改名读入；`.dot / .xlt` 按模板名读老二进制；`.wk1 / .wk3` 自造记录流读数与取文本），ASan 跑一遍 0 报错；旧 56 格式 `loadall` 回归 56 OK / 0 FAIL，12 个 0 字节文件仍全部当空白文档打开。

Windows 侧本机验收：`.slk .dif .dbf .wk1 .wk3 .eml .sxw .sxc .sxi .ott .ots .otp .text .mdown .mkd` 双击或直传参数都能落到 `<文件名> - Quiddre Officer`；`.dot / .xlt / .pot` 按"图标 + 打开方式"处理，默认仍归 Office/WPS，不抢用户已有习惯；`.xhtml` 的默认程序常被浏览器 UserChoice 占着，本版不抢，走「打开方式」或拖进窗口。

本版体积：Windows exe 1,769,225 B、Setup 2,452,728 B、portable 1,298,986 B；Linux 二进制 698,464 B、tar.gz 1,064,713 B、deb 793,618 B。

**2.1.1 — 0 字节文件不再报"不支持这个格式"（Windows / Linux 同一版号）**

用户双击桌面上那个 0 字节的 `.md`，弹"读不出来"。查下来不是关联坏，也不是 md 解析坏，是我们的加载器对 0 字节文件一律判失败——新建一个空文本文件、把后缀改成 `.md / .txt / .csv / .rtf / .html / .json / .qrof / .qref / .qrsl / .wpl`，双击就是一句"不支持"。记事本能打开的东西我们打不开，这是缺陷不是特性。

改成：0 字节一律按"空白文档"打开，直接就能打字。

- `.md`：`ReadText` 原来对 `sz == 0` 直接返回 NULL，调用方走失败分支；现在返回空宽字符串，`MdLoad` 拿到 0 字就 `QDocClear` 交出空白文档。
- `.txt`、`.rtf`、`.html / .htm`、`.wpl`：同样补零字节分支，`ReadAllW` 探不到内容时二次探文件长度，为 0 就当空白文档。
- `.csv / .tsv`：`Slurp` 对空文件返回 NULL，分不清"文件不存在"和"空表"，再 fopen 一次看长度，0 就给一个 1×1 的空格子。
- `.json`、`.qrof`、`.qref`、`.qrsl`：`JReadAll / QrofLoad / QRefLoad / QSlLoad` 各自补零字节分支，分别给 1×1 空格子、空白文档、空白文档、一张空白首页。

实测（Windows 装好版 2.1.1，12 个 0 字节文件逐个走关联双击）：`.md .txt .csv .tsv .rtf .html .htm .json .qrof .qref .qrsl .wpl` 全部落到 `<文件名> - Quiddre Officer`；桌面上那个真实的 `新建文本文档.md`（0 字节）双击直接进编辑。非空样本回归同批：fodt / fods / fodp / pptm / sldm / xlam / docm / doc / xls / ppt / md 11 个全开；Linux 侧 `loadall` 56 个格式重跑 56 OK / 0 FAIL。

本版体积：Windows exe 1,736,087 B、Setup 2,419,590 B、portable 1,279,095 B；Linux 二进制 672,880 B、tar.gz 1,013K、deb 762K。

**2.1 — 全格式自测：56 个扩展名逐个打开，把打不开的和读歪的都修了（Windows / Linux 同一版号）**

这一版没加新格式，专门干一件事：把 2.0 声称支持的每一个后缀都造真样本、逐个打开、逐个存回、再重新读一遍，谁出问题修谁。样本全部由我们自己的写入器或 LibreOffice 7.3.7.2 生成，cd 到 `/tmp/allfmt/corpus` 跑 `loadall` 一次过完 56 个。

- 补齐两壳分派缺口（就是"双击打不开"的真正原因）：Linux 表格侧漏了 `.xlsm / .xltx / .xltm / .xlam`，幻灯侧漏了 `.pptm / .potx / .potm / .ppsx / .ppsm / .ppam / .sldx / .sldm`，文档侧漏了 `.docm / .dotx / .dotm`；Windows 表格侧漏 `.xlam`、幻灯侧漏 `.ppam / .sldx / .sldm`。同一批后缀在两边现在完全对称，打开和保存两条路都认。
- Flat ODF 读歪：`.fodt / .fods / .fodp` 是缩进排版过的 XML，标签之间那些只有空白的换行原来被当成正文塞进去，表格格子会被灌成一堆空格（实测 `甲` `乙` 之间挤了 7 个空格）。现在只含空白且带换行的片段一律按排版空白丢掉，`<text:s>` 里的真实空格照旧保留。
- Flat ODF 存不了：`OFDocSave` 遇到 `.fodt` 原来落到 `QrofSave`，等于把 QROF 二进制写进 `.fodt`，存完自己都读不回来。现在 `.fodt / .fods / .fodp` 走真正的单文件输出：正文构建仍用 `OdtSave / OdsSave / OdpSave` 那三套，根元素从 `office:document-content` 换成带 `office:mimetype` 的 `office:document`，直接落盘不套 zip。LibreOffice 反向读得回来（`.fodt` 转 txt 文字段段对、`.fods` 转 csv 数值对、`.fodp` 转 pdf 12 KB）。
- ODS 一片空白列：LibreOffice 的 ods 在标签里声明 1024 列，原来 `maxCol` 直接顶到上限，打开就是 3 列内容 + 29 列空白。现在落模型前先裁掉尾部全空的行列（纯空格也算空），`s.ods` 从 5×32 变成 3×3。
- 幻灯片标题栏：打开 `.pptx / .ppt / .odp / .fodp` 后标题栏原来一律显示「未命名」（`SetTitle` 只认文档和表格两路，`g_pageTab == 2` 时没取 `g_deckFile`），现在显示真实文件名。
- 往返测试（打开 → 存回原格式 → 重新读）21 个组合全绿：docx / odt / fodt、xlsx / ods / fods / xlsm / xltx / xltm / xlam、pptx / odp / fodp / pptm / potx / potm / ppsx / ppsm / ppam / sldx / sldm，段数、字数、行数、列数、页数全部对齐。

本版体积：Linux 二进制 672,880 B、tar.gz 1,013K、deb 762K；Windows exe / Setup / portable 见下方 Release。

**2.0 — Office 全家桶里能加的格式都加上了（Windows / Linux 同一版号）**

1.12 之前能吃的是三件套的正体：docx / xlsx / pptx、三套模板与启用宏的那几支、老二进制、WPS 私有、ODF、PDF、RTF、HTML、Markdown、CSV、PNM。这一版把 Office 周边那些"能读但一直没接"的格式一次补齐，全部只读进模型，写侧仍按原格式或 QROF / QREF / QRSL 另存：

- Word 2003 XML（`.xml`）：`w:wordDocument` 那一支，`w:p` / `w:pPr` / `w:jc` / `w:sz` / `w:b` / `w:i` 全部认，标题居中 22pt 粗体、正文段落、`&amp;` `&lt;` 这类实体都还原对。`.xml` 没有固定身份，靠根元素分辨：`XmlProbe` 返回 1 走 Word 2003，返回 2 走 Excel 2003，都不是就退回普通 XML 树视图。
- Excel 2003 XML（`.xml`）：`ss:Table` / `ss:Row` / `ss:Cell` / `ss:Data`，`ss:Index` 跳列照样跳（`ss:Index="3"` 直接落到第 3 列），`ss:Type` 的 `Number` / `String` 都进格子。
- 单文件网页 `.mht / .mhtml`：按 MIME 分段找 `text/html` 那一节，base64 与 quoted-printable 两种编码都解，落成同目录临时文件交给 HTML 解析器，读完就删。Word 的"另存为单个文件网页"出来的东西直接能开。
- Flat ODF 三件（`.fodt / .fods / .fodp`）：LibreOffice 的"平面 XML"版本，没有 zip 壳。为了不再写一套解析器，把 `odf.c` 里的三个解析主体拆成可按字符串调用的 `OdtLoadBody` / `OdsLoadBody` / `OdpLoadBody`，包版与平面版共用同一份逻辑。平面版先截到 `<office:body` 再喂，否则 `office:meta` 里的 `dc:title`、`meta:generator` 会被当成正文，首页顶上会多出一行 `LibreOffice/7.3.7.2`。
- 加载项后缀：`.xlam`（Excel 加载项）按 `.xlsx` 开、`.ppam`（PowerPoint 加载项）与 `.sldx / .sldm`（幻灯片库）按 `.pptx` 开——它们内部就是同一套 OOXML，只是 `[Content_Types].xml` 的 main part 不一样，读取侧不需要区分。
- 顺手修掉三处老毛病：`.odp` 导入长期只出第 1 页（`</draw:page>` 把 `inPage` 复位，后面的页全挤进第 0 页），现在用独立 `pageSeen` 标志、`AddPage` 后清掉两个默认占位框；`<draw:page-thumbnail>` 不再被误当页；`<presentation:notes>` 里的备注占位框不再混进正文；LibreOffice 导出的自由文本框 `<draw:custom-shape>` 现在也认。`.odt / .epub` 段落尾部多空行、ODS 单元格首尾空白一并清掉（`TrimW` / `CleanLines` / `TidyParas` 段尾清理）。

实测（`/tmp/p20/`，样本全部由 Word 2003 手写格式与 LibreOffice 转出）：`w.xml` 6 段、标题居中 22pt 粗体、实体正确；`s.xml` 3×2 含跳列；`m.mht`（quoted-printable）2 段 H1 22pt + 正文；`a.fodt` 6 段；`b.fods` 2×3 干净 `[a][b][c] / [1][2][3]`；`deck.fodp` 与 `deck.odp` 均 3 页各 2 框、文字正确。`w.xml` 转 QROF 后 `qrender` 出图排版正确，`a.fodt`、`m.mht` 同样出图。全套 7 个用例过 ASan 无报错。

本版体积：Windows exe 1,732,732 B、Setup 2,416,235 B、portable 1,277,809 B；Linux 二进制 668,536 B、tar.gz 1,034,987 B、deb 778,804 B。

**1.12 — 另存为新文件也带着母版和版式走（Windows / Linux 同一版号）**

1.11 稳住了"原地保存"：文本框和形状都走增量回写，母版一个字节不动。可只要换成"另存为"、或者动了框的数量（删框、加图片框）导致退回整包重建，出来的 pptx 就只有 15 条——自建的母版、自建的版式、自建的主题，原来那套全丢，客户打开发现配色、占位符、页码位置都变了。这一版把这条路补上：

- 记住从哪儿打开的：`QSl` 加一个 `src[512]` 源路径字段，`OFDeckOpen` 成功导入后立刻记下。模型被复制、换页、改字都不影响它。
- 导出时目标没有包就用源文件当底：`ExportDeck` 先按目标路径读 zip，读不到（另存为新文件、目标还不存在）再拿 `src` 那份读成 base。于是导出从"自建最小壳"变成"在原包上改"，母版、11 个版式、主题、图片、备注页、`docProps` 全部原样搬运。
- 版式目标跟着原包：重建单页时 `slideLayout` 关系不再硬编码成 `slideLayout1.xml`，先在该页原来的 `slide1.xml.rels` 里找 `Type` 结尾为 `slideLayout` 的 `Target` 拿来用。原文件用 `slideLayout2` 就还指 `slideLayout2`，占位符位置才对得上。
- `presentation.xml` 直接沿用：页数和原包一样时，`ppt/presentation.xml` 与 `ppt/_rels/presentation.xml.rels` 原样贴回（母版、主题、备注、自定义放映这些关系全在原处）。页数变了才走自建那份。
- 改色在另存为时也算数：以前重建路径只要文字没改就把原 `p:sp` 原样贴回，颜色改了也跟着原样回去。现在形状只要设过填充或描边就不贴原文，改按 `prstGeom` + 框上的色重写。实测箭头 `43A047` 点一次换色变 `FB8C00`、圆角矩形 `E53935` 变 `8E24AA`，另存出来的文件里就是这个色。
- 实测：单页 pptx 另存为 38 条目（与原包同数），母版 11,986 B、版式 4,357 B、主题 7,655 B 均来自原包，`presentation.xml` 与原包 md5 一致；三页 pptx 另存为 42 条目、11 个版式齐、`slide2` 指向 `slideLayout2`，转 PDF 三页排版与原样一致（标题居中、项目符号、行距都在）。原地保存仍是 38 条目只变 `slide1.xml`，ASan 干净。
- 体积：Windows exe 1,720,096 B、Setup 2,403,599 B、portable 1,271,578 B；Linux 二进制 651,584 B、tar.gz 1,020,426 B、deb 771,510 B。

**1.11 — 别人的形状读得回来，自己的形状改得了色（Windows / Linux 同一版号）**

1.10 只会往外写形状，读进来还是普通文本框；颜色固定蓝底深蓝边，界面上改不了。这一版补两头：

- 导入认形状：`p:sp` 里没有 `txBox="1"`、也没有 `<p:ph`（占位符）时，看 `a:prstGeom` 的 `prst` —— `rect / roundRect / ellipse / rightArrow / line` 分别对应矩形、圆角、椭圆、箭头、直线，同时从第一个 `a:solidFill` 的 `srgbClr` 取填充色、从 `a:ln` 里的 `srgbClr` 取描边色。实测 python-pptx 造的箭头（`43A047` / `2E7D32`）与圆角矩形（`E53935`）一次读对，占位符没被误判成矩形。
- 颜色进模型：`QSlBox` 多两个 `0xRRGGBB` 字段 `fill` / `ln`，0 表示用默认色。QRSL 升到 4，`box=` 行末尾多两个字段，旧 1/2/3 文件照样读得对。
- 换色：六个预设色循环（蓝 `4A90D9` / 绿 `43A047` / 橙 `FB8C00` / 红 `E53935` / 紫 `8E24AA` / 灰 `607D8B`），填充与描边成对配好；没设过色的形状第一次点直接跳到绿，点一下就能看见变化。Windows 与 Linux 工具栏都在形状组后面多了"换色"。
- 改色只动色值：原框走增量回写，替换 `raw` 里第一个 `a:solidFill` 和 `a:ln` 下的 `srgbClr val`，`prstGeom`、`txBody`、`p:style` 一个标签都不碰。实测 38 条目的 pptx 一次改两个形状的色，只有 `ppt/slides/slide1.xml` 变，条目数不变。
- 整包重建也认形状：以前只有"追加新框"那条路写 `prstGeom`，退回重建时形状会被压成无填充文本框。现在 `BuildSlide` 里有形状分支，颜色同样按框上存的色写。
- 新框把原文存回去：`OOPptxPatch` 追加出去的 `p:sp` 原文会回写进模型，所以"加一个形状 → 保存 → 再保存"不会因为找不到 raw 而退化成整包重建、把母版丢掉。
- 体积：Windows exe 1,718,478 B、Setup 2,401,981 B、portable 1,270,734 B；Linux 二进制 651,520 B、tar.gz 1,019,179 B、deb 770,746 B。

**1.10 — 矩形、箭头、椭圆、圆角矩形能直接放进页里（Windows / Linux 同一版号）**

之前幻灯片里只能加文字框和图片。这一版把四种基本形状接进模型和导出：

- 模型用 `kind` 一个字段区分：0 文字框、1 图片框、2 矩形、3 圆角矩形、4 椭圆、5 右箭头、6 直线。QRSL 存取改成保留原值，旧文件的 0/1 照样读得对。
- 导出写 `a:prstGeom` 的 `prst`（`rect` / `roundRect` / `ellipse` / `rightArrow` / `line`），蓝底 `4A90D9` 深蓝边 `1F5C99`，颜色跟界面里画的一致。形状里也能带文字，导出到 `a:t`，箭头里的字垂直居中（`anchor="ctr"`）。
- 界面在「加文本框」旁边多了矩形、箭头、椭圆三个按钮，画布上按形状画（圆角、箭头轮廓、椭圆的缩放弧都是自己算的）。实测四种形状一次放进同一页，转 PDF 渲染位置与轮廓都对，zip 条目数仍是 42 条，母版一个字节没动。
- Windows 外壳同步：`slwin.h` 加了 `SlDrawShapeW()`（GDI 的 `Rectangle` / `RoundRect` / `Ellipse` / `Polygon` 七点多边形画箭头 / 直线），工具栏「文本框」组右侧新增矩形、箭头、椭圆三个按钮（`ID_SL_RECT / ID_SL_ARROW / ID_SL_ELLIPSE`），点一下就在当前页居中放进一个默认尺寸的形状；形状为空时点选直接命中，不会进文字编辑。
- 本版体积：Windows exe 1,714,255 B、Setup 2,397,758 B、portable 1,268,309 B；Linux 二进制 647,312 B、tar.gz 1,014,094 B、deb 767,582 B。

WPS 的 OOXML 壳兜底：少数版本另存 `.wps / .et / .dps` 时不是 OLE2，而是套一层 ZIP。现在打开失败后看前 4 字节，是 `50 4B 03 04` 就转走 docx / xlsx / pptx 解析。实测一个 ZIP 壳的 `.wps` 会让 OLE2 解析返回 0，句柄随即交给 docx 那条路。

**1.9 — 改一个字不再毁版式；WPS 的 .wps / .et / .dps 直接打开（Windows / Linux 同一版号）**

1.8 有个很伤人的陷阱：增量判断太严，要求「原有框的位置字号文字一个字节都没变、只在末尾多了框」才算增量。于是改个标题再顺手加个框，判定立刻不成立，退回整包重建 —— 母版、版式、主题、图片全丢，只剩文字和大致位置。用户只是改了一个字。

- 判定放宽成「结构没变」：允许原框改文字、挪位置、改大小，也允许每页末尾加新框；只有删框、加图片框、改字号/加粗/对齐才退回重建。
- 回写也从「只追加」扩成「就地改写」：原框靠导入时存下的原文在 `slideN.xml` 里定位，改哪段只动哪段。实测改标题（含中英混排、`&` `<` `>` `"` 转义）、3000 字长文、三段多段落，文件条目数始终 42 条不变，只有对应的 `slideN.xml` 被替换。
- 占位符挪位：标题、正文这类占位符在 slide 里**没有** `a:xfrm`，位置是从版式继承的，写坐标无处可写。现在给它补一个显式 `<a:xfrm><a:off/></a:xfrm>` 盖住版式位置 —— PowerPoint 自己拖动占位符也是这么做的。只补 `off` 不补 `ext`，大小仍跟版式走。实测自由文本框挪 (60, 30) 像素，写入 EMU 差值与设定值分毫不差。
- 原 run 没写 `a:rPr` 时绝不补一个：占位符的字号字体是继承来的，补上 `sz` 等于掐断继承，标题会当场缩成小字（这一条是实测踩出来的）。

WPS 私有格式：从 2005 年起，`.wps / .et / .dps` 内部就是 Word / Excel / PowerPoint 97-2003 同一套 OLE2 二进制，模板 `.wpt / .ett / .dpt` 同理。底层的老二进制解析本来就按流名（`WordDocument` / `Workbook` / `PowerPoint Document`）判断、从不看扩展名，所以只需在扩展名分派处加一层别名：Linux 的 `ExtIs()` 与 Windows 的 `EndsWithI()` 各改一处，打开、保存、标题栏、另存为全部自动认。实测 `.dps` 三页进三页出、`.wps` 改字后存回原扩展名并重开正常。

**1.8 — .pptx 直接在页上加文本框，坐标精确、版式不动（Windows / Linux 同一版号）**

1.7 的 `.ppt` 加字、挪位置已经稳了，但「在页面上新增一个框」一直没落对位置。这一版把这件事分成两条路走：

- `.pptx` 新增文本框：保存时只替换 `ppt/slides/slideN.xml` 一个条目，母版、版式、主题、图片原样搬回。坐标写 `a:off` / `a:ext`（EMU，1 像素 = 9525），实测在 960×540 的页上把三个框放到 x=60/320/580、y=380，渲染分毫不差，原文一字未动。判断条件很保守：页数相同、每页原有框的位置字号文字都没变、只在末尾多了框，才走增量；否则退回原来的整包重建，不会写出半成品。
- `.ppt` 新增文本框：能插进去、能写字、字号与形状都对，存回去重开不漏页也不丢原内容；坐标目前由文件里的母版决定，不跟设定值走。根因是 PowerPoint 97 二进制里形状位置有两条来源（`ClientAnchor` 与 `Opt` 里的 `p:bx`），LibreOffice 读这类文件时不看新增形状的 `ClientAnchor`，而它自己导出的 `.ppt` 连新框文字都存不住，没法当参照，所以这一条要等真实的 PowerPoint 样本再收。

顺手修掉两个底层隐患：zip 解压结果缺 `\0` 终止符（上层一直用 `strstr` 找标记，属于读越界）；重写条目时释放了旧压缩块却没把指针置空，收尾会二次释放。

**1.7 — .ppt 精修：变长加字与拖动位置都能存回原格式（Windows / Linux 同一版号）**

1.6 的两条硬边界在本版都拆掉了，而且根因是同一个：`Current User` 流里 `CurrentUserAtom.offsetToCurrentEdit` 也是一条指向文档流的绝对偏移，1.6 只平移了文档流内部的持久化目录与用户编辑记录，漏了这条 —— 于是任何让流变长的保存，第三方解析器一律回 `source file could not be loaded`。1.6 把它误判成「PowerPoint 的流按 4 字节走位，变长必坏」，才做出「变长就退回全量重建」的保守决定。

- `.ppt` 变长加字：现在直接编辑式回写。实测把 17 字的副标题改成 31 字（含中文与 ASCII），LibreOffice 正常载入、仍是 3 页、字号与折行按新内容重排，其余框一字不动。多框同时变长同样通过。
- `.ppt` 拖动位置 / 改大小：`ClientAnchor` 是定长 8 字节，按模型坐标换算（1/576 英寸，`v = px × 6`）原地改写。换算结果与原值相同时一个字节都不碰，所以「只改文字」不会引入任何位置漂移。
- `.ppt` 新增形状的底层也已验证通过（复制模板 `SpContainer` → 分配未占用 `spid` → 抬高 `FDGG.spidMax` → 插入形状组末尾 → 平移 `6002` / `4085` / `Current User` 三处偏移），第三方渲染能看到新形状与其文字。1.7 先放开变长与位置，新增形状、加页、插图排到 1.8。

**1.6 — .ppt 认版式：保存时不再重画，只替换文字（Windows / Linux 同一版号）**

1.5 的 `.ppt` 写回是「从零重建记录树」：文字和页序在，母版、背景、图片、色块、坐标全丢，跨软件打开只剩一页空页。

1.6 换成编辑式回写：打开时记住每个文本框在 PowerPoint 二进制流里的位置（`TextCharsAtom` / `TextBytesAtom` 的偏移、祖先容器链、样式原子），保存时只替换文字内容，重算祖先容器长度、平移持久化目录与用户编辑记录的绝对偏移，其余字节一律不动。母版、背景、图片、色块、坐标、字号、缩进因此天然 100% 保持原样。

读侧同时改成一框一槽：每个文本框按自己在文件里的 `ClientAnchor` 定位，4:3 页面自动按 960×720 画布显示，不再把一页所有文字挤成「标题 + 正文」两个框。

- `.ppt` 保存：等长或变短编辑 → 编辑式回写，版式原样保留；变长编辑（加字导致文本框超出原容量）→ PowerPoint 的流按 4 字节走位，多框同时变长会被 Office 系解析器拒开，此时自动退回全量重建，保证不写出打不开的文件。
- `.ppt` 打开：母版、图片、色块、位置与大小按原文件呈现，4:3 与 16:9 都按实际页面比例显示。

**1.5 — 老二进制八种格式：打开即可改、可直接存回原格式（Windows / Linux 同一版号）**

从 1.3 起，`.doc/.xls/.ppt/.xlsb` 一直是「只读导入、存成自家格式」。1.5 把这层约定推翻：打开就是原文件本身，改完 Ctrl+S 直接写回原格式，写前自动留一份 `.bak`。

- 新写 OLE2 写入器 `cfbw.c|h`（约 330 行）：`CfbWNew / CfbWAdd / CfbWSave`。512 扇区、64 字节迷你扇区、4096 阈值、`FAT` 与 `MiniFAT` 全部自算，目录按名字排序挂右链。它是后面 `.doc / .ppt` 的地基——把真实 `.ppt` 的两条流原样重打包，LibreOffice 能正常打开，说明打包层可靠。
- `.xls` 存回（BIFF8，`xlsw.c` 约 560 行）：`BOUNDSHEET` 的 `grbitChr` 必须写 1（否则整表名丢失），单元格值先落分表中间结果再汇编。
- `.xlsb` 存回（BIFF12，`xlsbw.c` 约 560 行）：包结构 `[Content_Types].xml / _rels/.rels / xl/workbook.bin / xl/_rels/workbook.bin.rels / xl/sharedStrings.bin / xl/styles.bin / xl/worksheets/sheetN.bin`；变长记录头（类型 <0x80 单字节、长度每字节低 7 位续位）。
- `.doc` 存回（Word 97，`docw.c` 约 640 行）：写 `WordDocument` + `1Table`。四个必踩的坑——FKP 的 `crun` 写在 `base+511`（最后一字节）、CHPX 项自带 1 字节 `cb` 前缀、`grpprl` 项 2 字节对齐、`Pcdt` 的 `lcb = 2*4+8 = 16`。
- `.ppt` 存回（PowerPoint 97，`pptw.c` 约 380 行）：写 `PowerPoint Document` + `Current User` 两条流。记录头是 `recVer` 在低 4 位、`recInstance` 在高 12 位（`rh = (inst<<4)|ver`）；真实文件的 `Slide` 容器平铺在顶层，`Document` 只装 `DocumentAtom` 与三个 `SlideListWithText`。
- `.wri / .prc / .pdb` 存回：`WriSave` / `PrcSave`，PDB 头全大端（`BePut16/BePut32`）；`WriLoad` 长度门限从 `0x100` 放到 `0x82`，小文件才读得进来。
- `.pdf`：本质是排版重导出（不是逐字节回写），导入后改完存回会生成按当前排版重排的新 PDF，原件进 `.bak`。
- 接线：打开时不再生成 `.qrof/.qref/.qrsl` 副本，直接持有原路径；文档、表格、幻灯片三处 Ctrl+S 都走「能回写原格式就直写」的前置判断（Windows 键盘分支也补了）。
- 修读侧两处：`.ppt` 的 `TextChars` 里 `0x0D` 要变成模型里的换行，否则整框挤成一行；存回后一页只有一条文字槽，读回时按首个换行拆成标题与正文。
- 验证：Windows 侧八种格式逐个真开真存（`.xls 6656→3584`、`.xlsb 1194→3518`、`.doc 9216→5632`、`.ppt 462336→3072`、`.wri 242→242`、`.prc 151→147`、`.pdf 82718→82020`，全部生成 `.bak`），再用 `xlrd / pyxlsb / olefile / pypdf` 交叉校验：`.xls` 两表数值与中文全对、`.xlsb` 两表全对、`.doc/.ppt` 双流结构正确、`.pdf` 文字可抽。Linux 侧同一批文件 GUI 存回同样通过，另加 `读 a.ppt → 写 → 读回` 闭环，页数、标题、正文、多段换行完全一致。
- 体积：Windows exe 1,685,023 B、Setup 2,368,526 B、portable 1,252,306 B；Linux 二进制 617,024 B、tar.gz 981,018 B、deb 751,440 B。
- 已知限制：`.ppt` 只保留文字与页序，版式/图片/动画不写回（跨软件打开只剩文字层）；`.doc` 图片不写 `Data` 流、表格降级为制表符、列表降级普通段落、颜色走 16 色调色板；`.xls/.xlsb` 公式只写结果值不写公式文本。

**1.4 — .xlsb 二进制工作簿只读、.doc 补上字符与段落格式（Windows / Linux 同一版号）**

1.3 把老二进制打通但只出文字，1.4 补两块：`.xlsb` 从零做起，`.doc` 把 1.3 省掉的格式补齐。

- `.xlsb`（Excel 二进制工作簿 / BIFF12）：新建 `xlsb.c|h`（约 560 行）。关键在于它不是 OLE2 复合文档，而是 zip 里装 `*.bin` 记录流——`xl/workbook.bin` 给表名与 rId、`xl/_rels/workbook.bin.rels` 把 rId 换成 sheet 文件名、`xl/sharedStrings.bin` 是共享字符串池、`xl/worksheets/sheetN.bin` 才是格子。
- BIFF12 记录头是变长的：类型 1–2 字节（首字节最高位为 1 再读第二字节），长度 1–4 字节、每字节低 7 位有效，且实际文件用最短编码而非固定 4 字节。按固定 4 字节读会把 198 字节的 `workbook.bin` 读成一整条记录，第一版就栽在这，拿 `pyxlsb` 的 dump 对照才定位。
- 单元格记录是 `col(4) + style(4) + 值`，**没有行号**：行号取自上一条 `BrtRowHdr`。按「行+列+值」取会整表错位（A1 变 `#ERR7`），这是第二个坑。
- 单元格吃 `BrtCellBlank/Rk/Err/Bool/Real/St/Isst` 与 `BrtFmla*`，`RK` 的整数/浮点/除 100 三种编码都解；`BrtCellBool/BrtCellErr` 只有 9 字节（col+style+1），门槛压在 9 字节，否则纯布尔行整行丢失。列宽按 `coldx/256*7+5` 夹到 24–400，`BrtMergeCell` 转合并区，一表一页最多 16 张。图表页（rels 里 Target 是 `chartsheets/...`）跳过，不重复显示上一张表。
- `.doc` 补格式：`doc.c` 整篇重写（506 行）。`PlcfBteChpx`(fc 0x00FA) 找 CHPX FKP、`PlcfBtePapx`(0x0102) 找 PAPX FKP，FC 坐标统一按 `(PCD.fc & 0x3FFFFFFF) + 2k` 算，压缩与非压缩 piece 都成立。字符 sprm：`0x0835` 粗体、`0x0836` 斜体、`0x2A3E` 下划线、`0x2A42` 颜色索引（16 色调色板）、`0x6870` COLORREF 颜色、`0x4A43` 字号（半点）、`0x2A48` 上下标。段落 sprm：`0x2403/0x2461` 对齐、`0x8411/0x8460` 首行缩进、`0xA413/0xA414` 段前段后。sprm 操作数长度按 `spra=(s>>13)&7` 推断，变长的那几个识别 2 字节长度。
- 修两个坑：PAPX 的 `grpprl` 前 2 字节是 istd（样式号）要跳过，`cb` 语义与实际不符时按「解析到末尾不完整就停」容错；`QDocSplitPara` 会克隆上一段的段属性，导致「居中」之后所有段都居中——改成每段无条件写默认值再叠 PAPX。
- 接线：Linux `main_linux.c` 的 `QrefIsPath` / `QrefOpenPath` / `QrefSavePath` 接 `.xlsb`（只读，Ctrl+S 落到 `.qref`）；Windows `LoadAny` 同一套、打开过滤器补 `.xlsb`；`Makefile.linux` 与 `build.bat` 各加一个源文件。`.xlsb` 走 `XlsbLoadPath()` 一个入口，Windows 传宽字符路径、Linux 传 UTF-8 路径。
- 验证：`.xlsb` 三个真实样本（8×8 混排、日期序列值、含图表页）与 `pyxlsb` 基准逐格一致，另加一个自造中文双表（含合并单元格）在两侧打开正确；`.doc` 用 `python-docx` 生成带全套格式的样本转 `.doc`，粗体/斜体/14 磅红色/居中/上标/下划线/右对齐/段前 12 段后 6 段后首行缩进半英寸全部正确，另两个纯文字样本无回归。
- 体积：Windows exe 1,615,513 B、Setup 2,299,016 B、portable 1,216,539 B；Linux 二进制 561,992 B、tar.gz 938,709 B、deb 730,282 B。
- 已知限制：`.xlsb` 只读、只取值不还原公式文本，`BrtCellIsst` 之外的富文本按纯文本取；`.doc` 的样式表（STSH）继承未实现——`istd > 0` 的命名样式（标题、正文缩进、题注）里的字号与字体不会套用，只认 CHPX/PAPX 直接格式；页眉页脚仍不导入。

**1.3 — 老式二进制只读：.doc / .xls / .ppt 直接打开（Windows / Linux 同一版号）**

1.2 结尾留的那句「老二进制按约定留到 1.3」，这一版收账。三样一起落地，全部只读。

- 自写 OLE2 复合文档解析器 `cfb.c|h`（约 470 行，纯 C 零第三方库）：512 字节头（magic、扇区大小、MiniFAT 阈值）、DIFAT → FAT 扇区链、目录项（128 字节/项，UTF-16 名字、起始扇区、长度）、MiniFAT 与 mini stream（小于 4096 字节的流走 64 字节小扇区）、按链拼流。真样本 9 KB/6 KB/462 KB 三个文件全部解出，顶层流名与大小一一对上。
- `.doc`（Word 97-2003）：`FIB` 里取 `fWhichTblStm` 决定读 `0Table` 还是 `1Table`，`fcClx/lcbClx` 定位 `Clx`，跳过前面的 Prc 取末尾 `PlcPcd`，把 CP 区间映射成 FC 偏移，再按 piece 的 `fCompressed` 位区分 CP1252 单字节与 UTF-16LE 双字节拼正文。特殊字符按 Word 语义处理：`0x0D/0x0B/0x0C` 断段、`0x07` 表格单元格转制表符、`0x13/0x14/0x15` 域代码只留结果、`0x01` 图片占位与脚注引用等控制符丢弃。字符级格式（CHPX）这一版不解析，只保证文字与分段准确。
- `.xls`（Excel 97-2003 / BIFF8）：全局区收 `BOUNDSHEET`（子流偏移 + 表名）与 `SST`。`SST` 是这一版最费劲的地方——字符串池会跨 `CONTINUE` 记录断开，断点后第一字节是新的压缩标志，所以单独写了一个跨块字节流（`SsByte/SsU16/SsU32` 无缝、字符数据遇块边界读新 flag），富文本 run 与扩展段按长度跳过。单元格吃 `LABELSST / LABEL / RSTRING / NUMBER / RK / MULRK / FORMULA / BOOLERR`，`RK` 的整数/浮点/除 100 三种编码都解，`FORMULA` 结果是字符串时按后面的 `STRING` 记录回填到同一格。多工作表一表一页（最多 16 张），`COLINFO` 的 1/256 字符宽换算成像素列宽，`MERGEDCELLS` 转合并区。
- `.ppt`（PowerPoint 97-2003）：记录树按 `[ver/inst 2][type 2][len 4]` 遍历，`ver==0xF` 是容器。每张幻灯片是顶层一个 `Slide`(1006) 容器，页内形状树里 `ClientTextbox`(0xF00D) 容器装文字，`TextCharsAtom`(4000) 是 UTF-16、`TextBytesAtom`(4008) 是单字节。一个文本框一条文字，第一个框当标题、其余按行拼进正文框；没有 ClientTextbox 的老文件退回全页扫文字原子，再不行退回 `SlideListWithText` 大纲。版式、图片、动画不导入。
- 统一入口 `oldbin.c|h`：先按流名判类型（`WordDocument` / `Workbook|Book` / `PowerPoint Document`），再分派；三个格式一律「只读导入」，保存落到自家格式（`.doc → .qrof`、`.xls → .qref`、`.ppt → .qrsl`），原文件一个字节都不动。
- 两侧界面接线：Windows `LoadAny` 加三条分支、打开过滤器补 `.doc/.xls/.ppt`；Linux `DoOpenPath` 加 `.doc`、`QrefIsPath` 认 `.xls`、`QslIsPath` 认 `.ppt`，三个保存函数在落盘前换扩展名。
- 修掉三个跨平台坑：`.xls` 列宽把 BIFF 的 1/256 字符单位当成像素（14341px，整表挤成一列），改成 `/256*7+5` 并夹到 24–400；`.ppt` 只在 `SlideListWithText` 里找文字，而 LibreOffice/新版 PowerPoint 把文字放在 Slide 容器的 ClientTextbox 里，改成走形状树；Linux `QslOpenPath` 里 `.ppt` 分支进来后又被 `QSlLoad` 覆盖，改成互斥分支。
- 验证：Windows 截图——`.doc` 三段中文 60 字 3 段、`.xls` 两表 8×4 且公式值 42/14/56 全对、`.ppt` 2 页标题与正文齐全；Linux 同三个文件同样结果（Xvfb 截图）。
- 体积：Windows exe 1,605,019 B、Setup 2,288,522 B、portable 1,211,111 B；Linux 二进制 549,280 B、tar.gz 927,753 B、deb 723,954 B。
- 已知限制：`.doc` 的字符级格式（粗体/斜体/字号/颜色）与页眉页脚不导入；`.xls` 公式只取结果值、不还原公式文本；`.ppt` 不导入版式、图片、动画，标题/正文之外的同页文本框按顺序并进正文。`.xlsb` 排在 1.4。

**1.2 — 字符级格式、多工作表加公式、OFD 版式文件（Windows / Linux 同一版号）**

1.1 版还写着三样「没有」，这一版一次补齐，不留尾巴。

- 字符级格式：斜体、字色（0xRRGGBB）、上标 / 下标、字体族（宋体 / 黑体 / 楷体 / 仿宋 / 雅黑 / Arial / Times）。模型层 `QRun` 加 `italic / vert / face / color`，`QDoc` 加对应 `cur*` 与 `QDocSetCurExt`；排版层上下标按 58% 字号算宽、行高仍按原字号，渲染侧上标基线抬 34%、下标压 12%。QROF 升到 5（R 行只在非默认时追加 `i= / v= / f= / c=`，旧 QROF 4 原样读）。六种格式全接：`.docx` 读写 `w:i / w:color / w:vertAlign / w:rFonts`，`.odt` 走 `fo:font-style / fo:color / style:text-position / fo:font-family` 与样式去重表，`.md` 只落斜体（语法没有颜色与上下标），`.html` 落 `span style` 四属性，`.rtf` 落 `\i / \super / \sub / \cfN / \fN` 加 colortbl，`.epub` 落 `i / sup / sub`。
- 顺手修掉两个自写自读的坑：ODT 保存时正文分支还在调旧的 `RunToXml`（只带粗体下划线），改成 `RunToXmlFmt` 后六种格式往返才齐；RTF 解析器有三处错位——`ParseColorTbl` 把组的 `}` 吃掉导致后面整段被跳过、文字在组内累积到出组才 flush 导致格式被还原成默认、colortbl 多写一格黑占掉索引 1，全部修掉。
- 多工作表与公式：`QRef` 从单表变 16 张表（当前表内容仍在本体，其余存 `QRefSheet` 快照，换表只是换入换出，公式与 GUI 代码零改动）。新建 `qcalc.c`（约 640 行）手写递归下降求值：`A1 / $A$1` 引用、`A1:B9` 区域、`+ - * / ^`、括号、一元负、`= <> < > <= >=`，函数 `SUM / AVG / MIN / MAX / COUNT / ABS / INT / ROUND / SQRT / IF`，浮点尾巴自动裁掉（`0.1+0.2` 不出 `0.30000000000000004`），带递归求值与防环（`#CIRC!`、`#ERR!`）。数字格式六档：常规 / 两位小数 / 千分位 / 百分比 / 货币 / 整数。QREF 升到 4，多表用 `SHEET <名字>` 分段，新增 `FMT r,c,v` 行，读侧兼容 1/2/3。
- QREF 读盘两个死循环 / 错位也一并修掉：块扫描在文件末尾只剩单个 `\n` 时原地打转、重写后头部把整张网格吃光，统一换成 `SkipEol()` 逐处只跳一个行终止符。
- OFD 版式文件：新建 `ofd.h` + `ofd.c`（约 560 行，纯 C 走自家 OOZip store 打包）。写侧出 `OFD.xml`、`Doc_0/Document.xml`、`DocumentRes.xml`（八个字体）、`MultiMedia.xml`、每页 `Pages/Page_N/Content.xml` 与 `Res/Image_N.*`；坐标按 mm（96dpi 换算），每排版行一个 `TextObject`，非默认色写 `FillColor`，图片按文件头判 png/jpg/gif 只在该段首行摆一次。读侧扫所有 `Content.xml`，解 `TextObject` 的 Boundary/Size 与 `TextCode`、`ImageObject` 的 ResourceID，按 y 容差 3mm 聚成行、行内按 x 排序，一行一段，图片单独成段。
- 两侧界面都加了按钮：文档「开始」页多出斜体 / 上标 / 下标 / 字色 / 字体五组，表格「表格」页多出新工作表 / 切换工作表 / 数字格式。表格网格显示改走 `QRefDisp`，公式格显示结果、按数字格式排版；编辑后自动重算。打开与保存过滤器都加了 `.ofd`。
- 体积：Windows exe 1,585,163 B、Setup 2,268,666 B、portable 1,200,003 B；Linux 二进制 531,576 B、tar.gz 905,385 B、deb 712,688 B。
- 已知限制：OFD 读回只还原文字与图片，字色与字号不保留（版式页当「图文快照」用）；`.md` 天生没有颜色、上下标、字体族；`.rtf` 读回不回字体族；`.docx` 读回偶有尾随空 run。老二进制 `.doc / .xls / .ppt / .xlsb` 按约定留到 1.3（1.3 已交付前三样）。

**1.1 — ODF 三件套、EPUB、老写字板的 WRI/PRC 全部接线（Windows / Linux 同一版号）**

0.9.x 起一直挂着的一批冷门格式，这版先落地能做的：ODF、EPUB、老写字板。老二进制（`.doc/.xls/.ppt/.xlsb`）按约定继续不做，等冷门这批稳定后再开。

- ODF 三件套读写：`.odt / .ods / .odp`。新建 `odf.c|h`（约 1600 行），站在既有的 `oozip` 上自己解析 `content.xml`，标签扫描器做引号感知、跳过注释与 `<? ?>` 处理指令。ODT 读 `text:p / text:h`（按 `text:outline-level` 放大字号）、`text:span` 样式映射、`text:s / text:tab / text:line-break`、`table:table` 转 QDoc 表格；写侧吐 `content.xml + styles.xml + meta.xml + META-INF/manifest.xml`，字符样式走 64 项去重表，段落样式 `P1..Pn`，首条目固定写 `mimetype`。ODS 读第一张 sheet，数值优先取 `office:value` 并去尾零，`number-columns-spanned / rows-spanned` 转合并单元格；ODP 读 `draw:page / draw:frame`（`svg:x/y/width/height` 按 96dpi 换算），`draw:text-box` 多段用换行连，`draw:image` 从 zip 里取字节直接进 QSlBox。
- EPUB 电子书：新建 `epub.c|h`（约 560 行）。走 `container.xml → OPF → manifest + spine` 取章节顺序，取不到就退化扫全部 `.xhtml/.html/.htm`；XHTML 用一个标签状态机识别块级元素，`script/style` 整段丢弃，实体覆盖 `amp/lt/gt/quot/apos/nbsp/mdash/ndash/hellip` 与十进制、十六进制字符引用。写侧出单章节 `chapter1.xhtml + nav.xhtml + content.opf + container.xml`，`mimetype` 同样是首条目。
- 老写字板：新建 `legacy.c|h`。`.prc` 按 Palm 数据库结构解析（记录数在偏移 76、记录表每条 8 字节），compression=1 原样、compression=2 走 PalmDoc LZ77 解压，HUFF/CDIC 明确返回失败；`.wri` 只做尽力解析，扫 OLE 头里的可见 ANSI 文字，Write 3.x 的字符/属性交替格式也认。
- 修一个跨平台的排版崩溃：`.odt` 在 Windows 上打开会出现第 1 页全白、内容掉到第 2 页。实测是段落 `len` 比各 run 长度之和多 1，`BreakPara` 信任 `p->len` 就按不存在的第 15 个字符取度量，读到未初始化堆内存，行高算出七百万像素。两处一起改：`layout.c` 的 `BreakPara` 取 `min(p->len, 各 run 之和)` 兜底，`odf.c / epub.c` 的 `TidyParas` 删完段首空白后重算 `p->len`。
- 体积：Windows exe 1,541,545 B、Setup 2,225,048 B、portable 1,178,183 B；Linux 二进制 484,128 B、tar.gz 863,659 B、deb 691,686 B。
- 仍然没有的：字符级格式（斜体、颜色、上下标、字体族）、多工作表与公式、数字格式；`.doc/.xls/.ppt/.xlsb` 老二进制；`ofd.c` 版式文件。

**1.0 — 11 个 Office 变体认得回来、PNM 一族能看图能插图、WPL 播放列表能读写（Windows / Linux 同一版号）**

0.9.x 阶段发出去才发现一个硬伤：注册表把 .docm/.dotx/.xlsm/.pptm 这些都指过来了，程序里却只认 .docx/.xlsx/.pptx，双击一律弹「读不出来」。这一版补掉，顺手加了两个冷门格式和一张安装器的老账。

- 11 个 OOXML 变体：`.docm / .dotx / .dotm` 归 docx，`.xlsm / .xltx / .xltm` 归 xlsx，`.pptm / .potx / .potm / .ppsx / .ppsm` 归 pptx。Windows 侧新增 `ExtIn6()`（六个后缀任一命中），`LoadAny()` 三个分支改后缀组判断；`OFKind` 只认容器不认扩展名，所以打开、保存、另存都跟着通。
- PNM 一族（`.pbm / .pgm / .ppm / .pnm`）：新建 `pnm.c|h`，P1–P6 六种子格式全解，支持注释行、ASCII 与二进制分流、maxval>255 的两字节大端样本，尺寸上限 30000、总像素上限 64M。看图能显示，插图自动转 PNG 塞进 docx。
- 自写最小 PNG 编码器 `pngenc.c|h`：IHDR 定 8bit / RGBA，IDAT 用 zlib 的 store 块（BTYPE=00）绕开「只有 inflate 没有 deflate」的限制，Adler32 复用 `OOCrc32`。整个工程仍然零第三方库。
- `.wpl`（Windows Media Player 播放列表）双向：读侧扫 `<media src="..."/>`，单双引号都认，实体 `&amp; &lt; &gt; &quot; &apos;` 全部还原；写侧按段吐标准 smil XML 并做一次转义，往返不出现 `&amp;quot;` 这种二次转义。
- 安装器补 `SHChangeNotify(SHCNE_ASSOCCHANGED)`：装完立刻重建图标缓存。之前 .docx 显示旧白底 Q 图标就是缺这一句，只能手动跑脚本救。
- 体积：Windows exe 1,491,250 B、Setup 2,174,753 B、portable 1,153,224 B；Linux 二进制 433,552 B、tar.gz 817,562 B、deb 668,564 B。

**0.9.9 — HTML / JSON / TXT 三路接通，TXT 五种编码自由进出（Windows / Linux 同一版号）**

上一版说「除 emf/wmf/svg 之外都搞上」，这一版先把最容易撞见的三样落地。

- `.html` 双向：写侧吐完整 HTML5，CSS 内嵌（794px 纸页、`@page` 观感、`td/th` 边框、`ul/ol`、`blockquote`、`.qhdr/.qftr` 页眉页脚），run 级落 `font-size` / `font-weight` / `text-decoration`，表格按 `cspan/crspan` 出 `colspan/rowspan`、首行有表头时出 `<th>`，图片按 base64 内嵌成 `data:image/...` 单文件自足。读侧是手写标签扫描器（引号感知，跳过注释 / `<! >` / `<? >`，`head/script/style` 整段丢弃），题目、段落、列表、引用、代码块、表格、`b/strong/u/ins/i/em/span(style)`、`img` 都认，实体支持 `&amp &lt &gt &quot &nbsp &mdash &ndash &hellip &ldquo &rdquo &middot` 与 `&#NNN` / `&#xHH`；`style` 里认对齐、字号、粗体、下划线、首行缩进。
- `.html` 里的图片：`data:` URI 解 base64 落临时文件再进模型；相对路径按 HTML 所在目录拼；`http(s)` 一律跳过，不联网。
- `.json` 双向（走表格视图）：首行非空且不重名就出对象数组 `[{...}]`，否则退化二维数组 `[[...]]`；读侧自写递归下降解析器，数组套对象（列名取 key 并集、首次出现顺序、首行当表头）、数组套数组、单层对象（键值两列）、单值都吃，`\uXXXX` 含代理对合并，数字手写转 double 不吃 locale。
- `.txt` 五编码：导出可选 UTF-8 与 GBK（对话框两项），落盘另有 UTF-8 BOM / UTF-16LE / UTF-16BE 三条通道备用；导入先探 BOM（UTF-16LE/BE），无 BOM 走 UTF-8 严格校验，校验不过按 CP_936 解——WPS / 记事本存的中文 txt 直接开。表格格按 `\t` 拼行。
- Windows：`DoOpen` 过滤器补 HTML / JSON / 纯文本，保存过滤器补 HTML / 纯文本，`PickPath` 现在记住用户选的过滤器序号（TXT 的 UTF-8/GBK 靠它区分）。
- Linux：`DoOpenPath` / `DoSavePath` 接 `.html` / `.htm` / `.json` / `.txt`，`QrefIsPath` 认 `.json`。
- 已知限制：HTML 只吃上面那套子集，不跑 CSS 布局、不联网取图；JSON 只做「表格 ↔ JSON」，不当通用 JSON 编辑器；TXT 一行一段，没有格式。
- 体积：Windows exe 1,478,563 B、Setup 2,161,868 B、portable 1,147,738 B；Linux 二进制 424,864 B、tar.gz 807,274 B、deb 663,126 B。

**0.9.8 — RTF 能读能写、PDF 能导进来改字、Office 三件套各有自己的图标（Windows / Linux 同一版号）**

四件事，一件没省。

- RTF 双向：新写 `src/rtf.c`（约 700 行）。写侧吐 `{\rtf1\ansi\ansicpg936\deff0\uc1`，宋体 fonttbl，段落属性（对齐 / 行距 / 首行缩进 / 段前段后 / 列表）、字符属性（字号 / 加粗 / 下划线）、真表格（`\trowd` + `\cellx` + 四边 `\clbrdrt` 等）、图片（按文件头判 `pngblip` / `jpegblip`）、页眉页脚、分页符都落得下去。读侧是递归下降的组解析器，`\'xx` 按 `ansicpg936` 双字节解、`\uN` 直读，表格靠 `\trowd` / `\cellx` / `\cell` / `\row` 边读边建，`\pict` 的十六进制流落到临时文件再走 `QDocInsertImage`。Word / WPS 导出的常见子集吃得下，自家写的能原样读回——往返自洽。
- PDF 导入（重排式，不是看图）：新写 `src/pdf.c`（约 1600 行），不引任何第三方库。自带 RFC1951 inflate（stored / fixed / dynamic 三种块）、ASCII85、ASCIIHex；按 token 扫 `N G obj` 并跳过 `stream…endstream` 二进制体；解析 `ToUnicode` 的 `beginbfchar` / `beginbfrange` 建码位映射（中文 PDF 靠这个出字）；内容流解释 `BT/ET/Tf/Tm/Td/TD/T*/TL/Tj/'/"/TJ/Do/q/Q/cm`，`cm` 按矩阵连乘维护 CTM、`q/Q` 压栈弹栈，所以打印机导出的那种「先翻 y 轴再排版」的 PDF 文字顺序不再倒；按设备坐标还原行、一行一段，页内图片（DCTDecode 直接落 `.jpg`，Flate 按 DeviceRGB / Gray / CMYK 拼 24 位 BMP）一并抽出来。加密 PDF 直接如实拒绝，不猜。
- `.docx` / `.xlsx` / `.pptx` 三张专属图标：沿用 md 那套母版（米白纸页 + 右上折角 + 深蓝 Q 压右下 + 白分离边），纸页上半深蓝块内反白符号按用户定的来——`.docx` 是 W 加一条短底线、`.xlsx` 是两笔交叉的 X 下方压一枚 3×3 小表格、`.pptx` 是 P 下方一枚 16:9 细线小幻灯片框。Windows 资源 ID 8/9/10（九档 16→256）。
- 图标只换壳、不改打开方式：`setup.c` 与 `register.bat` 先读 `.docx` 现役 ProgID 并备份，再建 `Quiddre.Officer.Docx|Xlsx|Pptx` 三个类，`DefaultIcon` 指本程序 `,-8/-9/-10`，`shell\open\command` 用整键 `reg copy` 从原 ProgID 抄过来——桌面图标变成我们的，双击仍交给 WPS / Office，卸载还原原 ProgID 并删壳，可以完整退回。
- Linux：`Makefile.linux` 加 `rtf.o` / `pdf.o`，`DoOpenPath` 接 `.rtf`（`RtfLoad`）与 `.pdf`（`PdfLoad`），`DoSavePath` 接 `.rtf` 回写；平台垫层补 `GetTempPathW` / `DeleteFileW` / `lstrcpyW` / `lstrcatW` / `lstrcpynW` / `lstrcpynA` / `INVALID_FILE_SIZE`。三套 256px 图标进 hicolor，`qrof.xml` 重声明三个 OOXML MIME 的 icon（不设默认程序，双击行为不动）。
- 已知限制：PDF 只做重排式的文字与图片，不做扫描件 OCR、不做表格识别（表格会被拉成一行一段）；PDF 不能存回 PDF，改完另存 QROF / DOCX / RTF；RTF 不认 Word 的域代码与样式表，只取内联格式。
- 体积：Windows exe 1,432,072 B（0.9.7.1 是 1,108,825 B，三张九档 ico 约 300 KB）；Setup 2,115,377 B、portable 1,122,681 B；Linux 二进制 386,648 B、tar.gz 769,639 B、deb 643,118 B。

**0.9.7.1 — `.md` / `.csv` / `.tsv` 各有自己的文件图标（Windows / Linux 同一版号）**

上一版三种格式蹭文档/表格图标，双胞胎看不出来。这一版各给一张。

- 三张图标同一母版体系：米白纸页 + 右上折角 + 深蓝大 Q 压右下、Q 与纸页之间留白分离边。纸页上半一枚深蓝圆角块，块内反白符号——`.md` 是 M 加一条短底线、`.csv` 是两个上下错开的逗号、`.tsv` 是右向粗箭头紧贴粗竖线。16px 下靠"一块实色 + 反白符号"仍能一眼分出三者。
- Windows：资源新增 ID 5/6/7（九档 16→256）。`register.bat` 与安装器把 `.md` / `.markdown` 指 5、`.csv` 指 6、`.tsv` 指 7；`.tsv` 不再蹭 CSV 关联，拆成独立的 `Quiddre.TsvSheet` 类。`unregister.bat` 与安装器卸载也逐条清干净（顺带补齐了以前漏删的 `.qref` / `.qrsl` / `.md` 等项）。
- Linux：三套 256px 图标进 hicolor 主题；`qrof.xml` 直接重声明 `text/markdown` / `text/csv` / `text/tab-separated-values` 三个标准类型的 icon，`gio info` 查到的首选图标就是 `quiddre-officer-md|csv|tsv`；`install.sh` 用 `xdg-mime default` 把三种标准类型指到本程序，双击就是我们的。
- 体积：Windows exe 1,108,825 B、Setup 1,789,368 B、portable 821,087 B（三张九档 ico 约占 260 KB，Setup 里只嵌程序图标所以不受影响）；Linux 二进制 343,672 B、tar.gz 549,793 B、deb 445,986 B。

**0.9.7 — CSV / TSV / Markdown 三路通吃（Windows / Linux 同一版号）**

「看 MD 只能干瞪眼」这条解决了：`.md` 双击进文档视图，标题、粗体、列表、引用、代码块、表格、图片都排出来，改完 `Ctrl+S` 存回原文件。CSV / TSV 走表格视图，进出都是真的表格。

- `.md` 读：围栏代码块、`#{1,6}` 标题（22/18/16/14/13/12 磅，带段前段后）、`- * +` 无序与 `N.` 有序（交给排版层画标记，不把 `•` 塞进文字）、`>` 引用（`indent=1`）、`---` 分隔线、`|a|b|` 管道表格、`![alt](src)` 独占行插真图（相对路径按 md 所在目录拼，读不到就退化成 alt 文字）。行内认 `**粗**` / `__粗__` / `*斜*` / `` `代码` `` / `[文字](url)` / `~~删除~~`，`<html标签>` 直接丢。编码认 UTF-8（含 BOM）与 UTF-16LE。
- `.md` 写：标题按字号还原 `#`~`####`，粗体还原 `**`，列表还原 `- ` / `1. 2. 3.`，引用还原 `> `，表格还原管道表，图片还原 `![图](qimgN)` 占位说明。
- `.csv` / `.tsv` 读：先探 BOM，再严格校验 UTF-8，不合法就按 GBK（936）解——所以 Excel / WPS 存的中文 CSV 直接能开。引号包裹、引号内换行、`""` 转义都认；两遍扫描先量行列再填格，末尾换行不会多出一行，引号里的逗号不算分隔。
- `.csv` / `.tsv` 写：一律 UTF-8 带 BOM（Excel / WPS 双击不乱码），格里有分隔符 / 引号 / 换行才加引号并把 `"` 翻倍。
- 文件关联（Windows）：安装器与 `register.bat` 一起写 `.qrof` / `.qref` / `.qrsl` / `.md` / `.markdown` / `.csv` / `.tsv` 七条，图标当时复用资源 ID 2（纸页 Q）与 3（表格 Q），0.9.7.1 起改为各用 #5 / #6 / #7；`unregister.bat` 逐条删干净。安装器自身不再嵌四个文件图标，只留程序图标，Setup 体积少约 0.7 MB。
- Linux：`DoOpenPath` 按扩展名分派到 `MdLoad` / `QCsvLoad`，`Ctrl+S` 回写原文件；平台垫层补 `CP_936` 走 iconv，`GB18030 → WCHAR_T` 逐字节容错，坏字节记 `U+FFFD` 不断链。
- 已知限制：Markdown 不认嵌套列表与脚注、不用 `*斜*`（模型无斜体位，只去标记）；表格前后会多一个空段。
- 体积：Windows exe 844,121 B（0.9.6 是 826,609 B）、Setup 1,523,640 B、portable 558,004 B；Linux 二进制 343,672 B、tar.gz 383,723 B、deb 281,992 B。

**0.9.6 — 0.9.5 的六条限制全补上（Windows / Linux 同一版号）**

只补限制，不加新面板。Excel / Word / PPT 三路都做一次「读进来不丢、存回去还在」。

- docx 图片不再存两份：写回时先扫包里 `word/media/`，字节完全相同的图片直接复用原条目（rels 指回 `image1.png`），不再额外塞 `qimgN`。
- docx 表格格内的图片能读能写：`<w:tbl>` 里的 `<w:drawing>` 读进模型，回写时按「文字段 + 图片 run」重组进单元格，图片不再丢。实测 2×2 表格里的图往返后 `inline_shapes=1`、media 只有一张。
- docx 列表真写 `numbering.xml`：项目符号走 `numId 1001`（Symbol `·`）、编号走 `1002`（decimal），带 `<w:ind w:left="720" w:hanging="360"/>`；回读解析 `w:numId`，列表段落不再是普通段落。
- xlsx 合并单元格：`QREF 3` 新增 `MERGE r1,c1,r2,c2` 段（0 基含端点，上限 64 区），导入读 `<mergeCell ref>`、导出写 `<mergeCells count>`；增删行列时合并区跟着平移、单行区被删就作废。`QREF 2` 仍可读。
- xlsx 单元格内嵌图片：导入沿 `sheet1.xml.rels → drawing1.xml → a:blip → media` 取图（`xdr:` 带前缀与 openpyxl 无前缀两种写法都认）；导出生成 `oneCellAnchor` + `xl/drawings/`，图片同样按字节去重。
- pptx 占位符样式 / 图表 / SmartArt 不再被压平：`QRSL 3` 给每个框存原始 `<p:sp>` 片段（`X=` + base64）与文字指纹，导出时文字没改就整段贴回原 XML，图表框（`p:graphicFrame`）与组合（`p:grpSp`）整段存 `EXTRA`；每页重建 rels 时把 `chart` / `oleObject` 等非版式非图片关系原样抄回，所以柱状图数据与 28pt 加粗红字都保住了。
- Linux 外壳补一个崩溃点：无窗口管理器的精简会话（纯 Xvfb）下 `XSetInputFocus` 会 `BadMatch` 直接退出，现在等窗口 viewable 再设焦点。
- 仍然不做：`.doc` / `.xls` / `.ppt` 老二进制格式（要独立的 OLE 复合文档解析器，另开一版）。
- 体积：Windows exe 826,609 B（0.9.5 是 806,739 B）、Setup 1,126,657 B、portable 547,195 B；Linux 二进制 322,368 B、tar.gz 364,157 B、deb 272,276 B。

**0.9.5 — 真开真存 docx / xlsx / pptx（Windows / Linux 同一版号）**

这一版开始，三种 Office 文件不再是「导进来另存成自研格式」，而是直接改、直接存回原格式。

- 打开 `.docx` 进文档视图、`.xlsx` 进表格视图、`.pptx` 进幻灯片视图；改完 `Ctrl+S` 覆盖回原文件，同时留一个同名 `.bak` 备份。
- 自研 zip 容器（`oozip.c`）：store / deflate 都能读，自带 INFLATE，不引 zlib；回写时只重建正文部件，`styles` `theme` `media` `customXml` `docProps` 原样搬回，没动过的条目直接复用原始压缩块，所以存完体积基本不涨（39,910 → 46,142 B）。
- `word/document.xml`：段落、run、字号、加粗、下划线、对齐、缩进、段距、表格（含 `gridSpan`）、图片（`wp:extent` 尺寸 + `a:blip` 图片）、页眉页脚引用都保留；原包的 `header1.xml` / `footer1.xml` / `rels` 逐条抄回。
- `xl/worksheets/sheet1.xml`：单元格文字（`inlineStr` 写、`sharedStrings` 读）、列宽、行高、冻结首行。
- `ppt/slides/slideN.xml` + `presentation.xml`：每页文本框（位置尺寸 / 字号 / 加粗 / 对齐 / 多行）与图片框（`p:pic` + `media`），画布按 16:9 换算 EMU。
- Windows：文档模式「打开 DOCX 可编辑 / 导出 DOCX / 导出 QROF」，表格模式加「导出 XLSX」，幻灯片模式加「导出 PPTX」；有文件名时 `Ctrl+S` 直接覆盖，没文件名才弹框。
- Linux：`DoOpenPath` 按扩展名分派，`Ctrl+S` 回写 docx / xlsx / pptx，同样留 `.bak`。
- 已知限制（0.9.6 已全部补上，见上）：`.doc` / `.xls` / `.ppt` 老二进制格式不读；docx 列表不写 `numbering.xml`（回读成普通段落）；表格格内的图片（`<w:tbl>` 里的 drawing）读不进模型，回写会丢；xlsx 合并单元格与单元格图片、pptx 占位符样式 / 图表 / SmartArt 暂不支持；docx 里同一张图会在包里留两份（原 `image1` + 新 `qimg1`）。

**0.9.4 — 三个格式各有图标 + 表格/幻灯片能插图（Windows / Linux 同一版号）**

- 图标：程序图标之外，`.qrof` / `.qref` / `.qrsl` 各一套独立文件图标（同一母版体系：米白纸页 + 折角 + 深蓝大 Q，上半部分别是正文线 / 3×3 表格网格 / 16:9 幻灯片框）。Windows 走资源 ID 1/2/3/4 + 注册表 `DefaultIcon ,-2/-3/-4` 三套关联；Linux 走 hicolor 主题 `quiddre-officer` / `-qref` / `-qrsl` 三张 256px 图标 + `application/x-qrof|x-qref|x-qrsl` 三个 MIME。
- `QREF 2`：单元格可带图片（`img/imgLen`），新增行高（`heights=`），`QRefSetCellImage / QRefCellImage / QRefClearCellImage / QRefRowH / QRefSetRowH`；表格后接 `IMG 行,列,字节数` + base64 块。`QREF 1` 仍可读。
- `QRSL 2`：框分两种（`kind` 0 文字 / 1 图片），新增 `QSlAddImageBox / QSlSetImage / QSlBoxIsImage / QSlBoxImage`，`box=` 末位多一个 kind 字段。`QRSL 1` 仍可读。
- 幻灯片插图：插图片、右侧图片面板（原始 px 尺寸 + 框大小）、铺满画布 / 放大 10% / 缩小 10% / 删除这张图片；缩略页也画图片框。
- 表格插图：光标所在格贴图，按列宽等比缩放，行高自动长（上限 600），可删图。
- Windows 端 `--sl-pic` / `--sh-pic` 自检开关；Linux 端无原生文件对话框，插图走模态路径输入框。

**0.9.3 — QRSL 幻灯片格式（Windows / Linux 同一版号）**

- 新格式 `QRSL 1`：一张幻灯片 = 画布 960×540（16:9）+ 若干文本框，纯文本 UTF-8 + CRLF，转义同 QROF，带 BOM 也认。
- 一个文本框四件事：位置尺寸（画布坐标）、字号（pt）、加粗、左/中/右对齐，框内文字可多行。
- 幻灯片视图：左边页面列表（点缩略图跳页）、中间等比缩放的白色画布、右边文本框属性（字号 ±、B 加粗、左中右、删除这个文本框）。
- 编辑：点任意框定位光标，方向键走字走行（出框换框）、Home/End 行首行尾、回车换行、Backspace/Delete、Tab 换框，中文走系统 IME。
- 页面操作：加一页、删本页、上移、下移；加文本框、删文本框。
- 文件：新建幻灯片、打开 `.qrsl`、保存（Ctrl+S，没路径时问一次）、回文档。
- 标题条右侧胶囊改成 文档 / Qref 表格 / 幻灯片 三档，表格类模式下选项卡只留 文件 / 表格 / 视图。
- 命令行自检：`--slide` 直接进幻灯片，`--demo-sl` 出两页样例。

**0.9.2 — Qref 纯表格真做成功能（Windows / Linux 同一版号）**

- 新格式 `QREF 1`：一张表 = 行列数 + 列宽 + 每格文字，UTF-8 + CRLF，转义 `\\` `\t` `\r` `\n`，带 BOM 也认。
- 表格视图：列标 A…Z、AA…AF + 行号固定表头，左上角深蓝 Q 角块，当前格蓝框 + 闪烁光标；列宽不够铺满时只按显示摊开，不动存盘列宽。
- 编辑：方向键 / Tab / 回车 / Home / End 走格，退格、Delete 改字；Enter 换下一格、Tab 换右一格（Shift 反向）。
- 文件：新建表格（24×8）、打开 `.qref`、保存（没路径时问一次，Ctrl+S）、导出 TSV / TXT（给 Excel、WPS 吃）。
- 行列：加一行 / 加一列（最多 32 列）/ 删本行 / 删本列 / 清空表格。
- 表格模式下选项卡只留 文件 / 表格 / 视图，标题条右侧胶囊在 文档 / Qref 表格 之间切换，点「回文档」回正文，正文原样在。
- Qref 从「占位入口卡」改成内建视图，不再需要另外装 Qref.exe。

**0.9.1 — 外壳换成 1.0 新版面（Windows / Linux 同一套）**

- 标题条 34px + 六选项卡（文件 / 开始 / 插入 / 表格 / 页面 / 视图）+ 两行高度压缩的功能区 108px，不再是三行平铺按钮。
- 左边 186px 页面缩略图栏：真渲染的缩略页 + 当前页蓝框，点一下跳那页。
- 右边 238px 属性栏：段落 / 字符 / 页面三档，行距、段前后、对齐、列表、单元格边框、字号字形、纸张页边距都在里面改。
- 状态栏：字数 / 段 / 表 · 第几页共几页 · 缩放滑条。
- 标题条右侧 文档 / Qref 胶囊开关：Qref 按排期单独成程序，这一版点它给的是入口卡（同目录有 Qref.exe 就拉起）。
- Windows 端窗口改成无系统标题栏（自绘标题条，可拖可双击最大化，边框仍可拉伸）；功能区里补 撤销 / 重做、A4 与 Letter、三档边距、单元格四边单边切换。
- 配色统一：纸底 `#F4F1EA`、纸面 `#FCFAF5`、墨 `#1B222C`、主色 `#1E3A6B`、分隔 `#DCD5C6`。

## 0.9.0 — 表格吃满 + 版面可控 + PDF 出口

- 页面设置：`A4` / `Letter` 两种纸型，四边边距单独给（`QDocPageSetup`），排版与绘制全部改成问 `DocPW()/DocPH()`，不再写死 794×1123。
- 表格四件套：合并单元格（`cspan` / `crspan`，跨行跨列都行）、**每格四边独立边框**（`cborder` 位掩码）、**表头跨页重复**（`hdr=`，翻页时表头自动重画）、**拖列宽**（鼠标落在格盒右边缘拖，相邻两列一增一减，总宽不变）。
- 列表：项目符号 / 编号，悬挂缩进 30px，长段换行跟正文对齐；按钮是开关态，再点一次取消。
- 段距：段前、段后各 0–72 磅（`sb=` / `sa=`）。
- 剪贴板：Ctrl+C / X / V，X11 `CLIPBOARD` + `UTF8_STRING` 自己实现；**从表格复制一片单元格粘进表格会按行加成新行**（TSV 解析），粘到正文就是普通文本。
- 查找替换：Ctrl+F 连续查找、Ctrl+H 两段式替换（先问找什么，再问换成什么）。
- 图片：PNG 之外补上 **JPEG（libjpeg + setjmp 防坏图）与 BMP（24/32/8bpp，含 top-down）**，按魔数自动分派。
- 导出 PDF：cairo PDF 后端，页面按 `pw*72/96` 建面再缩放，出来就是标准 A4（595.5×842.25 pt），**文字可选可搜**；导出时自动关掉页边距参考线，前后各清一次 Pango 字形缓存（不清会段错误）。
- 打印：走 `lp`，没有打印机就 `xdg-open` 打开的 PDF 预览。
- DOCX 只读导入：**不引 zlib、不引 libxml2**，自带 INFLATE（存储块 + 固定/动态哈夫曼）、zip 中央目录解析、标签级 XML 扫描。段落、字号、粗体、对齐、表格、`gridSpan` 合并格、`&amp;` 实体全部带过来；存盘一律存成 QROF，不动原文件。
- QROF 升到 **4**：新增 `page w= h= ml= mt= mr= mb=`、`TB ... hdr=`、`P ... sb= sa= list= cspan= crspan= cborder=`；**QROF 3 仍可读**。

0.9.0 修掉的三个真 bug（都是验收时才暴露的）：PDF 导出段错误（缺 `cairo-pdf.h` 声明 + 字形缓存跨上下文）、打开文件后 Ctrl+Z 把文档撤成空白（`DoOpenPath` 把空文档压进了撤销栈，现改为打开即清栈）、列宽拖动点不中（原本按 `colw` 累加算边界，跟按版心归一化后的实际位置差几十像素，改成按排版后的格盒右边缘命中）。

已知没做：DOCX 回写、`.doc` 二进制、PPTX、PDF 反向解析（PDF 只出不进）、多栏、脚注、分节符。

**0.8.0 — 表格做进排版内核**

表格没有引入块级树，走的是一套更省事的办法：**一行 = 一个段落，行内用零宽、不可删的单元格分隔符（`U+0007`）切格**。于是光标、选区、撤销、IME、剪贴板这一整套偏移模型一行代码都不用改，表就是「带几个隐形墙的段落」。

- 插入：Ribbon「插入 → 表格」，输入 `3x4` 这样的行×列，落在光标段落之后，光标自动进第一格；列宽按版心均分。
- 编辑：`Tab` / `Shift+Tab` 前后换格，末格再 `Tab` 自动补一行；表内 `回车` 在当前行后加一行；`Home` / `End` 先归本格首尾、再按一次到整行首尾。
- 保护：格线永远删不掉——格首退格、格末 Delete 都直接停手；范围内有表格行时删除只清文字，段落与格子结构不动。
- 排版：每格独立断行（中文按字、西文按词），行高取本行最高那格再留上下白；整行放不下就整行挪到下一页，不劈开半行。表头（第一行）浅灰底，框线一格格画。
- 存储：QROF 升到 **QROF 3**，`TB cols= cw=` 声明表格，`P ... tbl= row=` 标出表格行，行内分隔符写成 `\a`（纯文本里就是制表符）。复制到剪贴板的分隔符也是 `\t`，贴到 Excel 直接分列。
- 字数：状态栏字数只算真字，隐形分隔符与图片占位不再算进去。

已知未做：合并单元格、列宽拖拽、边框样式、斜线表头、多栏、脚注、分节符。

**0.7.0** 内核长出内联图片与页眉页脚：图片走 WIC 解码（`32bppPBGRA` + `AlphaBlend`，透明 PNG 不出黑底），在正文里占一个字符位（`U+FFFC`）；页眉页脚每页重绘、支持 `{P}` / `{N}` 字段；QROF 2 把图片 base64 内嵌。

**0.6.0 — 自研排版内核第一层**

正文不再交给 RichEdit，改为自己排版、自己绘制：页面由程序用 GDI 画出来，行盒断行、段落流、A4 分页都在自己的代码里算。

- 页面：A4（794 × 1123 @96dpi），上下左右页边距 2.54 cm，多页纵向排布、页间留白与页面阴影，缩放 20%–100%（默认按窗口宽度铺满，最多 100%）。
- 断行：中文按字断行、西文按词断行、标点避头（行末不落句读），超出内容宽度自动换行。
- 段落：左/中/右对齐、首行缩进、行距档位（单倍 / 1.5 倍 / 2 倍）。
- 字符：加粗、下划线、五档字号（9 / 12 / 14 / 16 / 18 pt，宋体）。
- 编辑：光标（按方向键、Home/End、鼠标点选与拖选）、选区内改格式、撤销/重做（快照栈 64 级）、剪切/复制/粘贴、IME 中文输入（组字串走 `WM_IME_COMPOSITION`）。
- 保存：`.qrof`（自研格式）、导出 RTF、导出 TXT。

**0.5.0** `.qrof` 挂进系统：exe 内置第二个图标资源（索引 1，纸页压叠 Q），`DefaultIcon` 指向 `QuiddreOfficer.exe,1`；双击 `.qrof` 由命令行把路径带进来直接打开；exe 带版本信息；新增 `register.bat` / `unregister.bat` 写 `HKCU\Software\Classes`，不需要管理员。

**0.4.0** 自研文档格式 **QROF**：默认保存 `.qrof`，可读纯文本结构（`P` 段落 / `R` 字符格式 / `T` 文字），存对齐、行距、首行缩进与每个字符块的字号、加粗、下划线。打开按扩展名分流：`.qrof` 走自研解析器，`.rtf` 走系统组件，其它格式明确提示不支持。

## 内核结构

```
src/
  qdoc.h/.c     文档模型：段落数组 + run 数组（文字 run / 图片 run），表格（表头 + 行号），页眉页脚，QROF 3 读写，TXT 导出
  layout.h/.c   排版：行盒断行、表格逐格断行与整行不跨页、段落流、页高溢出分页，光标命中与行位置反查
  main.c        外壳：Ribbon、自绘页面、光标与选区、IME、撤销栈、剪贴板、滚动、绘制（含表格两阶段绘制）
```

一条数据流：`QDoc`（纯模型）→ `LayoutBuild`（算出每页每行，表格行另出 `QTableFrag`）→ `Paint`（先铺表头底色，再画字，最后压框线）→ 光标/选区/命中都查同一份 `QLayout`。模型与排版解耦，表格只加了一种「行框」概念，编辑层没动。

排版的坐标全部是「页内坐标」，绘制时加上页偏移与页边距，缩放只作用在绘制与命中换算上——换缩放不重排，所以拖动缩放条不会跳动。

## 自有格式命名

Quiddre 的办公格式统一是 **Q + 三字母**，前两位固定 **QR**，后两位是用途码：

- `QROF` — 文档（OF，Office text）
- `QREF` — 表格（EF，shEEt）
- `QRSL` — 幻灯片（SL，Slide）
- `QRDM` — 图表（DM，Diagram），流程图与思维导图共用一套

前两位相同不是巧合，标的是"Quiddre 办公套件"这一族；后两位才用来分件。以后再加格式也照这条：`QR` 打头、后两位先把用途想清楚再定，不许出现 `QRDoc`、`QRXX2` 这种带小写或带数字的写法。

压缩与媒体那条线不套这个前缀——`QUP` 是压缩、`QAF` / `QIVEO` 是音视频，各自独立编号，免得两族混在一起。

## QROF 格式

纯文本、UTF-8、行式：

```
QROF 6
font=宋体

HDR Quiddre Officer 0.8.0 · 第 {P} 页
FTR 第 {P} 页 / 共 {N} 页
P align=1 line=1 indent=0
R b=1 u=0 size=18
T Quiddre Officer
R img=1 w=602 h=253
D iVBORw0KGgoAAAANSUhEUgAA...
E
TB cols=3 cw=200,200,202
P align=1 line=0 indent=0 tbl=0 row=0
R b=1 u=0 size=12
T 格式\a类型\a说明
P align=1 line=0 indent=0 tbl=0 row=1
R b=0 u=0 size=12
T QROF\a自有格式\a纯文本行式，可读写往返
```

`\\` 转义反斜杠，`\a` 是表格单元格分隔符（`U+0007`，纯文本里等价于制表符）。图片本体是 base64，每行 78 列、行首 `D `，`E` 收尾；`w`/`h` 是显示尺寸（像素），原图尺寸由解码器自己给。`TB` 行声明表格的列数与每列宽度，紧跟其后的连续 `P ... tbl= row=` 段落就是这张表的各行。人能用记事本看，机器能稳定往返。

3.1 起文件头是 `QROF 6`，多了两类行：

- `STY <i> size= b= i= f= al= ln= ind= sb= sa= c= name=<样式名>`：六行，`i` 0–5 对应正文 / 标题 1 / 标题 2 / 标题 3 / 目录标题 / 目录条目。老文件没有这六行时按内置默认值补。
- `TOC par=<占位段号> n=<条目数> lv=<抓几级标题>`：一行，只在有目录时出现。
- 段落行的 `P ...` 行尾可能多一个 ` sty=<样式号>`，缺省即 0（正文）。

## 图标体系（自有规则）

1. 文件图标是「纸页 + 大写 Q 压叠」两层：竖长米白纸页、右上折角、几行淡灰文字线；深蓝 Q 压在纸页下半部并越过纸页边缘，Q 与纸页之间留一圈白色细分离边。
2. 不做外贴小角标。这跟 WPS 的区别就在这一点：WPS 的类型标识是贴在纸面上的一枚小方块，缩小会糊；我们把标记放大压上去，让它成为主体。
3. 配色只有深蓝 `#1B3A6B`、米白 `#FAF7F0`、浅灰 `#C8C4BC` 三色，纯平涂，无渐变、无阴影。
4. 程序图标与文件图标分开：程序图标是米白底上的实心 Q（无纸页），文件图标带纸页。
5. 16px 的取舍：纸页退成浅色块，Q 仍要清楚；不依赖纸面上的文字线在小尺寸可读。
6. 每套 ico 含 16/20/24/32/40/48/64/128/256 九档，系统按 DPI 选。

## 安装与文件关联

绿色版，不写 Program Files。把 `QuiddreOfficer.exe` 放到任意目录，双击 `register.bat` 即完成七种扩展名关联（`.qrof` `.qref` `.qrsl` `.md` `.markdown` `.csv` `.tsv`）：

- `HKCU\Software\Classes\.qrof` → `Quiddre.QrofDoc`，图标 `QuiddreOfficer.exe,-2`（纸页 Q）
- `HKCU\Software\Classes\.qref` → `Quiddre.QrefSheet`，图标 `-3`（表格 Q）
- `HKCU\Software\Classes\.qrsl` → `Quiddre.QrslDeck`，图标 `-4`（幻灯片 Q）
- `HKCU\Software\Classes\.md` / `.markdown` → `Quiddre.Markdown`，图标 `-2`
- `HKCU\Software\Classes\.csv` / `.tsv` → `Quiddre.CsvSheet`，图标 `-3`
- 每条都写 `shell\open\command` = `"QuiddreOfficer.exe" "%1"`

`unregister.bat` 逐条删掉这些键，不动已存在的文件。移动 exe 后需重新跑一次 `register.bat`，因为注册表里记的是绝对路径。安装器版会自己写好这七条。

## 编译

需要 MinGW-w64 gcc（UCRT 运行时）。仓库自带定位逻辑：把工具链放在 `toolchain/mingw64` 或加入 PATH 均可。

```
build.bat
```

输出 `QuiddreOfficer.exe`（约 368 KB）。

手动编译：

```
gcc -O2 -municode -mwindows -Wall -DUNICODE -D_UNICODE ^
    src\main.c src\qdoc.c src\layout.c build\app.res ^
    -o QuiddreOfficer.exe -lgdi32 -luser32 -lcomdlg32 -lshell32 -limm32 ^
    -lole32 -loleaut32 -luuid -lwindowscodecs -lmsimg32
```

## Linux 版（0.9.0-linux）

同一份 `qdoc.c`、`layout.c` 一个字不改，靠一层平台垫层编过 Linux：

```
src/platform/linux/shim/windows.h   # 伪装成 <windows.h>：类型、常量、文件 IO、GDI 假面
src/platform/linux/shim/shim.c      # POSIX 文件、手写 UTF-8、Pango 字体度量
src/platform/linux/render.{h,c}     # cairo 页面绘制（页眉页脚、表格框线、内联图）
src/platform/linux/main_linux.c     # X11 + cairo 外壳（自绘工具条、模态输入框、XIM 中文）
src/platform/linux/qrender.c        # 命令行渲染器：qrof → 每页 PNG
```

构建（Linux 本机）：

```
make -f Makefile.linux all      # 产出 build/linux/quiddre-officer 与 build/linux/qrender
bash packaging/linux/package.sh 0.9.0
```

产出两份包：

- 绿色版 `QuiddreOfficer-0.9.0-linux-x86_64.tar.gz`（156 KB，解压即跑，`install.sh` 可进菜单并关联 .qrof）
- 安装包 `quiddre-officer_0.9.0_amd64.deb`（115 KB，`sudo dpkg -i` 即可）

裸二进制 137 KB；界面自绘，不依赖 GTK/Qt，只用 cairo + pango + X11。

Windows 版与 Linux 版口径差异：QROF 只存磅值/对齐/行距/列宽比例，不存像素坐标；
字体度量一个走 GDI 宋体、一个走 Pango（Noto Serif CJK），行高略有不同，
同一份文件页数可能差一页，但结构完全一致、两边都能读写。

Linux 版 0.9.0 已对齐 Windows 口径：合并单元格、独立边框、表头跨页、拖列宽、
列表编号、段前段后、剪贴板（含表格块粘贴）、查找替换、JPEG/BMP、导出 PDF、打印、
DOCX 只读导入全部可用。仍没做：DOCX 回写、PPTX、PDF 反向解析。

Linux 外壳的 PDF 是 cairo 矢量后端，文字可选可搜；这一步暂时没有 Windows 等价物，
Windows 侧是否走位图 PDF 待定（见路线）。

## 目标能力

| 格式 | 读 | 写 | 说明 |
|---|---|---|---|
| .qrof | ✓ | ✓ | 自有格式；QROF 4 支持表格合并/边框/表头、内联图片、页眉页脚、页面设置、列表 |
| .qref | ✓ | ✓ | 0.9.2 起的纯表格格式（QREF 1）：行列 + 列宽 + 每格文字，也能导 TSV/TXT |
| .qrsl | ✓ | ✓ | 0.9.3 起的幻灯片格式（QRSL 1）：960×540 画布 + 多文本框（坐标/字号/加粗/对齐） |
| .rtf | ✓ | ✓ | 借系统 RichEdit 转换，只做桥 |
| .txt | 导出 | ✓ | 纯文字，表格按制表符分列 |
| .md | ✓ | ✓ | 0.9.7 起直接读写：标题/粗体/列表/引用/代码块/表格/图片 |
| .csv | ✓ | ✓ | 0.9.7 起直接读写：BOM 探测、UTF-8 / GBK、引号转义 |
| .tsv | ✓ | ✓ | 同上，分隔符为制表符 |
| .docx | ✓ | ✓ | 0.9.5 起直接改直接存回（原文件留 .bak）；0.9.0 的只读导入仍保留 |
| .doc | ✓ | ✓ | 1.5 起打开即可改、Ctrl+S 直接写回 Word 97 原文件（写前留 .bak）；图片/表格/列表降级写回 |
| .xlsx | ✓ | ✓ | 0.9.5 起直接改直接存回，0.9.6 补合并单元格与单元格图片；不做透视与图表全量 |
| .pptx | ✓ | ✓ | 0.9.5 起直接改直接存回，0.9.6 保住占位符样式/图表/SmartArt；不做母版与动画 |
| .xls | ✓ | ✓ | 1.3 只读，1.5 起写回 BIFF8 原格式 |
| .xlsb | ✓ | ✓ | 1.4 只读，1.5 起写回 BIFF12 原格式（二进制工作簿） |
| .ppt | ✓ | ✓ | 1.3 只读，1.5 起写回 PowerPoint 97；1.6 起编辑式回写；1.7 起变长加字与拖动位置都直接回写，母版/图片/色块/字号原样保留 |
| .wri | ✓ | ✓ | 1.5 起写回 Windows Write（3.x 裸文件 / 95 后的 OLE） |
| .prc / .pdb | ✓ | ✓ | 1.5 起写回 PalmDoc / Mobipocket，PDB 头大端 |
| .pdf | ✓ | ✓ | 1.5 起导入改完存回：按当前排版重排导出，非逐字节回写，原件进 .bak |
| .xml（Word 2003） | ✓ | — | 2.0 起读：`w:wordDocument` 一支，标题/字号/粗斜/对齐/实体都认；按根元素分辨，写侧另存 QROF 或 docx |
| .xml（Excel 2003） | ✓ | — | 2.0 起读：`ss:Table / ss:Row / ss:Cell / ss:Data`，`ss:Index` 跳列，数字与文本都进格子 |
| .mht / .mhtml | ✓ | — | 2.0 起读：MIME 里取 `text/html`，base64 与 quoted-printable 都解，转 HTML 解析 |
| .fodt / .fods / .fodp | ✓ | — | 2.0 起读：平面 ODF，与 .odt/.ods/.odp 共用同一套解析主体（图片取不到，flat 里没有包） |
| .xlam / .ppam / .sldx / .sldm | ✓ | ✓ | 2.0 起按 xlsx / pptx 同引擎打开，加载项与幻灯片库都是同一套 OOXML |
| .qrdm | ✓ | ✓ | 自有图表格式（QRDM 1）：节点 + 连线，`kind=flow\|mind` 一套读写，独立图表窗口可改可存可导出 PNG，双击抢默认 |

## 路线

1. ~~排版内核：行盒、段落流、分页~~（0.6.0 完成）
2. ~~内联图片 + 页眉页脚 + QROF 2~~（0.7.0 完成）
3. ~~表格引擎：行=段落 + 零宽单元格分隔符、逐格断行、整行不跨页~~（0.8.0 完成）
4. ~~表格增强：合并/独立边框/表头跨页/列宽拖拽~~（0.9.0 完成）
5. ~~docx 解包：自带 INFLATE + 标签级 XML（不引 zlib/libxml2）~~（0.9.0 完成，只读）
6. ~~幻灯片渲染（PPTX）~~（0.9.3 完成）
7. ~~PDF 判读与转换~~（0.9.8 导入、1.5 重排存回）
8. 体积压缩（目标安装包 12–15 MB）
9. ~~Linux 版：平台垫层 + cairo 外壳 + 绿色版/.deb~~（0.8.0-linux 完成）
10. ~~剪贴板与 JPEG 解码补齐~~（0.9.0 完成）
11. 老二进制写回全量对齐 Office 原版版式（`.ppt` 母版/绘图树、`.doc` 图片与表格）
12. ~~冷门格式补充：Office 2003 XML、单文件网页、平面 ODF、加载项后缀~~（2.0 完成）
13. ~~2.1：56 个后缀全量回归、双壳分派缺口补齐~~（2.1 完成）
14. ~~2.2：模板后缀、SYLK/DIF/dBASE、EML、StarOffice 1.x、Lotus 1-2-3~~（2.2 完成）
15. ~~2.3 QRDM 图表窗口：思维导图 + 流程图，独立窗口、加节点、拖动、改名、存盘、导出 PNG、抢默认~~（2.3 完成）
16. ~~2.4 表格内核：函数求值（SUM / AVERAGE / COUNT / IF 起手）、排序与筛选、冻结窗格、合并单元格、柱状与折线图~~（2.4 完成）
17. ~~2.5 图表增强：正交折线 + 箭头避障、吸附对齐、Tab/Enter 键盘流、导出 `.mm` / Markdown / PDF、导入 `.mm` / OPML / `.drawio` 只读~~（2.5 完成）
18. ~~2.6 联动：导图一键转幻灯大纲、图嵌文档与幻灯片~~（2.6 完成）
19. ~~2.7 邮件：`.eml` MIME 递归完善、`.msg` 只读~~（2.7 完成）
20. ~~2.7 日历名片：`.ics / .vcf` 读写~~（2.7 完成）
21. ~~2.7 固定页：`.xps / .oxps` 只读~~（2.7 完成）
22. 2.7 尾巴：插文档图按版心自适应、插幻灯 `Ctrl` 铺满画布（2.7 完成）
23. ~~国产 UOF（`.uof / .uot / .uof3 / .uot3 / .uos / .uop` 系列）读写~~（2.8 完成）
24. ~~WPS 家族 `.wps / .et / .dps`（含模板）按容器认路，Office 壳读写、私有二进制只读~~（2.9 完成）

## 版权

© 2026 Quiddre (LZM). All Rights Reserved.

## Windows 版（0.9.0）

与 Linux 同一份 `qdoc.c` / `layout.c` / `docx.c`，外壳是原生 Win32 + GDI：
页面按文档度量建离屏位图、再整体缩放贴到窗口，正文绘制函数 `DrawPageContent()`
屏幕与打印机共用一份，所以导出与打印跟屏幕看到的是同一套坐标。

```
build-all.bat                      # 编主程序 + 安装器 + 打两份包
dist\windows\
  QuiddreOfficer-0.9.0-Setup.exe              710 KB   安装器（自解压，不需要管理员）
  QuiddreOfficer-0.9.0-windows-portable.zip   273 KB   绿色版（解压即跑，register.bat 关联 .qrof）
```

安装器没引 Inno / NSIS：主程序以「载荷 + 16 字节尾记录（uint64 长度 + `QOINST01`）」
追加在安装器自己后面，运行时读自己的尾巴还原；装到
`%LOCALAPPDATA%\Programs\QuiddreOfficer`，建桌面与开始菜单快捷方式、
写 `HKCU\Software\Classes\.qrof` 关联、登记卸载项。支持 `/silent`、`/uninstall`。

**PDF 口径差异（说清楚）**：Windows 版导出 PDF 走系统的「Microsoft Print to PDF」
虚拟打印机，用 `MM_ANISOTROPIC` 把页面坐标映射到打印机、直接用 GDI 画正文，
所以出来是矢量字、可选中可搜索，与 Linux 的 cairo 后端等价；代价是依赖系统自带
那个虚拟打印机（Win10 起都有），机器上没有就明确报错，不偷偷退化成位图。

Windows 侧另外给了一个无界面自检入口：

```
QuiddreOfficer.exe --pdf 进.qrof 出.pdf
```

用来在没有窗口的环境下验导出（打 Release 前跑一遍）。
