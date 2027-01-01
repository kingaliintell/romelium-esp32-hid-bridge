# Romelium ESP32-S3 HID Bridge

Turn an ESP32-S3 into a USB keyboard + mouse for a target computer, controlled
by simple serial commands from another computer.

```text
Host computer --USB serial / UART--> ESP32-S3 --native USB HID--> Target
```

The target sees only a standard keyboard and mouse. No target driver,
storage, network, or serial device is presented.

> **Safety first:** read [SAFETY.md](SAFETY.md). Power the board from one
> computer only; the other connection must be **DATA + GND only**, with
> 5 V/VBUS disconnected. Never tie two computers' 5 V rails together.

## What is included

- `arduino/RomeliumHidBridge/` — Arduino IDE sketch (recommended).
- `firmware/` — ESP-IDF + TinyUSB alternative, same protocol.
- `windows/` — Windows host sender/app tailored to this bridge.
- `sender/` — small cross-platform Python sender example.
- `PROTOCOL.txt` — serial command protocol.
- `LICENSE` — MIT licence for the original Romelium code.
- `THIRD-PARTY-LICENCES.txt` — licences for libraries used but not copied.

## Hardware

Use an ESP32-S3 board with native USB. A two-port development board is
easier: its `UART` port receives host commands and its native `USB` port
plugs into the target. Plain ESP32 chips without native USB device support
cannot act as this HID device.

## Install firmware with Arduino IDE

1. Install **esp32 by Espressif Systems 3.x** in Boards Manager.
2. Connect only the board's UART side to the flashing computer.
3. Open `arduino/RomeliumHidBridge/RomeliumHidBridge.ino`.
4. Select your ESP32-S3 board and set:
   - USB Mode: **USB-OTG (TinyUSB)**
   - USB CDC On Boot: **Disabled**
   - Upload Mode: **UART0 / Hardware CDC**
5. Upload, then test the UART serial port at 115200 baud: send `PING`,
   expect `PONG`.
6. **Connect the target first.** With the host side still disconnected,
   plug only the board's native `USB` side into the target computer and
   wait until the target detects it as a keyboard and mouse (green breathing
   status light where supported).
7. **Then connect the host.** Connect the host serial/UART side using
   **DATA + GND only**, with 5 V/VBUS disconnected as described in
   `SAFETY.md`. Never connect both computers' 5 V rails together.

Status light, where the board has a supported onboard NeoPixel: green
breathing means the target enumerated the HID; amber/orange means waiting;
red blink means an error or target not ready.

## Windows host app

Requirements: Windows, Python 3, and pyserial.

```powershell
py -m pip install pyserial
py .\windows\romelium_bridge_windows.py
```

The app selects the UART COM port, checks `PING`, can check target
enumeration with `S`, types text, sends key combinations, provides a mouse
pad/click/scroll controls, and always offers **Release all**.

Command-line examples:

```powershell
py .\windows\romelium_bridge_windows.py COM3 ping
py .\windows\romelium_bridge_windows.py COM3 type "Hello"
py .\windows\romelium_bridge_windows.py COM3 key CMD+SPACE
py .\windows\romelium_bridge_windows.py COM3 move 200 -50
py .\windows\romelium_bridge_windows.py COM3 click left
py .\windows\romelium_bridge_windows.py COM3 release
```

To build a standalone Windows executable on Windows:

```powershell
.\windows\build-windows-exe.ps1
```

That script installs PyInstaller/pyserial into the current Python
environment and writes `windows\dist\RomeliumBridgeWindows.exe`. The
preview package does not claim a prebuilt executable has been tested.

## Protocol

See [PROTOCOL.txt](PROTOCOL.txt). Commands include `PING`, `S`, keyboard
state `K`, mouse movement `M`, buttons `B`, scroll `W`, and release-all `R`.

## USB identifiers

Development builds may use Espressif/default identifiers. Before
distributing hardware as a product, obtain and use identifiers you are
entitled to use; do not impersonate another vendor.

## Licence

Original Romelium code is MIT licensed; see [LICENSE](LICENSE). Third-party
libraries remain under their own licences; see
[THIRD-PARTY-LICENCES.txt](THIRD-PARTY-LICENCES.txt).
