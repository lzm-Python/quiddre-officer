@echo off
setlocal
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
echo [ok] .qrof / .qref / .qrsl / .md / .csv / .tsv associations removed. Files keep existing, only the icons and double-click links are gone.
ie4uinit.exe -show >nul 2>&1
pause
