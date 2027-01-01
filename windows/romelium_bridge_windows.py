#!/usr/bin/env python3
"""Romelium ESP32 HID Bridge - Windows host sender/app.

Windows PC --USB serial (UART side)--> ESP32-S3 --USB HID--> target computer

Safety: power the ESP32-S3 from ONE computer only. On the other side use
DATA + GND only (VBUS disconnected); never tie two computers' 5 V rails.
See ../SAFETY.md before connecting both computers.
"""
import sys
import threading
import time
import tkinter as tk
from tkinter import messagebox, ttk

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    serial = None
    list_ports = None

USAGE = {chr(c): 0x04 + c - ord('a') for c in range(ord('a'), ord('z') + 1)}
USAGE.update({str(d): 0x1E + d - 1 for d in range(1, 10)})
USAGE.update({
    '0': 0x27, ' ': 0x2C, '-': 0x2D, '=': 0x2E, '[': 0x2F, ']': 0x30,
    '\\': 0x31, ';': 0x33, "'": 0x34, '`': 0x35, ',': 0x36, '.': 0x37,
    '/': 0x38, '\n': 0x28, '\t': 0x2B,
    'ENTER': 0x28, 'ESC': 0x29, 'BACKSPACE': 0x2A, 'TAB': 0x2B,
    'SPACE': 0x2C, 'CAPSLOCK': 0x39,
    **{f'F{i}': 0x39 + i for i in range(1, 13)},
    'RIGHT': 0x4F, 'LEFT': 0x50, 'DOWN': 0x51, 'UP': 0x52,
    'HOME': 0x4A, 'END': 0x4D, 'PAGEUP': 0x4B, 'PAGEDOWN': 0x4E,
    'DELETE': 0x4C,
})
SHIFTED = {
    '!': '1', '@': '2', '#': '3', '$': '4', '%': '5', '^': '6', '&': '7',
    '*': '8', '(': '9', ')': '0', '_': '-', '+': '=', '{': '[', '}': ']',
    '|': '\\', ':': ';', '"': "'", '~': '`', '<': ',', '>': '.', '?': '/',
}
MOD = {'CTRL': 0x01, 'SHIFT': 0x02, 'ALT': 0x04, 'CMD': 0x08, 'GUI': 0x08,
       'WIN': 0x08, 'RCTRL': 0x10, 'RSHIFT': 0x20, 'RALT': 0x40,
       'RCMD': 0x80, 'RWIN': 0x80}
BUTTON = {'left': 0x01, 'right': 0x02, 'middle': 0x04}


def clamp_report(value):
    return max(-127, min(127, int(value)))


def key_line(modifier=0, usages=()):
    parts = ' '.join(f'{u:02X}' for u in list(usages)[:6])
    return f'K {modifier:02X} {parts}'.strip()


def parse_combo(combo):
    modifier, usage = 0, None
    for raw in combo.upper().split('+'):
        part = raw.strip()
        if part in MOD:
            modifier |= MOD[part]
        elif part in USAGE or part.lower() in USAGE:
            usage = USAGE.get(part, USAGE.get(part.lower()))
        else:
            raise ValueError(f'Unknown key: {part}')
    if usage is None:
        raise ValueError('A combo needs a non-modifier key.')
    return modifier, usage


class Bridge:
    def __init__(self, port):
        if serial is None:
            raise RuntimeError('pyserial is missing. Run: py -m pip install pyserial')
        self.ser = serial.Serial(port, 115200, timeout=1, write_timeout=1)
        self.lock = threading.Lock()
        time.sleep(0.2)
        self.ser.reset_input_buffer()

    def close(self):
        try:
            self.send('R')
        except Exception:
            pass
        self.ser.close()

    def send(self, line):
        with self.lock:
            self.ser.write((line + '\n').encode('ascii'))
            reply = self.ser.readline().decode(errors='replace').strip()
        if reply.startswith('ERR'):
            raise RuntimeError(f'{line} -> {reply}')
        return reply

    def ping(self):
        return self.send('PING') == 'PONG'

    def mounted(self):
        return self.send('S')

    def tap(self, modifier, usage):
        self.send(key_line(modifier, [usage]))
        time.sleep(0.03)
        self.send(key_line())

    def type_text(self, text):
        for ch in text:
            if ch.isupper():
                self.tap(MOD['SHIFT'], USAGE[ch.lower()])
            elif ch in SHIFTED:
                self.tap(MOD['SHIFT'], USAGE[SHIFTED[ch]])
            elif ch in USAGE:
                self.tap(0, USAGE[ch])
            else:
                raise ValueError(f'No US-layout HID mapping for {ch!r}')
            time.sleep(0.01)

    def key_combo(self, combo):
        self.tap(*parse_combo(combo))

    def move(self, dx, dy):
        dx, dy = int(dx), int(dy)
        while dx or dy:
            step_x, step_y = clamp_report(dx), clamp_report(dy)
            self.send(f'M {step_x} {step_y} 00 0 0')
            dx -= step_x
            dy -= step_y

    def click(self, button='left'):
        self.send(f'B {BUTTON[button]:02X}')
        time.sleep(0.05)
        self.send('B 00')

    def scroll(self, wheel, pan=0):
        self.send(f'W {clamp_report(wheel)} {clamp_report(pan)}')

    def release_all(self):
        return self.send('R')


