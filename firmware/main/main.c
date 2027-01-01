/*
 * Romelium ESP32-S3 HID bridge
 * Romelium PC --USB serial (UART0)--> ESP32-S3 --native USB HID--> Mac
 *
 * The Mac sees ONLY a keyboard + mouse. No storage, no network, no serial.
 * Protocol: one ASCII command per line, see ../../PROTOCOL.txt
 *
 * Original Romelium code. MIT licence, see LICENSE and THIRD-PARTY-LICENCES.txt
 * Uses ESP-IDF (Apache-2.0) + TinyUSB (MIT) via the esp_tinyusb component.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/uart.h"

#include "tinyusb.h"
#include "class/hid/hid_device.h"

static const char *TAG = "romelium-hid";

/* ------------------------------------------------------------------ */
/* USB descriptors: one HID interface, keyboard report 1, mouse 2     */
/* ------------------------------------------------------------------ */
#define REPORT_ID_KEYBOARD 1
#define REPORT_ID_MOUSE    2
#define EPNUM_HID          0x81

static const uint8_t hid_report_descriptor[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(REPORT_ID_KEYBOARD)),
    TUD_HID_REPORT_DESC_MOUSE   (HID_REPORT_ID(REPORT_ID_MOUSE)),
};

static const uint8_t configuration_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, (9 + 9 + 7), 0, 100),
    TUD_HID_DESCRIPTOR(0, 0, HID_ITF_PROTOCOL_NONE,
                       sizeof(hid_report_descriptor), EPNUM_HID, 16, 10),
};

/* Espressif VID; use a PID you own before shipping a product.
   Never impersonate Apple or another vendor. */
static const tinyusb_desc_device_t device_descriptor = {
    .bLength            = sizeof(device_descriptor),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0x00,
    .bDeviceSubClass    = 0x00,
    .bDeviceProtocol    = 0x00,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = 0x303A,   /* Espressif */
    .idProduct          = 0x4002,   /* development only */
    .bcdDevice          = 0x0100,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01,
};

static const char *string_descriptors[] = {
    (const char[]){0x09, 0x04},        /* English (US) */
    "Romelium",
    "Romelium Keyboard Mouse Bridge",
    "ROMELIUM-HID-001",
};

/* TinyUSB HID callbacks */
uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return hid_report_descriptor;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)instance; (void)report_id; (void)report_type;
    (void)buffer;   (void)reqlen;
    return 0;
}

/* Mac sends keyboard LED state (Caps Lock etc.) here. Forward to Romelium. */
static volatile uint8_t mac_led_state = 0;

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                           hid_report_type_t report_type,
                           uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance; (void)report_id;
    if (report_type == HID_REPORT_TYPE_OUTPUT && bufsize >= 1) {
        mac_led_state = buffer[0];
        char line[16];
        int n = snprintf(line, sizeof(line), "LED %02X\n", mac_led_state);
        uart_write_bytes(UART_NUM_0, line, n);
    }
}

/* ------------------------------------------------------------------ */
/* Sending reports to the Mac                                         */
/* ------------------------------------------------------------------ */
static bool hid_ready(void)
{
    return tud_mounted() && tud_hid_ready();
}

static bool send_keyboard(uint8_t modifier, const uint8_t keys[6])
{
    if (!hid_ready()) return false;
    return tud_hid_keyboard_report(REPORT_ID_KEYBOARD, modifier, keys);
}

static bool send_mouse(uint8_t buttons, int8_t dx, int8_t dy,
                       int8_t wheel, int8_t pan)
{
    if (!hid_ready()) return false;
    return tud_hid_mouse_report(REPORT_ID_MOUSE, buttons, dx, dy, wheel, pan);
}

static uint8_t mouse_buttons = 0;   /* bit0 left, bit1 right, bit2 middle */

