Quiddre Officer Windows 版安装指导（1.3）
==========================================
（© 2026 Quiddre (LZM). All Rights Reserved.）

要哪个版本
  安装器版  QuiddreOfficer-1.3-Setup.exe   一直下一步，装到当前用户目录，不弹管理员
  绿色版    QuiddreOfficer-1.3-windows-portable.zip   解压就一个文件夹，双击跑

一、安装器版（推荐给不折腾的）
  1. 双击 QuiddreOfficer-1.3-Setup.exe
  2. 点「安装」，等进度条走完
  3. 桌面会出现 Quiddre Officer，开始菜单里也有
     三种自家文件双击直接开：.qrof 正文 / .qref 表格 / .qrsl 幻灯片，
     各有自己的图标（纸页 Q / 表格网格 Q / 幻灯片框 Q）
  去处： %LOCALAPPDATA%\Programs\QuiddreOfficer
  卸载：开始菜单 → Quiddre Officer → 「卸载 Quiddre Officer」
        （快捷方式、三种文件关联、目录一起清掉，不留垃圾）

二、绿色版（推荐给要拷着走的）
  1. 解压到任意目录（U 盘也行）
  2. 双击 QuiddreOfficer.exe 直接用，不写系统目录、不装服务
  3. 想让三种自家文件双击能开：双击 register.bat（只写 HKCU，不要管理员）
     想撤掉：双击 unregister.bat

三、1.3 新增：老式二进制只读
  以前遇到 .doc / .xls / .ppt 只能请你去 Office 另存一遍，现在直接双击就能看。
  · .doc（Word 97-2003）：正文按段落完整还原，中文不乱码，表格单元格转成制表符。
    字符级格式（粗体/斜体/字号/颜色）不导入，只保证文字与分段正确。
  · .xls（Excel 97-2003）：多工作表一起进来，每张表的名字、行列、文字、数字、
    公式算出来的值、合并单元格、列宽都带上；公式本身不保留，进来的是结果值。
  · .ppt（PowerPoint 97-2003）：按页导入，每页第一个文本框当标题、其余当正文。
    版式、图片、动画不导入。
  三者的共同规矩：只读。打开后标题栏显示的是 a.qrof / a.qref / a.qrsl，
  Ctrl+S 存的是这三个自家格式，原文件一个字节都不动。
  底层是自己写的 OLE2 复合文档解析器（cfb.c），不依赖任何 Office 组件、不碰 WPS 的 DLL。

四、1.2 已有：字符格式与多表
  字符：斜体、字色（五档色板轮换）、上标、下标、字体族（宋/黑/楷/仿宋/雅黑/Arial/Times），
    和粗体、下划线、六档字号一起，能存进 QROF、也能带进 DOCX / ODT / MD / HTML / RTF / EPUB
  表格：一张表最多 16 个工作表，新工作表 / 切换工作表两个按钮；公式引擎支持
    A1 与 $A$1、区域、四则与比较、SUM/AVERAGE/MIN/MAX/COUNT/ABS/INT/ROUND/SQRT/IF，
    循环引用报 #CIRC!；数字格式六档（常规 / 两位小数 / 千分位 / 百分比 / 货币 / 整数）
  OFD：国产版式文件能读能写，读回还原文字与图片的位置

五、1.0 / 1.1 已有：冷门格式
  写：.md .csv .tsv .rtf .pdf .html .json .txt .ofd 与自家 .qrof .qref .qrsl
  读：上面这些加 .docx .xlsx .pptx .odt .ods .odp .epub .prc .pdb .wri

六、0.9.0－0.9.3 已有
  写：正文、加粗、下划线、五档字号、左中右对齐、行距、首行缩进、图片（PNG/JPEG/BMP/GIF）
  版面：纸张 A4 / Letter，四边边距各自可调（点「视图 → 页面」，写「A4 72 80 72 80」）
  表格：插入、加行、合并右、合并下、单格四边框开关、表头跨页重复、拖列宽
  段落：项目符号、编号、段前段后距（磅）
  幻灯片：加一页 / 删本页 / 上移 / 下移、加文本框 / 删文本框、
     字号 ±、加粗、左中右对齐、左栏缩略页点一下跳页
  查找：Ctrl+F 找下一处，Ctrl+H 替换
  剪贴板：Ctrl+C / X / V，也能从 Excel 复制一片格子粘进表里
  出：导出 TXT、导出 RTF、导出 PDF（走系统「Microsoft Print to PDF」，文字可选可搜）、打印

七、快捷键
  Ctrl+N 新建   Ctrl+O 打开   Ctrl+S 保存
  Ctrl+Z 撤销   Ctrl+Y 重做
  Ctrl+A 全选   Ctrl+C/X/V 复制剪切粘贴
  Ctrl+F 查找   Ctrl+H 替换   Ctrl+P 打印
  Ctrl+加号/减号 缩放，Ctrl+0 回到 100%
  表格里 Tab / Shift+Tab 换格，末格 Tab 自动补一行
  幻灯片里 Tab 换框，方向键走出框会跳到下一个框

八、做不到的（说清楚，别猜）
  · .xlsb（Excel 二进制工作簿）还没做，排在 1.4
  · .doc / .xls / .ppt 只读，不能存回原格式；要 .doc 就在这另存成 .docx
  · DOCX 只读导入后再保存会存成 QROF，不改原文件
  · QRSL 的图片框不能拖动改位置、不能拉边框改尺寸，只能铺满 / 缩放 / 删
  · 幻灯片左侧缩略页只画图片框，不画文字
  · 表格列数上限 16（Qref 表格 32）；表与表之间要有一个普通段落
  · WPS 私有格式（.wps / .et / .dps 那一套）不做

九、装不上怎么办
  · 提示写不进去：先确认没有另一个 Quiddre Officer 在跑（任务管理器结束掉）
  · 导 PDF 没反应：这台机器缺「Microsoft Print to PDF」虚拟打印机，
    到 设置 → 蓝牙和其他设备 → 打印机和扫描仪 → 添加设备 里把它加回来
  · 双击 .qrof / .qref / .qrsl 提示没有关联：绿色版请先跑 register.bat
  · .doc 打开是空白：确认是 Word 97 及以后的文件；Word 6.0/95 太老，暂不支持
