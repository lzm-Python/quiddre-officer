#!/bin/sh
# 绿色版卸载：删掉 ~/.local 下装进去的东西
PREFIX="${PREFIX:-$HOME/.local}"
rm -f "$PREFIX/bin/quiddre-officer"
rm -rf "$PREFIX/share/quiddre-officer"
rm -f "$PREFIX/share/applications/quiddre-officer.desktop"
rm -f "$PREFIX/share/icons/hicolor/256x256/apps/quiddre-officer.png"
rm -f "$PREFIX/share/mime/packages/quiddre-officer.xml"
update-desktop-database "$PREFIX/share/applications" 2>/dev/null || true
update-mime-database "$PREFIX/share/mime" 2>/dev/null || true
echo "卸载完成"
