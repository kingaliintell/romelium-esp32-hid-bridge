$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
py -m pip install --upgrade pyserial pyinstaller
py -m PyInstaller --noconfirm --clean --onefile --windowed `
  --name RomeliumBridgeWindows `
  .\romelium_bridge_windows.py
Write-Host "Built: $PSScriptRoot\dist\RomeliumBridgeWindows.exe"
