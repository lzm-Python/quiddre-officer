# Quiddre Officer Windows packaging: portable zip + setup exe
# Usage: pwsh -File packaging\windows\pack.ps1 -Ver 0.9.0
param([string]$Ver = "0.9.0")

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $Root

$exe  = Join-Path $Root "QuiddreOfficer.exe"
$stub = Join-Path $Root "build\Setup-stub-v3.exe"
$dist = Join-Path $Root "dist\windows"
if (!(Test-Path $dist)) { New-Item -ItemType Directory -Path $dist | Out-Null }
if (!(Test-Path $exe))  { throw "main exe missing: $exe" }
if (!(Test-Path $stub)) { throw "setup stub missing: $stub" }

# ---------- installer: stub + payload + 16-byte trailer ----------
$setup = Join-Path $dist "QuiddreOfficer-$Ver-Setup.exe"
Copy-Item $stub $setup -Force

$payload = [IO.File]::ReadAllBytes($exe)
$fs = [IO.File]::Open($setup, [IO.FileMode]::Append)
$fs.Write($payload, 0, $payload.Length)
$tail = New-Object byte[] 16
[BitConverter]::GetBytes([uint64]$payload.Length).CopyTo($tail, 0)
[Text.Encoding]::ASCII.GetBytes("QOINST01").CopyTo($tail, 8)
$fs.Write($tail, 0, 16)
$fs.Close()

# ---------- portable: stage in build, ship only the zip ----------
# 每次用新目录：这个盘上有东西会短暂占住旧目录，删不掉就换名，别跟它死磕
$stage = Join-Path $Root ("build\portable-" + $Ver + "-" + (Get-Date -Format "HHmmss"))
New-Item -ItemType Directory -Path $stage | Out-Null

Copy-Item $exe (Join-Path $stage "QuiddreOfficer.exe") -Force
Copy-Item (Join-Path $Root "register.bat")   (Join-Path $stage "register.bat") -Force
Copy-Item (Join-Path $Root "unregister.bat") (Join-Path $stage "unregister.bat") -Force
Copy-Item (Join-Path $Root "packaging\windows\README-Windows.txt") (Join-Path $stage "README-Windows.txt") -Force
Copy-Item (Join-Path $Root "examples\sample9.qrof") (Join-Path $stage "sample9.qrof") -Force

$zip = Join-Path $dist "QuiddreOfficer-$Ver-windows-portable.zip"
$tmpZip = Join-Path $stage ("..\pkg-" + $Ver + "-" + (Get-Date -Format "HHmmss") + ".zip")
if (Test-Path $tmpZip) { Remove-Item $tmpZip -Force -Confirm:$false }
Compress-Archive -Path (Join-Path $stage "*") -DestinationPath $tmpZip -CompressionLevel Optimal
Copy-Item $tmpZip $zip -Force
Remove-Item $tmpZip -Force -Confirm:$false

"--- output ---"
Get-ChildItem $dist -File | ForEach-Object { "{0}  {1} bytes" -f $_.Name, $_.Length }


