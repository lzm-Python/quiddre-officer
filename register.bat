@echo off
setlocal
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

echo [ok] .qrof / .qref / .qrsl / .md / .csv / .tsv are now linked to Quiddre Officer
echo      icons: QuiddreOfficer.exe icon resources #5 (md) / #6 (csv) / #7 (tsv)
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
