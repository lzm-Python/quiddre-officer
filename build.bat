@echo off
setlocal enabledelayedexpansion

REM 自动定位 gcc：先查 PATH，再查项目自带工具链，最后查 WinGet 安装目录
set "GCC="
for /f "delims=" %%p in ('where gcc 2^>nul') do if not defined GCC set "GCC=%%p"
if not defined GCC if exist "%~dp0toolchain\mingw64\bin\gcc.exe" set "GCC=%~dp0toolchain\mingw64\bin\gcc.exe"
if not defined GCC if exist "%~dp0..\toolchain\mingw64\bin\gcc.exe" set "GCC=%~dp0..\toolchain\mingw64\bin\gcc.exe"
if not defined GCC (
  for /d %%d in ("%LOCALAPPDATA%\Microsoft\WinGet\Packages\BrechtSanders.WinLibs*") do (
    for /f "delims=" %%g in ('dir /b /s "%%d\gcc.exe" 2^>nul') do if not defined GCC set "GCC=%%g"
  )
)
if not defined GCC (
  echo [x] 未找到 gcc，请先安装 MinGW-w64
  exit /b 1
)

for %%i in ("%GCC%") do set "BIN=%%~dpi"
set "PATH=%BIN%;%PATH%"
echo [i] 编译器: %GCC%

if not exist build mkdir build

set "RES="
if exist "%~dp0build\icon.ico" (
  windres src\app.rc -O coff -o build\app.res
  if errorlevel 1 (
    echo [x] 资源编译失败
    exit /b 1
  )
  set "RES=build\app.res"
) else (
  echo [!] 未找到 build\icon.ico，本次不带图标资源
)

gcc -O2 -municode -mwindows -Wall -Wextra -DUNICODE -D_UNICODE ^
    src\main.c %RES% ^
    -o QuiddreOfficer.exe ^
    -lgdi32 -luser32 -lcomdlg32 -lshell32
if errorlevel 1 (
  echo [x] 链接失败
  exit /b 1
)

echo [ok] 已生成 QuiddreOfficer.exe
for %%f in (QuiddreOfficer.exe) do echo     体积: %%~zf 字节
