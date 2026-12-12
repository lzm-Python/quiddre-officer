@echo off
setlocal
reg delete "HKCU\Software\Classes\Quiddre.QrofDoc" /f >nul 2>&1
reg delete "HKCU\Software\Classes\.qrof" /f >nul 2>&1
echo [ok] .qrof association removed. Files keep existing, only the icon and double-click link are gone.
ie4uinit.exe -show >nul 2>&1
pause
