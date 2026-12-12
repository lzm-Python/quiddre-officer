@echo off
setlocal
set "EXE=%~dp0QuiddreOfficer.exe"
if not exist "%EXE%" (
  echo [x] QuiddreOfficer.exe not found next to this file.
  pause
  exit /b 1
)
reg add "HKCU\Software\Classes\.qrof" /ve /d "Quiddre.QrofDoc" /f >nul
reg add "HKCU\Software\Classes\Quiddre.QrofDoc" /ve /d "QROF Document" /f >nul
reg add "HKCU\Software\Classes\Quiddre.QrofDoc\DefaultIcon" /ve /d "\"%EXE%\",1" /f >nul
reg add "HKCU\Software\Classes\Quiddre.QrofDoc\shell\open\command" /ve /d "\"%EXE%\" \"%%1\"" /f >nul
if errorlevel 1 (
  echo [x] Registry write failed.
  pause
  exit /b 1
)
echo [ok] .qrof is now linked to Quiddre Officer
echo      icon: QuiddreOfficer.exe icon resource #2
ie4uinit.exe -show >nul 2>&1
pause
