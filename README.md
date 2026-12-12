# Quiddre Officer

纯 C 实现的 Windows 文档工作台。目标不是替代 WPS，而是把「按规范排版 + 批量产出」这件事做准。

## 当前状态

- 0.5.0：`.qrof` 真正挂进系统。exe 内置第二个图标资源（索引 1，纸页压叠 Q），注册表 `DefaultIcon` 指向 `QuiddreOfficer.exe,1`；双击 `.qrof` 由命令行把路径带进来，直接打开。exe 带上版本信息（FileVersion 0.5.0）。新增 `register.bat` / `unregister.bat`，写 `HKCU\Software\Classes`，不需要管理员。
- 0.4.0：自研文档格式 **QROF**。默认保存 `.qrof`，明确的可读纯文本结构（`P` 段落 / `R` 字符格式 / `T` 文字），存段落对齐、行距、首行缩进与每个字符块的字号、加粗、下划线。打开按扩展名分流：`.qrof` 走自研解析器，`.rtf` 走系统组件，其它格式直接提示不支持。
- 导出三条：QROF（副本）、RTF（给 Word/WPS）、TXT（纯文字）。
- 外壳为功能区（Ribbon）式，三个标签：文件（新建/打开/保存，导出 QROF/RTF/TXT）、开始（字号/B/U、对齐、行距、缩进）、视图（放大/缩小/100%）。
- 单文件 exe 约 190 KB，仅依赖系统 DLL，免安装不联网。
- 尚未实现 docx / xlsx / pptx / PDF；表格、图片、页眉页脚、分页、多页需自研排版内核后接入。

## 图标体系（自有规则）

1. 文件图标是「纸页 + 大写 Q 压叠」两层：竖长米白纸页、右上折角、几行淡灰文字线；深蓝 Q 压在纸页下半部并越过纸页边缘，Q 与纸页之间留一圈白色细分离边。
2. 不做外贴小角标。这跟 WPS 的区别就在这一点：WPS 的类型标识是贴在纸面上的一枚小方块，缩小会糊；我们是把标记放大压上去，让它成为主体。
3. 配色只有深蓝 `#1B3A6B`、米白 `#FAF7F0`、浅灰 `#C8C4BC` 三色，纯平涂，无渐变、无阴影。
4. 程序图标与文件图标分开：程序图标是米白底上的实心 Q（无纸页），文件图标带纸页。
5. 16px 的取舍：纸页会退成浅色块，Q 仍要清楚；不依赖纸面上的文字线在小尺寸可读。
6. 每套 ico 含 16/20/24/32/40/48/64/128/256 九档，系统按 DPI 选。

## 安装与文件关联

绿色版，不解压安装、不写 Program Files。把 `QuiddreOfficer.exe` 放到任意目录，双击 `register.bat` 即完成 `.qrof` 关联：

- `HKCU\Software\Classes\.qrof` → `Quiddre.QrofDoc`
- `Quiddre.QrofDoc\DefaultIcon` → `QuiddreOfficer.exe,1`（第 2 个图标资源）
- `Quiddre.QrofDoc\shell\open\command` → `"QuiddreOfficer.exe" "%1"`

`unregister.bat` 只删这两处注册表项，不动已存在的 `.qrof` 文件。移动 exe 后需重新跑一次 `register.bat`，因为注册表里记的是绝对路径。

## 编译

需要 MinGW-w64 gcc（UCRT 运行时）。仓库自带定位逻辑，把工具链放在 `toolchain/mingw64` 或加入 PATH 均可。

```
build.bat
```

输出 `QuiddreOfficer.exe`。

CMake 用户：

```
cmake -B build -G "MinGW Makefiles"
cmake --build build
```

## 目标能力

| 格式 | 读 | 写 | 说明 |
|---|---|---|---|
| .docx | ✓ | ✓ | 结构级转换，不承诺逐像素一致 |
| .doc | 转换 | 转换 | 借助外部转换器，不做原生写回 |
| .xlsx | ✓ | ✓ | 基础公式，不做透视与图表全量 |
| .pptx | ✓ | ✓ | 形状、文本框、图片，不做母版与动画 |
| .pdf | ✓ | 导出 | 另含页面操作与转 TXT / DOCX / DOC |

## 路线

1. 排版内核：DirectWrite 整形、行距、首行缩进、页边距
2. docx 解包：minizip + libxml2
3. 表格引擎
4. 幻灯片渲染
5. PDF 渲染与转换
6. 体积压缩（目标安装包 12–15 MB）
