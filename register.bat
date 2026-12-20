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

rem 0.9.8: Office 三件套换图标（#8 / #9 / #10），双击仍交给 Office / WPS
call :icon ".docx" 8 "Quiddre.Officer.Docx"
call :icon ".xlsx" 9 "Quiddre.Officer.Xlsx"
call :icon ".pptx" 10 "Quiddre.Officer.Pptx"

echo [ok] .qrof / .qref / .qrsl / .md / .csv / .tsv are now linked to Quiddre Officer
echo      icons: QuiddreOfficer.exe icon resources #5 (md) / #6 (csv) / #7 (tsv)
echo      .docx / .xlsx / .pptx icons set to #8 / #9 / #10, double-click still opens Office / WPS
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
