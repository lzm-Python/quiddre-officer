Quiddre Officer Linux 版安装指导
================================
（© 2026 Quiddre (LZM). All Rights Reserved.）

一、绿色版（tar.gz）——不装系统，解压就能用
1. 解压：  tar -xzf QuiddreOfficer-0.9.0-linux-x86_64.tar.gz
2. 直接跑： cd QuiddreOfficer-0.9.0-linux-x86_64 && ./quiddre-officer
3. 想让它进菜单、让 .qrof / .docx 双击能打开，执行：
       ./install.sh
   默认装到 ~/.local（不需要 root）；想装到别处：
       PREFIX=/opt/quiddre-officer ./install.sh
4. 卸载： ./uninstall.sh

二、安装包（.deb）——Debian / Ubuntu / 深度 等
   sudo dpkg -i quiddre-officer_0.9.0_amd64.deb
   依赖缺了再补： sudo apt-get -f install
   卸载： sudo apt-get remove quiddre-officer

三、运行要求
   x86_64 架构，X11 桌面（GNOME / KDE / XFCE / 深度桌面都行）
   依赖库：libcairo2、libpango-1.0-0、libpangocairo-1.0-0、libx11-6、libjpeg62
   不需要 GTK、不需要 Qt、不需要任何运行时（纯 C，逻辑全在自己身上）

四、0.9.0 新增 / 怎么用
   · 页面设置：点「页面」，输入「A4 96 96 96 96」或「Letter 60 60 60 60」
     （纸型 + 上 右 下 左 边距，单位是 96dpi 像素；A4 默认 96，Letter 是 816x1056）
   · 项目符号 / 编号：光标放在段落里点「列表」「编号」，再点一次取消；
     长段落换行后跟正文对齐（悬挂缩进 30px）
   · 段前段后距：点「段距」，输入两个数字（磅），例如「6 12」
   · 表格合并：光标进格子里，点「合并右」横向合并、点「合并下」纵向合并
   · 单元格边框：点「边框」整格四边开/关（再点回来）
   · 表头重复：点「表头」，当前行变成表头，跨页时每页顶部重复
   · 拖列宽：鼠标落在表格竖线上按住左右拖，相邻两列一增一减，总宽不变
   · 剪贴板：Ctrl+C / Ctrl+X / Ctrl+V，也有按钮；从别的表格复制一片单元格
     粘进表格，会一行一行加成新行（Tab 分格）；粘到正文就是普通文本
   · 查找替换：Ctrl+F 输入要找的字，再按「查找」继续找下一处；
     Ctrl+H 替换（第一次问找什么，第二次问换成什么，回车替换当前一处）
   · 导出 PDF：点「导出PDF」，同名 .pdf 落在文档旁边，A4 实物尺寸、文字可选可搜
   · 打印：点「打印」，交给系统默认打印机（lp），没装打印机时打开 PDF 预览
   · 图片：点「插图」，支持 PNG / JPEG / BMP
   · 打开 DOCX：Ctrl+O 输 .docx 路径即可只读导入（段落、表格、合并格、
     字号粗体对齐都带过来；图片、页眉页脚、样式暂不导入），
     存盘一律存成 QROF，不覆盖原 docx
   · 表格：点「表格」输 3x4；Tab 跳下一格，最后一格 Tab 加一行
   · 页眉页脚：点「页眉」/「页脚」，写 {P} 当前页、{N} 总页数
   · 撤销/重做：Ctrl+Z / Ctrl+Y（打开新文件会清空撤销栈，不会把文件撤成空白）

五、QROF 格式
   QROF 4 = 纯文本可读，记事本能打开、能 diff、坏了能手改。
   0.9.0 存出来带 page= / hdr= / cspan= / sb= / sa= / list= 这些参数；
   老的 QROF 3 照样能打开。

六、命令行渲染器 qrender（随包附带）
   ./qrender a.qrof out 1.0
   会把 a.qrof 每页渲染成 out-p1.png、out-p2.png …，用来在没有窗口的环境下
   检查排版、表格、分页是否正确。

七、已知边界
   · DOCX 只读导入，不回写；老 .doc（97-2003 二进制）不支持
   · PDF 只出不进（0.9.0 不做 PDF 反向解析）
   · 表格列数上限 16；表与表之间要有普通段落隔开
