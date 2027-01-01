#!/usr/bin/env python3
"""Romelium side of the ESP32-S3 HID bridge.

Romelium PC --USB serial--> ESP32-S3 --USB HID keyboard+mouse--> Mac

Usage:
    python3 romelium_sender.py /dev/ttyUSB0 type "Hello Mac"
    python3 romelium_sender.py /dev/ttyUSB0 key ENTER
    python3 romelium_sender.py /dev/ttyUSB0 key CMD+SPACE
    python3 romelium_sender.py /dev/ttyUSB0 move 200 -50
    python3 romelium_sender.py /dev/ttyUSB0 click left
    python3 romelium_sender.py /dev/ttyUSB0 scroll -5

Needs pyserial on the Romelium side only:  pip install pyserial
(Or skip Python entirely: echo "PING" > /dev/ttyUSB0 -- see PROTOCOL.txt)
"""
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("pyserial missing: pip install pyserial")

# USB HID keyboard usage IDs (page 0x07), US layout for typing.
USAGE = {chr(c): 0x04 + c - ord('a') for c in range(ord('a'), ord('z') + 1)}
USAGE.update({str(d): 0x1E + d - 1 for d in range(1, 10)})
USAGE.update({
    '0': 0x27, ' ': 0x2C, '-': 0x2D, '=': 0x2E, '[': 0x2F, ']': 0x30,
    '\\': 0x31, ';': 0x33, "'": 0x34, '`': 0x35, ',': 0x36, '.': 0x37,
    '/': 0x38, '\n': 0x28, '\t': 0x2B,
    'ENTER': 0x28, 'ESC': 0x29, 'BACKSPACE': 0x2A, 'TAB': 0x2B,
    'SPACE': 0x2C, 'CAPSLOCK': 0x39,
    'F1': 0x3A, 'F2': 0x3B, 'F3': 0x3C, 'F4': 0x3D, 'F5': 0x3E, 'F6': 0x3F,
    'F7': 0x40, 'F8': 0x41, 'F9': 0x42, 'F10': 0x43, 'F11': 0x44, 'F12': 0x45,
    'RIGHT': 0x4F, 'LEFT': 0x50, 'DOWN': 0x51, 'UP': 0x52,
    'HOME': 0x4A, 'END': 0x4D, 'PAGEUP': 0x4B, 'PAGEDOWN': 0x4E,
    'DELETE': 0x4C,
})
SHIFTED = {  # char -> unshifted char, needs Shift
    '!': '1', '@': '2', '#': '3', '$': '4', '%': '5', '^': '6', '&': '7',
    '*': '8', '(': '9', ')': '0', '_': '-', '+': '=', '{': '[', '}': ']',
    '|': '\\', ':': ';', '"': "'", '~': '`', '<': ',', '>': '.', '?': '/',
}
MOD = {'CTRL': 0x01, 'SHIFT': 0x02, 'ALT': 0x04, 'CMD': 0x08, 'GUI': 0x08,
       'RCTRL': 0x10, 'RSHIFT': 0x20, 'RALT': 0x40, 'RCMD': 0x80}
BUTTON = {'left': 0x01, 'right': 0x02, 'middle': 0x04}


class Bridge:
    def __init__(self, port):
        self.ser = serial.Serial(port, 115200, timeout=1)
        time.sleep(0.2)
        self.ser.reset_input_buffer()

    def send(self, line):
        self.ser.write((line + '\n').encode())
        reply = self.ser.readline().decode(errors='replace').strip()
        if reply.startswith('ERR'):
            raise RuntimeError(f'{line!r} -> {reply}')
        return reply

    def ping(self):
        return self.send('PING') == 'PONG'

    def key_state(self, modifier=0, usages=()):
        parts = ' '.join(f'{u:02X}' for u in list(usages)[:6])
        return self.send(f'K {modifier:02X} {parts}'.strip())

    def tap(self, modifier, usage):
        self.key_state(modifier, [usage])
        time.sleep(0.03)
        self.key_state(0, [])

    def type_text(self, text):
        for ch in text:
            if ch.isupper():
                self.tap(MOD['SHIFT'], USAGE[ch.lower()])
            elif ch in SHIFTED:
                self.tap(MOD['SHIFT'], USAGE[SHIFTED[ch]])
            elif ch in USAGE:
                self.tap(0, USAGE[ch])
            else:
                raise ValueError(f'no HID mapping for {ch!r}')
            time.sleep(0.01)

    def key_combo(self, combo):          # e.g. "CMD+SHIFT+4", "ENTER"
        modifier, usage = 0, None
        for part in combo.upper().split('+'):
            if part in MOD:
                modifier |= MOD[part]
            elif part in USAGE or part.lower() in USAGE:
                usage = USAGE.get(part, USAGE.get(part.lower()))
            else:
                raise ValueError(f'unknown key {part!r}')
        if usage is None:
            raise ValueError('combo needs a non-modifier key')
        self.tap(modifier, usage)

    def move(self, dx, dy):
        while dx or dy:                  # one report holds -127..127
            step_x = max(-127, min(127, dx))
            step_y = max(-127, min(127, dy))
            self.send(f'M {step_x} {step_y} 00 0 0')
            dx -= step_x
            dy -= step_y

    def click(self, button='left'):
        self.send(f'B {BUTTON[button]:02X}')
        time.sleep(0.05)
        self.send('B 00')

    def scroll(self, wheel, pan=0):
        self.send(f'W {wheel} {pan}')

    def release_all(self):
        self.send('R')


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    bridge = Bridge(argv[1])
    cmd, args = argv[2], argv[3:]
    if not bridge.ping():
        sys.exit('bridge did not answer PING')
    if cmd == 'type':
        bridge.type_text(' '.join(args))
    elif cmd == 'key':
        bridge.key_combo(args[0])
    elif cmd == 'move':
        bridge.move(int(args[0]), int(args[1]))
    elif cmd == 'click':
        bridge.click(args[0] if args else 'left')
    elif cmd == 'scroll':
        bridge.scroll(int(args[0]))
    elif cmd == 'release':
        bridge.release_all()
    else:
        sys.exit(f'unknown command {cmd!r}')
    print('OK')
    return 0


if __name__ == '__main__':
    raise SystemExit(main(sys.argv))
