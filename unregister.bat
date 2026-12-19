@echo off
setlocal enabledelayedexpansion
reg delete "HKCU\Software\Classes\Quiddre.QrofDoc" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.QrefSheet" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.QrslDeck" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.qrof" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.qref" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.qrsl" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.Markdown" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.CsvSheet" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.TsvSheet" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.md" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.markdown" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.csv" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.tsv" /f >nul 2>&1

rem 0.9.8: put .docx / .xlsx / .pptx back to their previous owner
call :restore ".docx" "Quiddre.Officer.Docx"
call :restore ".xlsx" "Quiddre.Officer.Xlsx"
call :restore ".pptx" "Quiddre.Officer.Pptx"

echo [ok] .qrof / .qref / .qrsl / .md / .csv / .tsv associations removed.
echo      .docx / .xlsx / .pptx default programs and icons restored.
ie4uinit.exe -show >nul 2>&1
pause
exit /b 0

:restore
set "EXT=%~1"
set "PROG=%~2"
set "NAME=%~1"
set "NAME=!NAME:.=!"
set "CUR="
for /f "tokens=2,*" %%a in ('reg query "HKCU\Software\Classes\%EXT%" /ve 2^>nul ^| findstr /i "REG_SZ"') do set "CUR=%%b"
if /i not "!CUR!"=="%PROG%" goto restore_clean
set "ORIG="
for /f "tokens=2,*" %%a in ('reg query "HKCU\Software\Quiddre\Officer\Backup\!NAME!.prog" /ve 2^>nul ^| findstr /i "REG_SZ"') do set "ORIG=%%b"
if defined ORIG (
  reg add "HKCU\Software\Classes\%EXT%" /ve /d "!ORIG!" /f >nul
) else (
  reg delete "HKCU\Software\Classes\%EXT%" /f >nul 2>&1
)
:restore_clean
reg delete "HKCU\Software\Classes\%PROG%" /f >nul 2>&1
reg delete "HKCU\Software\Quiddre\Officer\Backup\!NAME!.prog" /f >nul 2>&1
reg delete "HKCU\Software\Quiddre\Officer\Backup\!NAME!.cmd" /f >nul 2>&1
exit /b 0
