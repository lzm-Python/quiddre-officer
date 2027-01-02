# Linux 应用商店上架说明（4.7）

这台机器上没有 flatpak / snapcraft / appimagetool，apt 索引也空着（archive.ubuntu.com 回 503），
所以本地只能出 deb 和 tar.gz，商店包得在别处构建。这里把材料备齐，换台能装的机器直接跑。

## 一、已经做好的东西

| 文件 | 用途 |
| --- | --- |
| `packaging/linux/quiddre-officer.metainfo.xml` | AppStream 元信息（Flathub / GNOME 软件 / 深度商店都读它） |
| `packaging/linux/quiddre-officer.desktop.in` | desktop 入口，`@BIN@`/`@ICON@` 由打包脚本或 manifest 填 |
| `packaging/linux/flathub/io.github.lzm_python.QuiddreOfficer.yml` | Flathub 用的 flatpak-builder manifest |
| `packaging/linux/snap/snapcraft.yaml` | Snap Store 用的 snapcraft 配置（classic 授权） |
| `docs/shot-sheet.png`、`docs/shot-doc.png` | 商店要求的截图，metainfo 里已引用 |
| `packaging/linux/qrof.xml` | QROF/QREF/QRSL 的 MIME 类型 |

deb 的依赖也补全了：以前只写 6 个直接依赖，缺 `libxext6`/`libxrender1`/`libpng16-16`/`libharfbuzz0b`/`libfontconfig1`
这些间接依赖，在干净的 Debian 上装完会缺库起不来。现在 18 个全列上，字体走 `Recommends: fonts-noto-cjk, fonts-wqy-microhei`。

## 二、三条上架路，按好上到难上排

### 1. 深度商店 / 星火商店（收 deb，最快）

深度商店（store.deepin.com）和星火商店（spark-apps）都是人工收包，交 deb 加截图和一段介绍就行。
需要的材料：`quiddre-officer_4.7_amd64.deb`、两张截图、metainfo 里的那段中文介绍、MIT 许可证说明。
深度商店要求包能跑在 deepin 20/23 上，本包依赖的库它都有；星火商店额外要个图标（已有 256×256）。

### 2. Snap Store（要有 snapcraft 的机器 + 账号）

```bash
sudo apt install snapcraft        # 或 snap install snapcraft --classic
cd packaging/linux/snap && snapcraft
snapcraft upload --release=stable quiddre-officer_4.7_amd64.snap
```

classic 授权要人工审核，理由是办公软件得直接读写用户硬盘上的文档，沙箱里做不了。
审核期间可以先发 `--channel=edge`。

### 3. Flathub（最慢，但分发面最广）

```bash
sudo apt install flatpak flatpak-builder
flatpak remote-add --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install flathub org.gnome.Platform//46 org.gnome.Sdk//46
cd packaging/linux/flathub
flatpak-builder --force-clean --repo=repo build-dir io.github.lzm_python.QuiddreOfficer.yml
```

先本地跑通，再往 Flathub 提：

1. fork `flathub/flathub`，拉 `new-pr` 分支；
2. 建分支 `new-pr/io.github.lzm_python.QuiddreOfficer`，把这个 yml 放进去（文件名就是 app-id）；
3. manifest 里 `commit:` 要填 v4.7 的真实 commit hash（现在是占位符）；
4. 开 PR，等审稿。

审稿会问两件事，答案先想好：
- 为什么要 `--filesystem=home`：办公软件要开用户自己的文档，没有 portal 的批量文件选择。
  如果被打回，可以退一步改成 `--filesystem=xdg-documents`、`xdg-desktop`、`xdg-download` 三个。
- 图标是自己画的（`docs/qref-icon.png`），MIT，没有商标问题。

## 三、还缺的

- AppImage：要 `mksquashfs`（squashfs-tools），这台机器 apt 装不上，换机器再打；
- 本地校验 `appstreamcli validate` 和 `desktop-file-validate` 都跑不了，靠人工核对了字段，
  上架前在能装的机器上再跑一遍；
- 商店后台账号（深度、星火、Snap、Flathub）都在用户手里，提交这一步得本人操作。
