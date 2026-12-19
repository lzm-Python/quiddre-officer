Quiddre Officer Windows 版安装指导（0.9.4）
==========================================
（© 2026 Quiddre (LZM). All Rights Reserved.）

要哪个版本
  安装器版  QuiddreOfficer-0.9.4-Setup.exe   一直下一步，装到当前用户目录，不弹管理员
  绿色版    QuiddreOfficer-0.9.4-windows-portable.zip   解压就一个文件夹，双击跑

一、安装器版（推荐给不折腾的）
  1. 双击 QuiddreOfficer-0.9.4-Setup.exe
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

三、0.9.4 新增
  幻灯片插图：进幻灯片页点「插入图片」，输图片路径（PNG/JPEG/BMP），
     图片以「图片框」落在画布上；点中图片框，右边属性栏变成「图片」面板，
     能看原始 px 尺寸与框大小，四个按钮：铺满画布 / 放大 10% / 缩小 10% /
     删除这张图片。左侧缩略页也画图片框。
  表格插图：进 Qref 表格页，光标放到目标格，点「插入图片」输路径，
     图片贴进格子并按列宽等比缩放，那一行行高自动长；要删点「删图片」。
  行高：带图的行行高会存进文件（QREF 2 的 heights=），下次打开还是那个高度。
  三个文件图标：程序 Q、.qrof 纸页 Q、.qref 表格网格 Q、.qrsl 幻灯片框 Q。

四、0.9.0－0.9.3 已有
  写：正文、加粗、下划线、五档字号、左中右对齐、行距、首行缩进、图片（PNG/JPEG/BMP/GIF）
  版面：纸张 A4 / Letter，四边边距各自可调（点「视图 → 页面」，写「A4 72 80 72 80」）
  表格：插入、加行、合并右、合并下、单格四边框开关、表头跨页重复、拖列宽
  段落：项目符号、编号、段前段后距（磅）
  幻灯片（0.9.3）：加一页 / 删本页 / 上移 / 下移、加文本框 / 删文本框、
     字号 ±、加粗、左中右对齐、左栏缩略页点一下跳页
  查找：Ctrl+F 找下一处，Ctrl+H 替换
  剪贴板：Ctrl+C / X / V，也能从 Excel 复制一片格子粘进表里
  存：QROF 4 / QREF 2 / QRSL 2（都是纯文本可读，记事本能开、能 diff、坏了能手改）
  出：导出 TXT、导出 RTF、导出 PDF（走系统「Microsoft Print to PDF」，文字可选可搜）、打印
  读：.qrof / .qref / .qrsl、.docx（只读导入，段落/字号/粗体/对齐/表格/合并格都带过来，
     图片与页眉页脚暂不导入）、.rtf

五、快捷键
  Ctrl+N 新建   Ctrl+O 打开   Ctrl+S 保存
  Ctrl+Z 撤销   Ctrl+Y 重做
  Ctrl+A 全选   Ctrl+C/X/V 复制剪切粘贴
  Ctrl+F 查找   Ctrl+H 替换   Ctrl+P 打印
  Ctrl+加号/减号 缩放，Ctrl+0 回到 100%
  表格里 Tab / Shift+Tab 换格，末格 Tab 自动补一行
  幻灯片里 Tab 换框，方向键走出框会跳到下一个框

六、做不到的（说清楚，别猜）
  · .doc（97-2003 老二进制）不支持，先在 Word/WPS 里另存成 .docx
  · PPT / PPTX 导入导出不支持（自家幻灯片走 QRSL）
  · PDF 只出不进（导 PDF 可以，反向解析还没做）
  · DOCX 只读导入，保存时存成 QROF，不改原文件
  · QRSL 的图片框不能拖动改位置、不能拉边框改尺寸，只能铺满 / 缩放 / 删
  · 幻灯片左侧缩略页只画图片框，不画文字
  · 表格列数上限 16（Qref 表格 32）；表与表之间要有一个普通段落

七、装不上怎么办
  · 提示写不进去：先确认没有另一个 Quiddre Officer 在跑（任务管理器结束掉）
  · 导 PDF 没反应：这台机器缺「Microsoft Print to PDF」虚拟打印机，
    到 设置 → 蓝牙和其他设备 → 打印机和扫描仪 → 添加设备 里把它加回来
  · 双击 .qrof / .qref / .qrsl 提示没有关联：绿色版请先跑 register.bat
