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

echo [ok] .qrof / .qref / .qrsl are now linked to Quiddre Officer
echo      icons: QuiddreOfficer.exe icon resources #2 / #3 / #4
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
