/*
 * Romelium ESP32-S3 HID bridge - Arduino IDE version
 * Romelium PC --USB serial (UART port)--> ESP32-S3 --native USB HID--> Mac
 *
 * Same protocol v1 as the ESP-IDF firmware (see ../../PROTOCOL.txt).
 * The Mac sees ONLY a keyboard + mouse. No storage, no network, no serial.
 *
 * ARDUINO IDE SETTINGS (Tools menu) - these matter, see README.txt:
 *   Board:            ESP32S3 Dev Module (or your exact ESP32-S3 board)
 *   USB Mode:         USB-OTG (TinyUSB)          <-- NOT Hardware CDC/JTAG
 *   USB CDC On Boot:  Disabled                   <-- Serial stays on UART
 *   Upload Mode:      UART0 / Hardware CDC       (flash via the UART port)
 *   Port:             the board's "UART" port, Mac side unplugged
 * Everything else: leave at the board defaults.
 *
 * Requires the "esp32 by Espressif Systems" core 3.x (Boards Manager).
 * USB / USBHIDKeyboard / USBHIDMouse come with the core, nothing extra
 * to install from Library Manager. The onboard NeoPixel hello/status
 * light also uses only the core (rgbLedWrite), no NeoPixel library.
 *
 * NEOPIXEL: GPIO48 on the common ESP32-S3-DevKitC-1 (v1.1). CHECK YOUR
 * BOARD: some S3 boards/clones put it on GPIO38 or another pin - look
 * at the silkscreen/schematic, and if the light stays dark change
 * NEOPIXEL_PIN below. If your board definition provides RGB_BUILTIN,
 * that pin is used instead automatically.
 * Halo effect, tied to the "Talk to Romelium" section: the light
 * breathes slowly like a halo when idle and flares brighter/faster
 * while Talk activity is being sent, keeping the status colours:
 *   boot          rainbow hello, breathing, about 3 seconds
 *   green breath  idle, Mac connected (enumerated)
 *   amber breath  idle, waiting for Mac
 *   blue halo     brighter/faster: typing / mouse activity to Mac
 *   red blink     error (bad command, or Mac not ready)
 *
 * Original Romelium code. MIT licence, see
 * ../../LICENSE and ../../THIRD-PARTY-LICENCES.txt. Uses arduino-esp32 core (LGPL-2.1+) with
 * TinyUSB (MIT) underneath; those libraries are not copied here.
 */

#include <math.h>  /* cosf, halo breathing */
#include "USB.h"
#include "USBHIDKeyboard.h"
#include "USBHIDMouse.h"

#if !defined(ARDUINO_USB_MODE) || ARDUINO_USB_MODE == 1
#error "Set Tools > USB Mode to 'USB-OTG (TinyUSB)' - Hardware CDC/JTAG cannot be a keyboard/mouse"
#endif
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
#error "Set Tools > USB CDC On Boot to 'Disabled' - Serial must stay on the UART (Romelium) side, and the Mac must see keyboard+mouse only"
#endif

USBHIDKeyboard Keyboard;
USBHIDMouse Mouse;

/* ------------------------------------------------------------------ */
/* State                                                              */
/* ------------------------------------------------------------------ */
static uint8_t mouseButtons = 0;  /* 01 left, 02 right, 04 middle,
                                     08 back, 10 forward */
static bool macWasMounted = false;
static bool macReady();  /* defined below */

/* ------------------------------------------------------------------ */
/* Onboard NeoPixel hello / status light (core rgbLedWrite, no lib)   */
/* ------------------------------------------------------------------ */
#ifdef RGB_BUILTIN
#define NEOPIXEL_PIN RGB_BUILTIN
#else
#define NEOPIXEL_PIN 48  /* DevKitC-1 v1.1; check your board, see top */
#endif

static uint32_t bootMs = 0;
static uint32_t activityUntilMs = 0;  /* blue typing/activity flash */
static uint32_t errorUntilMs = 0;     /* red error flash */

