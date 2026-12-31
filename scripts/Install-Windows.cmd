@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem For the v1.2.2 desktop.1 Windows archive. No elevated privileges required.
set "TOFU6_ARCHIVE=%~dp0TOFU6-Windows-x64.zip"
set "TOFU6_PIN=40be3693419bb231483db3c0142e9b6e4fdff9ce5cc8f34b83ef69a8e6ab33f5"
powershell.exe -NoProfile -NonInteractive -Command ^
  "$ErrorActionPreference='Stop';" ^
  "if (-not [Environment]::Is64BitOperatingSystem) {throw 'Windows x64 is required.'};" ^
  "$zip=$env:TOFU6_ARCHIVE;" ^
  "if (-not (Test-Path -LiteralPath $zip -PathType Leaf)) {throw 'Put TOFU6-Windows-x64.zip beside this installer.'};" ^
  "$folder=Join-Path $env:LOCALAPPDATA 'Programs\TOFU6-1.2.2-8804970';" ^
  "$menu=Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs';" ^
  "$link=Join-Path $menu 'TOFU6 1.2.2 - Offline.lnk';" ^
  "if ((Test-Path -LiteralPath $folder) -or (Test-Path -LiteralPath $link)) {throw 'Existing installation or shortcut preserved. Use it or move it first.'};" ^
  "Write-Host 'Verifying the Windows ZIP...';" ^
  "Add-Type -AssemblyName System.IO.Compression.FileSystem;" ^
  "$file=[IO.File]::OpenRead($zip);" ^
  "try {" ^
  "  $sha=[Security.Cryptography.SHA256]::Create();" ^
  "  try {$hex=[BitConverter]::ToString($sha.ComputeHash($file)).Replace('-','')} finally {$sha.Dispose()};" ^
  "  if ($hex -ne $env:TOFU6_PIN) {throw 'Unexpected ZIP checksum. Download the correct archive again.'};" ^
  "  $stage=Join-Path (Split-Path $folder) ([IO.Path]::GetRandomFileName());" ^
  "  [void](New-Item -Path $stage -ItemType Directory);" ^
  "  try {" ^
  "    Write-Host 'Extracting...';" ^
  "    $tar=Join-Path $env:SystemRoot 'System32\tar.exe';" ^
  "    if (Test-Path -LiteralPath $tar) {" ^
  "      & $tar -xf $zip -C $stage;" ^
  "      if ($LASTEXITCODE -ne 0) {throw 'Could not unpack the archive.'};" ^
  "    } else { [IO.Compression.ZipFile]::ExtractToDirectory($zip,$stage) };" ^
  "    $src=Join-Path $stage 'TOFU6-Windows';" ^
  "    if (-not (Test-Path -LiteralPath (Join-Path $src 'Start.cmd'))) {throw 'Missing launcher.'};" ^
  "    [IO.Directory]::Move($src,$folder);" ^
  "  } finally {Remove-Item -LiteralPath $stage -Recurse -Force};" ^
  "} finally {$file.Dispose()};" ^
  "Write-Host ('Installed in '+$folder);" ^
  "[void][IO.Directory]::CreateDirectory($menu);" ^
  "$shortcut=(New-Object -ComObject WScript.Shell).CreateShortcut($link);" ^
  "$shortcut.TargetPath=Join-Path $folder 'Start.cmd';" ^
  "$shortcut.WorkingDirectory=$folder;" ^
  "$shortcut.IconLocation=(Join-Path $folder '01_Windows\camera.exe')+',0';" ^
  "$shortcut.Save();" ^
  "Write-Host 'Ready. Start menu: TOFU6 1.2.2 - Offline. For monitoring, run Monitor.cmd in the installed folder.'"
set "rc=%errorlevel%"
if not defined CI pause
exit /b %rc%