class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title('Romelium ESP32 HID Bridge - Windows Sender')
        self.geometry('760x620')
        self.minsize(680, 560)
        self.bridge = None
        self.last_pad = None
        self._build()
        self.refresh_ports()
        self.protocol('WM_DELETE_WINDOW', self.on_close)

    def _build(self):
        pad = {'padx': 10, 'pady': 6}
        warning = tk.Label(
            self,
            text=('SAFETY: Power the ESP32-S3 from ONE computer only. '
                  'The other side must be DATA + GND only - no 5 V / VBUS.'),
            fg='#8a1c00', wraplength=720, justify='left', font=('Segoe UI', 10, 'bold'))
        warning.pack(fill='x', **pad)

        row = ttk.Frame(self); row.pack(fill='x', **pad)
        ttk.Label(row, text='ESP32 UART COM port:').pack(side='left')
        self.port = ttk.Combobox(row, width=42, state='readonly')
        self.port.pack(side='left', padx=8)
        ttk.Button(row, text='Refresh', command=self.refresh_ports).pack(side='left')
        self.connect_button = ttk.Button(row, text='Connect', command=self.toggle_connect)
        self.connect_button.pack(side='left', padx=8)

        self.status = tk.StringVar(value='Disconnected. Select the UART-side COM port.')
        ttk.Label(self, textvariable=self.status, wraplength=720).pack(fill='x', **pad)

        ttk.Label(self, text='Text to type on target (US keyboard layout):').pack(anchor='w', **pad)
        self.text = tk.Text(self, height=5, wrap='word')
        self.text.pack(fill='x', padx=10)
        row = ttk.Frame(self); row.pack(fill='x', **pad)
        ttk.Button(row, text='Type text', command=self.type_text).pack(side='left')
        ttk.Label(row, text='Key combo:').pack(side='left', padx=(18, 6))
        self.combo = ttk.Entry(row, width=24)
        self.combo.insert(0, 'CMD+SPACE')
        self.combo.pack(side='left')
        ttk.Button(row, text='Send combo', command=self.send_combo).pack(side='left', padx=8)
        ttk.Button(row, text='Release all', command=self.release_all).pack(side='left')

        ttk.Label(self, text='Mouse pad: move inside to move target mouse; click buttons below.').pack(anchor='w', **pad)
        self.pad = tk.Canvas(self, height=190, bg='#101820', highlightthickness=1)
        self.pad.pack(fill='both', expand=True, padx=10)
        self.pad.create_text(12, 12, anchor='nw', fill='white',
                             text='Move pointer here while connected')
        self.pad.bind('<Motion>', self.pad_motion)
        self.pad.bind('<Leave>', lambda _e: setattr(self, 'last_pad', None))
        self.pad.bind('<MouseWheel>', self.pad_wheel)

        row = ttk.Frame(self); row.pack(fill='x', **pad)
        for name in ('left', 'middle', 'right'):
            ttk.Button(row, text=f'{name.title()} click',
                       command=lambda n=name: self.run(lambda: self.bridge.click(n))).pack(side='left', padx=4)
        ttk.Button(row, text='Scroll up', command=lambda: self.run(lambda: self.bridge.scroll(5))).pack(side='left', padx=12)
        ttk.Button(row, text='Scroll down', command=lambda: self.run(lambda: self.bridge.scroll(-5))).pack(side='left')
        ttk.Button(row, text='Check target (S)', command=self.check_target).pack(side='right')

    def refresh_ports(self):
        values = []
        if list_ports:
            for p in list_ports.comports():
                label = f'{p.device} - {p.description}'
                values.append(label)
        self.port['values'] = values
        if values and not self.port.get():
            self.port.current(0)
        if serial is None:
            self.status.set('pyserial missing. Install it with: py -m pip install pyserial')

    def selected_port(self):
        return self.port.get().split(' - ')[0].strip()

    def toggle_connect(self):
        if self.bridge:
            self.bridge.close(); self.bridge = None
            self.connect_button.config(text='Connect')
            self.status.set('Disconnected; release-all sent.')
            return
        if not self.selected_port():
            messagebox.showwarning('No COM port', 'Connect the ESP32 UART side and refresh ports.')
            return
        try:
            self.bridge = Bridge(self.selected_port())
            if not self.bridge.ping():
                raise RuntimeError('Bridge did not answer PING.')
            self.connect_button.config(text='Disconnect')
            self.status.set(f'Connected to {self.selected_port()}; PING -> PONG. '
                            'Use Check target to confirm HID enumeration.')
        except Exception as exc:
            self.bridge = None
            messagebox.showerror('Connection failed', str(exc))

    def require_bridge(self):
        if not self.bridge:
            messagebox.showwarning('Not connected', 'Connect to the ESP32 UART COM port first.')
            return False
        return True

    def run(self, action):
        if not self.require_bridge():
            return
        try:
            action()
        except Exception as exc:
            self.status.set(str(exc))

    def type_text(self):
        text = self.text.get('1.0', 'end-1c')
        self.run(lambda: self.bridge.type_text(text))

    def send_combo(self):
        combo = self.combo.get()
        self.run(lambda: self.bridge.key_combo(combo))

    def release_all(self):
        self.run(lambda: self.bridge.release_all())

    def check_target(self):
        if not self.require_bridge():
            return
        try:
            reply = self.bridge.mounted()
            meaning = ('Target has enumerated the HID keyboard/mouse.'
                       if reply == 'MOUNTED 1' else
                       'Target has not enumerated the HID yet. Check native USB cable/port and dual-5V safety.')
            self.status.set(f'{reply}: {meaning}')
        except Exception as exc:
            self.status.set(f'Check failed ({exc}). Older firmware may need reflashing for S/MOUNTED.')

    def pad_motion(self, event):
        if not self.bridge:
            return
        if self.last_pad is not None:
            dx, dy = event.x - self.last_pad[0], event.y - self.last_pad[1]
            if dx or dy:
                try:
                    self.bridge.move(dx, dy)
                except Exception as exc:
                    self.status.set(str(exc))
        self.last_pad = (event.x, event.y)

    def pad_wheel(self, event):
        if self.bridge:
            self.run(lambda: self.bridge.scroll(5 if event.delta > 0 else -5))

    def on_close(self):
        if self.bridge:
            self.bridge.close()
        self.destroy()


