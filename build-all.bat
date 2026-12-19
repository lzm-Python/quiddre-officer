@echo off
setlocal enabledelayedexpansion

rem locate gcc: PATH first, then bundled toolchain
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
  echo [x] gcc not found.
  exit /b 1
)
for %%i in ("%GCC%") do set "BIN=%%~dpi"
set "PATH=%BIN%;%PATH%"

cd /d "%~dp0"
if not exist build mkdir build

echo [i] building main app
call build.bat
if errorlevel 1 exit /b 1

set "RES="
if exist "build\icon.ico" (
  windres --codepage=65001 src\app.rc -O coff -o build\app.res
  set "RES=build\app.res"
)

echo [i] building installer (stub)
gcc -O2 -municode -mwindows -Wall -DUNICODE -D_UNICODE src\setup.c %RES% -o build\Setup-stub.exe -lshell32 -lole32 -lgdi32 -luser32 -lcomdlg32 -ladvapi32
if errorlevel 1 (
  echo [x] installer stub failed
  exit /b 1
)

echo [i] packaging 0.9.0 windows
powershell -NoProfile -ExecutionPolicy Bypass -File "packaging\windows\pack.ps1"
if errorlevel 1 (
  echo [x] packaging failed
  exit /b 1
)
echo [ok] done

