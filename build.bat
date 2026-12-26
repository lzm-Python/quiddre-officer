@echo off
setlocal enabledelayedexpansion

rem locate gcc: PATH first, then bundled toolchain, then WinGet package dir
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
  echo [x] gcc not found. Install MinGW-w64 first.
  exit /b 1
)

for %%i in ("%GCC%") do set "BIN=%%~dpi"
set "PATH=%BIN%;%PATH%"
echo [i] compiler: %GCC%

cd /d "%~dp0"
if not exist build mkdir build

set "RES="
if exist "build\icon.ico" (
  windres --codepage=65001 src\app.rc -O coff -o build\app.res
  if errorlevel 1 (
    echo [x] windres failed
    exit /b 1
  )
) else (
  echo [!] build\icon.ico missing, building without icon resources
)

gcc -O2 -municode -mwindows -Wall -Wextra -DUNICODE -D_UNICODE src\main.c src\qdoc.c src\qref.c src\qcalc.c src\qsl.c src\layout.c src\docx.c src\oozip.c src\ooxml.c src\oodocx.c src\ooxlsx.c src\oopptx.c src\oofile.c src\more.c src\md.c src\csv.c src\rtf.c src\pdf.c src\html.c src\json.c src\txt.c src\pnm.c src\pngenc.c src\wpl.c src\odf.c src\epub.c src\more27.c src\uof.c src\wps.c src\ext22.c src\ofd.c src\legacy.c src\cfb.c src\doc.c src\xls.c src\ppt.c src\oldbin.c src\xlsb.c src\cfbw.c src\xlsw.c src\xlspg.c src\xlsbw.c src\docw.c src\pptw.c src\pptp.c src\qrdm.c build\app.res -o QuiddreOfficer.exe -lgdi32 -luser32 -lcomdlg32 -lshell32 -limm32 -lole32 -loleaut32 -luuid -lwindowscodecs -lmsimg32
if errorlevel 1 (
  echo [x] link failed
  exit /b 1
)

echo [ok] QuiddreOfficer.exe built
for %%f in (QuiddreOfficer.exe) do echo      size: %%~zf bytes