static void ledWrite(uint8_t r, uint8_t g, uint8_t b) {
  rgbLedWrite(NEOPIXEL_PIN, r, g, b);
}

/* Colour wheel 0-255 -> RGB at given brightness (hello rainbow). */
static void ledWheel(uint8_t pos, uint8_t bright,
                     uint8_t *r, uint8_t *g, uint8_t *b) {
  uint8_t p = 255 - pos;
  uint8_t rr, gg, bb;
  if (p < 85)       { rr = 255 - p * 3; gg = 0;           bb = p * 3; }
  else if (p < 170) { p -= 85;  rr = 0;           gg = p * 3; bb = 255 - p * 3; }
  else              { p -= 170; rr = p * 3;       gg = 255 - p * 3; bb = 0; }
  *r = (uint16_t)rr * bright / 255;
  *g = (uint16_t)gg * bright / 255;
  *b = (uint16_t)bb * bright / 255;
}

/* Halo breathing: smooth sine swell lo..hi..lo over one period,
   like the Talk to Romelium halo - slow and soft at idle, the
   caller uses a shorter period + higher hi while active. */
static uint8_t ledBreath(uint32_t now, uint32_t periodMs,
                         uint8_t lo, uint8_t hi) {
  float phase = (float)(now % periodMs) / (float)periodMs;
  float swell = 0.5f - 0.5f * cosf(phase * 6.2831853f);  /* 0..1..0 */
  return lo + (uint8_t)((float)(hi - lo) * swell + 0.5f);
}

/* Non-blocking: called every loop(), updates at most every 20 ms,
   never delays serial commands or USB. Priority:
   red error > blue activity > rainbow hello > green/amber status. */
static void ledUpdate() {
  static uint32_t lastMs = 0;
  uint32_t now = millis();
  if (now - lastMs < 20) return;
  lastMs = now;

  if ((int32_t)(now - errorUntilMs) < 0) {
    /* red, blinking fast so it reads as an error, not a state */
    ledWrite(((now / 120) % 2) ? 90 : 10, 0, 0);
    return;
  }
  if ((int32_t)(now - activityUntilMs) < 0) {
    /* Active halo: same blue status colour, but breathing faster
       and much brighter while Talk activity goes to the Mac. */
    uint8_t v = ledBreath(now, 700, 70, 160);
    ledWrite(0, v / 3, v);
    return;
  }
  uint32_t sinceBoot = now - bootMs;
  if (sinceBoot < 3000) {
    /* Hello: rainbow sweeping while the halo brightness breathes. */
    uint8_t r, g, b;
    ledWheel((uint8_t)(sinceBoot / 12), ledBreath(now, 1200, 18, 80),
             &r, &g, &b);
    ledWrite(r, g, b);
    return;
  }
  if (macReady()) {
    /* Idle halo: slow, soft green breathing, Mac connected. */
    ledWrite(0, ledBreath(now, 3600, 6, 45), 0);
  } else {
    /* Idle halo: slow, dim amber breathing, waiting for Mac. */
    uint8_t v = ledBreath(now, 3600, 3, 25);
    ledWrite(v, v / 3, 0);
  }
}

/* Each command re-arms the active halo, so continuous typing/mouse
   keeps it bright; it settles back to idle breathing ~0.9s after
   the last command. */
static void ledActivity() { activityUntilMs = millis() + 900; }
static void ledError()    { errorUntilMs = millis() + 700; }

/* (bool)USB is true once the Mac has enumerated/configured the device. */
static bool macReady() { return (bool)USB; }

static void sendKeyboardState(uint8_t modifier, const uint8_t keys[6]) {
  /* sendReport sends the exact boot-keyboard state in one report:
     modifier byte + up to 6 HID usage IDs. This is the same report the
     ESP-IDF version sends, so K is a state command, not press/release
     events, and a modifier-only state (e.g. K 08) works too. */
  KeyReport report;
  report.modifiers = modifier;
  report.reserved = 0;
  memcpy(report.keys, keys, 6);
  Keyboard.sendReport(&report);
}

