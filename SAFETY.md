# Safety — read before connecting two computers

## Dual-5V warning

Two computers have two separate 5 V USB power sources. **Never connect both
5 V / VBUS rails together.** Backfeed can power parts of a computer through
USB, prevent enumeration, damage hardware, or create a ground/power fault.

- **Connect the target first:** plug only the native USB/HID side into the
  target computer, with the host side disconnected, and wait until the
  target detects the board as a keyboard and mouse.
- **Then connect the host** serial/UART side using DATA + GND only.
- Power the ESP32-S3 from **one side only**, normally the target/HID side.
- On the host serial/UART side connect **DATA + GND only**; VBUS must be
  disconnected (data-only cable, VBUS wire cut, or the board's documented
  5 V jumper removed).
- Do not assume a development board diode-ORs its USB ports. Check its
  schematic.
- Flash with only the UART side connected to the flashing computer; unplug
  the target/HID side while flashing.
- A plain USB cable directly between two computers is not this bridge and
  must not be substituted for it.
- For full galvanic isolation, use a suitable digital isolator in UART
  TX/RX and do not join the grounds. Verify logic levels and isolation
  ratings for your hardware.
- If the status light stays amber/orange, the target has not enumerated the
  HID. Remove the second host connection and test the native USB side alone
  with a proven data cable before changing firmware.

This is a keyboard/mouse bridge only: no storage, network, or serial device
is presented to the target. Use it only on computers you own or are
 authorised to control.
