@echo off
setlocal enabledelayedexpansion
pushd "%~dp0"
set EXE=%CD%\QuiddreOfficer.exe
if not exist "%EXE%" (
  echo [x] QuiddreOfficer.exe not found next to this file.
  popd
  pause
  exit /b 1
)

rem icon resource ids: 2 = .qrof doc, 3 = .qref sheet, 4 = .qrsl slides
call :link ".qrof" "Quiddre.QrofDoc" "QROF Document" 2
if errorlevel 1 goto fail
call :link ".qref" "Quiddre.QrefSheet" "QREF Sheet" 3
if errorlevel 1 goto fail
call :link ".qrsl" "Quiddre.QrslDeck" "QRSL Slides" 4
if errorlevel 1 goto fail

rem 0.9.7: markdown / csv / tsv, each with its own icon (#5 / #6 / #7)
call :link ".md" "Quiddre.Markdown" "Markdown Document" 5
if errorlevel 1 goto fail
call :link ".markdown" "Quiddre.Markdown" "Markdown Document" 5
if errorlevel 1 goto fail
call :link ".csv" "Quiddre.CsvSheet" "CSV Table" 6
if errorlevel 1 goto fail
call :link ".tsv" "Quiddre.TsvSheet" "TSV Table" 7
if errorlevel 1 goto fail

rem 0.9.8 + 2.2.1: Office family #8 / #9 / #10, now default too
call :take ".docx" 8 "Quiddre.Officer.Docx" "Word Document"
call :take ".xlsx" 9 "Quiddre.Officer.Xlsx" "Excel Workbook"
call :take ".pptx" 10 "Quiddre.Officer.Pptx" "PowerPoint Presentation"

rem 2.2.1: dot / xlt / pot / eml / xhtml do take the default
call :take ".dot" 8 "Quiddre.Officer.Dot" "Word Template"
if errorlevel 1 goto fail
call :take ".xlt" 9 "Quiddre.Officer.Xlt" "Excel Template"
if errorlevel 1 goto fail
call :take ".pot" 10 "Quiddre.Officer.Pot" "PowerPoint Template"
if errorlevel 1 goto fail
call :take ".eml" 2 "Quiddre.Officer.Eml" "Email Message"
if errorlevel 1 goto fail
call :take ".xhtml" 2 "Quiddre.XhtmlDoc" "XHTML Document"
if errorlevel 1 goto fail
rem 2.3: QRDM 图表（自有格式，思维导图 / 流程图），抢默认
call :take ".qrdm" 11 "Quiddre.QrdmDiagram" "QRDM Diagram"
if errorlevel 1 goto fail

rem 2.2: ODF template suffixes
call :link ".ott" "Quiddre.OttDoc" "ODF Text Template" 2
if errorlevel 1 goto fail
call :link ".ots" "Quiddre.OtsSheet" "ODF Spreadsheet Template" 3
if errorlevel 1 goto fail
call :link ".otp" "Quiddre.OtpDeck" "ODF Presentation Template" 4
if errorlevel 1 goto fail
call :link ".text" "Quiddre.TextDoc" "Plain Text" 2
if errorlevel 1 goto fail
call :link ".mdown" "Quiddre.Markdown" "Markdown Document" 5
if errorlevel 1 goto fail
call :link ".mkd" "Quiddre.Markdown" "Markdown Document" 5
if errorlevel 1 goto fail

rem 2.2: spreadsheet interchange / dBASE / Lotus / StarOffice 1.x
call :link ".slk" "Quiddre.SlkSheet" "SYLK Spreadsheet" 3
if errorlevel 1 goto fail
call :link ".dif" "Quiddre.DifSheet" "DIF Spreadsheet" 3
if errorlevel 1 goto fail
call :link ".dbf" "Quiddre.DbfTable" "dBASE Table" 3
if errorlevel 1 goto fail
call :link ".wk1" "Quiddre.Wk1Sheet" "Lotus 1-2-3 Worksheet" 3
if errorlevel 1 goto fail
call :link ".wk3" "Quiddre.Wk3Sheet" "Lotus 1-2-3 Worksheet" 3
if errorlevel 1 goto fail
call :link ".123" "Quiddre.L123Sheet" "Lotus 1-2-3 Workbook" 3
if errorlevel 1 goto fail
call :link ".sxw" "Quiddre.SxwDoc" "StarOffice Writer" 2
if errorlevel 1 goto fail
call :link ".sxc" "Quiddre.SxcSheet" "StarOffice Calc" 3
if errorlevel 1 goto fail
call :link ".sxi" "Quiddre.SxiDeck" "StarOffice Impress" 4
if errorlevel 1 goto fail

echo [ok] Quiddre Officer now owns: .qrof .qref .qrsl .qrdm .md .markdown .csv .tsv
echo      .dot .xlt .pot .eml .xhtml .ott .ots .otp .text .mdown .mkd
echo      .slk .dif .dbf .wk1 .wk3 .123 .sxw .sxc .sxi
echo      .docx .xlsx .pptx
ie4uinit.exe -show >nul 2>&1
popd
pause
exit /b 0

:fail
echo [x] Registry write failed.
popd
pause
exit /b 1

:link
reg add "HKCU\Software\Classes\%~1" /ve /d "%~2" /f >nul
if errorlevel 1 exit /b 1
reg add "HKCU\Software\Classes\%~2" /ve /d "%~3" /f >nul
if errorlevel 1 exit /b 1
reg add "HKCU\Software\Classes\%~2\DefaultIcon" /ve /d "\"%EXE%\",-%~4" /f >nul
if errorlevel 1 exit /b 1
reg add "HKCU\Software\Classes\%~2\shell\open\command" /ve /d "\"%EXE%\" \"%%1\"" /f >nul
if errorlevel 1 exit /b 1
reg delete "HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\%~1\UserChoice" /f >nul 2>&1
exit /b 0

:take
set "EXT=%~1"
set "ID=%~2"
set "PROG=%~3"
set "DESC=%~4"
set "NAME=%EXT:.=%"
set "EXEP=%~dp0QuiddreOfficer.exe"
set "CUR="
for /f "tokens=2,*" %%a in ('reg query "HKCR\%EXT%" /ve 2^>nul ^| findstr /i "REG_SZ"') do set "CUR=%%b"
if not "%CUR%"=="" if /i not "%CUR%"=="%PROG%" reg add "HKCU\Software\Quiddre\Officer\Backup\%NAME%.prog" /ve /d "%CUR%" /f >nul
reg add "HKCU\Software\Classes\%PROG%" /ve /d "%DESC%" /f >nul
reg add "HKCU\Software\Classes\%PROG%\DefaultIcon" /ve /d "\"%EXEP%\",-%ID%" /f >nul
reg add "HKCU\Software\Classes\%PROG%\shell\open\command" /ve /d "\"%EXEP%\" \"%%1\"" /f >nul
reg add "HKCU\Software\Classes\%EXT%" /ve /d "%PROG%" /f >nul
if errorlevel 1 exit /b 1
reg delete "HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\%EXT%\UserChoice" /f >nul 2>&1
exit /b 0

:icon
set "EXT=%~1"
set "ID=%~2"
set "PROG=%~3"
set "NAME=%~1"
set "NAME=%NAME:.=%"
set "EXEP=%~dp0QuiddreOfficer.exe"
set "CUR="
for /f "tokens=2,*" %%a in ('reg query "HKCR\%EXT%" /ve 2^>nul ^| findstr /i "REG_SZ"') do set "CUR=%%b"
if "%CUR%"=="" goto icon_fresh
if /i "%CUR%"=="%PROG%" goto icon_icon
reg add "HKCU\Software\Quiddre\Officer\Backup\%NAME%.prog" /ve /d "%CUR%" /f >nul
reg add "HKCU\Software\Classes\%PROG%" /ve /d "Quiddre Officer File" /f >nul
reg copy "HKCR\%CUR%\shell\open\command" "HKCU\Software\Classes\%PROG%\shell\open\command" /f >nul 2>&1
if not errorlevel 1 goto icon_icon

:icon_fresh
reg add "HKCU\Software\Classes\%PROG%" /ve /d "Quiddre Officer File" /f >nul
reg add "HKCU\Software\Classes\%PROG%\shell\open\command" /ve /d "\"%EXEP%\" \"%%1\"" /f >nul

:icon_icon
reg add "HKCU\Software\Classes\%PROG%\DefaultIcon" /ve /d "\"%EXEP%\",-%ID%" /f >nul
reg add "HKCU\Software\Classes\%EXT%" /ve /d "%PROG%" /f >nul
if errorlevel 1 exit /b 1
exit /b 0