static void release_all(void)
{
    static const uint8_t no_keys[6] = {0};
    mouse_buttons = 0;
    send_keyboard(0, no_keys);
    send_mouse(0, 0, 0, 0, 0);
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
static void reply(const char *s)
{
    uart_write_bytes(UART_NUM_0, s, strlen(s));
}

static int clamp127(long v)
{
    if (v > 127) return 127;
    if (v < -127) return -127;
    return (int)v;
}

static void handle_line(char *line)
{
    /* strip CR/LF and trailing spaces */
    size_t len = strlen(line);
    while (len && (line[len-1] == '\r' || line[len-1] == '\n' ||
                   line[len-1] == ' '  || line[len-1] == '\t'))
        line[--len] = '\0';
    if (len == 0) return;

    if (strcmp(line, "PING") == 0) { reply("PONG\n"); return; }
    if (strcmp(line, "R") == 0)    { release_all(); reply("OK\n"); return; }

    if (line[0] == 'K' && line[1] == ' ') {
        uint8_t keys[6] = {0};
        char *save = NULL;
        char *tok = strtok_r(line + 2, " ", &save);
        if (!tok) { reply("ERR K needs modifier\n"); return; }
        uint8_t modifier = (uint8_t)strtoul(tok, NULL, 16);
        int i = 0;
        while ((tok = strtok_r(NULL, " ", &save)) != NULL && i < 6)
            keys[i++] = (uint8_t)strtoul(tok, NULL, 16);
        reply(send_keyboard(modifier, keys) ? "OK\n" : "ERR mac not ready\n");
        return;
    }

    if (line[0] == 'M' && line[1] == ' ') {
        long dx, dy, wh, pan; unsigned btn;
        if (sscanf(line + 2, "%ld %ld %x %ld %ld",
                   &dx, &dy, &btn, &wh, &pan) != 5) {
            reply("ERR M dx dy btn wheel pan\n"); return;
        }
        mouse_buttons = (uint8_t)btn;
        bool ok = send_mouse(mouse_buttons, clamp127(dx), clamp127(dy),
                             clamp127(wh), clamp127(pan));
        reply(ok ? "OK\n" : "ERR mac not ready\n");
        return;
    }

    if (line[0] == 'B' && line[1] == ' ') {
        mouse_buttons = (uint8_t)strtoul(line + 2, NULL, 16);
        reply(send_mouse(mouse_buttons, 0, 0, 0, 0)
              ? "OK\n" : "ERR mac not ready\n");
        return;
    }

    if (line[0] == 'W' && line[1] == ' ') {
        long wh, pan;
        if (sscanf(line + 2, "%ld %ld", &wh, &pan) != 2) {
            reply("ERR W wheel pan\n"); return;
        }
        bool ok = send_mouse(mouse_buttons, 0, 0,
                             clamp127(wh), clamp127(pan));
        reply(ok ? "OK\n" : "ERR mac not ready\n");
        return;
    }

    reply("ERR unknown command\n");
}

static void serial_task(void *arg)
{
    (void)arg;
    char line[96];
    size_t pos = 0;
    uint8_t ch;
    reply("ROMELIUM-HID READY\n");
    for (;;) {
        int n = uart_read_bytes(UART_NUM_0, &ch, 1, pdMS_TO_TICKS(100));
        if (n != 1) continue;
        if (ch == '\n' || ch == '\r') {
            if (pos) { line[pos] = '\0'; handle_line(line); pos = 0; }
        } else if (pos < sizeof(line) - 1) {
            line[pos++] = (char)ch;
        } else {
            pos = 0;                       /* overlong line: drop it */
            reply("ERR line too long\n");
        }
    }
}

/* If Romelium disappears / Mac unplugs, never leave a key stuck down. */
static void watchdog_task(void *arg)
{
    (void)arg;
    bool was_mounted = false;
    for (;;) {
        bool mounted = tud_mounted();
        if (was_mounted && !mounted) {
            mouse_buttons = 0;
            ESP_LOGW(TAG, "Mac unplugged, state cleared");
        }
        was_mounted = mounted;
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

void app_main(void)
{
    /* UART0 = the port Romelium talks to (devkit "UART" USB-C,
       or bare-chip U0TXD/U0RXD through a USB-serial adapter). */
    const uart_config_t uart_cfg = {
        .baud_rate  = 115200,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 1024, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_0, &uart_cfg));

    /* Native USB = the port the Mac sees, HID keyboard+mouse only. */
    const tinyusb_config_t tusb_cfg = {
        .device_descriptor        = &device_descriptor,
        .string_descriptor        = string_descriptors,
        .string_descriptor_count  = sizeof(string_descriptors) /
                                    sizeof(string_descriptors[0]),
        .external_phy             = false,
        .configuration_descriptor = configuration_descriptor,
        .self_powered            = false,
        .vbus_monitor_io          = 0,
    };
    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));
    ESP_LOGI(TAG, "Romelium HID bridge up");

    xTaskCreate(serial_task,   "serial",   4096, NULL, 10, NULL);
    xTaskCreate(watchdog_task, "watchdog", 2048, NULL,  5, NULL);
}