static void setMouseButtons(uint8_t buttons) {
  buttons &= 0x1F;
  uint8_t pressed = buttons & ~mouseButtons;
  uint8_t released = mouseButtons & ~buttons;
  if (pressed) Mouse.press(pressed);
  if (released) Mouse.release(released);
  mouseButtons = buttons;
}

static void releaseAll() {
  static const uint8_t noKeys[6] = {0, 0, 0, 0, 0, 0};
  sendKeyboardState(0, noKeys);
  if (mouseButtons) Mouse.release(mouseButtons);
  mouseButtons = 0;
}

/* ------------------------------------------------------------------ */
/* Serial protocol from Romelium (UART0, 115200 8N1, ASCII lines)     */
/*   PING                       -> PONG                               */
/*   K <mod> [usage ...]        keyboard state, hex, max 6 usages    */
/*   M <dx> <dy> <btn> <wh> <pan>  mouse move, decimal, -127..127    */
/*   B <btn>                    mouse buttons only, hex              */
/*   W <wheel> <pan>            scroll only, decimal                 */
/*   R                          release everything                   */
/* Replies: OK / ERR <why> / PONG / LED <hex> (unsolicited)           */
/* ------------------------------------------------------------------ */
static int clamp127(long v) {
  if (v > 127) return 127;
  if (v < -127) return -127;
  return (int)v;
}

/* Parse one hex byte token; false if not exactly a hex value 00-FF. */
static bool parseHexByte(const char *tok, uint8_t *out) {
  if (!tok || !*tok) return false;
  char *end = nullptr;
  long v = strtol(tok, &end, 16);
  if (*end != '\0' || v < 0 || v > 0xFF) return false;
  *out = (uint8_t)v;
  return true;
}

static void handleLine(char *line) {
  /* strip CR/LF and trailing spaces */
  size_t len = strlen(line);
  while (len && (line[len - 1] == '\r' || line[len - 1] == '\n' ||
                 line[len - 1] == ' ' || line[len - 1] == '\t')) {
    line[--len] = '\0';
  }
  if (len == 0) return;

  if (strcmp(line, "PING") == 0) { Serial.println("PONG"); return; }
  if (strcmp(line, "S") == 0) { Serial.printf("MOUNTED %d\n", macReady() ? 1 : 0); return; }
  if (strcmp(line, "R") == 0)    { releaseAll(); ledActivity(); Serial.println("OK"); return; }

  if (line[0] == 'K' && line[1] == ' ') {
    uint8_t keys[6] = {0, 0, 0, 0, 0, 0};
    char *save = nullptr;
    char *tok = strtok_r(line + 2, " ", &save);
    uint8_t modifier;
    if (!parseHexByte(tok, &modifier)) {
      ledError(); Serial.println("ERR K needs modifier");
      return;
    }
    int i = 0;
    while ((tok = strtok_r(nullptr, " ", &save)) != nullptr) {
      if (i >= 6) { ledError(); Serial.println("ERR K max 6 keys"); return; }
      if (!parseHexByte(tok, &keys[i])) {
        ledError(); Serial.println("ERR K bad usage");
        return;
      }
      i++;
    }
    if (!macReady()) { ledError(); Serial.println("ERR mac not ready"); return; }
    sendKeyboardState(modifier, keys);
    ledActivity(); Serial.println("OK");
    return;
  }

  if (line[0] == 'M' && line[1] == ' ') {
    long dx, dy, wh, pan;
    unsigned btn;
    if (sscanf(line + 2, "%ld %ld %x %ld %ld",
               &dx, &dy, &btn, &wh, &pan) != 5) {
      ledError(); Serial.println("ERR M dx dy btn wheel pan");
      return;
    }
    if (!macReady()) { ledError(); Serial.println("ERR mac not ready"); return; }
    setMouseButtons((uint8_t)btn);
    Mouse.move((int8_t)clamp127(dx), (int8_t)clamp127(dy),
               (int8_t)clamp127(wh), (int8_t)clamp127(pan));
    ledActivity(); Serial.println("OK");
    return;
  }

  if (line[0] == 'B' && line[1] == ' ') {
    uint8_t btn;
    if (!parseHexByte(line + 2, &btn)) {
      ledError(); Serial.println("ERR B btn");
      return;
    }
    if (!macReady()) { ledError(); Serial.println("ERR mac not ready"); return; }
    setMouseButtons(btn);
    ledActivity(); Serial.println("OK");
    return;
  }

  if (line[0] == 'W' && line[1] == ' ') {
    long wh, pan;
    if (sscanf(line + 2, "%ld %ld", &wh, &pan) != 2) {
      ledError(); Serial.println("ERR W wheel pan");
      return;
    }
    if (!macReady()) { ledError(); Serial.println("ERR mac not ready"); return; }
    Mouse.move(0, 0, (int8_t)clamp127(wh), (int8_t)clamp127(pan));
    ledActivity(); Serial.println("OK");
    return;
  }

  ledError(); Serial.println("ERR unknown command");
}

