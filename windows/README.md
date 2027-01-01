# Windows host sender/app

This Windows app is tailored to the Romelium ESP32-S3 HID Bridge protocol.
It connects to the ESP32-S3 **UART-side COM port** and sends keyboard/mouse
commands; the ESP32-S3 native USB side presents HID to the target.

Read `../SAFETY.md` first: one 5 V power source only, DATA + GND on the
other side, never both VBUS rails.

## Run from source

```powershell
py -m pip install pyserial
py .\romelium_bridge_windows.py
```

## Build an .exe on Windows

```powershell
.\build-windows-exe.ps1
```

Output: `dist\RomeliumBridgeWindows.exe`.

The app includes COM-port selection, PING and MOUNTED checks, text typing
(US layout), key combinations, mouse pad, clicks, scrolling, and release-all.
