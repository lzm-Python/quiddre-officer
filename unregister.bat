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

rem 2.2: 新增格式
reg delete "HKCU\Software\Classes\Quiddre.OttDoc" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.OtsSheet" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.OtpDeck" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.TextDoc" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.XhtmlDoc" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.SlkSheet" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.DifSheet" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.DbfTable" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.Wk1Sheet" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.Wk3Sheet" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.L123Sheet" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.SxwDoc" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.SxcSheet" /f >nul 2>&1
reg delete "HKCU\Software\Classes\Quiddre.SxiDeck" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.ott" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.ots" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.otp" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.text" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.mdown" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.mkd" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.xhtml" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.slk" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.dif" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.dbf" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.wk1" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.wk3" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.123" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.sxw" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.sxc" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.sxi" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.dot" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.xlt" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.pot" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.eml" /f >nul 2>&1

rem 0.9.8: put .docx / .xlsx / .pptx back to their previous owner
call :restore ".docx" "Quiddre.Officer.Docx"
call :restore ".xlsx" "Quiddre.Officer.Xlsx"
call :restore ".pptx" "Quiddre.Officer.Pptx"
call :restore ".eml" "Quiddre.Officer.Eml"
call :restore ".dot" "Quiddre.Officer.Dot"
call :restore ".xlt" "Quiddre.Officer.Xlt"
call :restore ".pot" "Quiddre.Officer.Pot"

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