/* Mac sends keyboard LED state (Caps Lock etc.) here.
   Forward it to Romelium as the protocol's unsolicited LED line. */
static void keyboardLedEvent(void *arg, esp_event_base_t event_base,
                             int32_t event_id, void *event_data) {
  (void)arg;
  (void)event_base;
  if (event_id == ARDUINO_USB_HID_KEYBOARD_LED_EVENT && event_data) {
    arduino_usb_hid_keyboard_event_data_t *data =
        (arduino_usb_hid_keyboard_event_data_t *)event_data;
    Serial.printf("LED %02X\n", data->leds);
  }
}

void setup() {
  /* Serial = UART0 = the board's "UART" USB port = Romelium side.
     This is only true with USB CDC On Boot Disabled (guarded above). */
  Serial.begin(115200);
  bootMs = millis();
  ledWrite(30, 0, 30);  /* hello starts now; rainbow runs in loop() */

  Keyboard.onEvent(keyboardLedEvent);
  Keyboard.begin();
  Mouse.begin();

  USB.manufacturerName("Romelium");
  USB.productName("Romelium Keyboard Mouse Bridge");
  USB.serialNumber("ROMELIUM-HID-001");
  USB.begin();  /* native USB port = Mac side, keyboard+mouse only */

  Serial.printf("ROMELIUM-HID READY (NeoPixel GPIO%d)\n", NEOPIXEL_PIN);
}

void loop() {
  /* If the Mac unplugs, never leave a key/button stuck down. */
  bool mounted = macReady();
  if (macWasMounted && !mounted) {
    mouseButtons = 0;
    Mouse.release(0x1F);
    static const uint8_t noKeys[6] = {0, 0, 0, 0, 0, 0};
    sendKeyboardState(0, noKeys);
  }
  macWasMounted = mounted;

  static char line[96];
  static size_t pos = 0;
  static bool discarding = false;  /* overlong line: skip to newline */

  while (Serial.available() > 0) {
    int c = Serial.read();
    if (c < 0) break;
    if (c == '\n' || c == '\r') {
      if (discarding) {
        discarding = false;
        pos = 0;
      } else if (pos) {
        line[pos] = '\0';
        handleLine(line);
        pos = 0;
      }
    } else if (discarding) {
      /* skip */
    } else if (pos < sizeof(line) - 1) {
      line[pos++] = (char)c;
    } else {
      pos = 0;
      discarding = true;
      ledError(); Serial.println("ERR line too long");
    }
  }

  ledUpdate();  /* hello rainbow / status light, non-blocking */
}