def cli(argv):
    if len(argv) < 3:
        print(__doc__)
        print('GUI: py romelium_bridge_windows.py')
        print('CLI: py romelium_bridge_windows.py COM3 ping|type "Hello"|key CMD+SPACE|move 200 -50|click left|scroll -5|release')
        return 2
    bridge = Bridge(argv[1])
    try:
        if not bridge.ping():
            raise RuntimeError('Bridge did not answer PING.')
        cmd, args = argv[2].lower(), argv[3:]
        if cmd == 'ping':
            print('PONG')
        elif cmd == 'mounted':
            print(bridge.mounted())
        elif cmd == 'type':
            bridge.type_text(' '.join(args))
        elif cmd == 'key':
            bridge.key_combo(args[0])
        elif cmd == 'move':
            bridge.move(int(args[0]), int(args[1]))
        elif cmd == 'click':
            bridge.click(args[0].lower() if args else 'left')
        elif cmd == 'scroll':
            bridge.scroll(int(args[0]))
        elif cmd == 'release':
            bridge.release_all()
        else:
            raise ValueError(f'Unknown command: {cmd}')
        if cmd not in ('ping', 'mounted'):
            print('OK')
        return 0
    finally:
        bridge.close()


if __name__ == '__main__':
    raise SystemExit(cli(sys.argv) if len(sys.argv) > 1 else App().mainloop())
