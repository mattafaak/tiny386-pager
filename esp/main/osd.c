/* osd.c — On-screen display: status bar + volume overlay (tasks 4.3, 5.2)
 *
 * Status bar: rows 210–221 of the 480×222 frame buffer (12 rows).
 * Shows battery %, charging indicator.
 * Volume overlay: centered 200×22 block in the middle of screen.
 *
 * All pixels are RGB565 with SWAP_BYTEORDER_BPP16 applied via bswap16().
 */

#include "osd.h"
#include "common.h"
#include "power.h"
#include "lora.h"
#include "lcd_st7796.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <string.h>
#include <stdio.h>
#include <stdint.h>

#define TAG    "osd"
#define LCD_W  480
#define LCD_H  222
#define OSD_Y  210  /* first row of status bar */
#define OSD_H  12   /* height of status bar */

/* Volume overlay geometry */
#define VOL_X  140
#define VOL_Y  100
#define VOL_W  200
#define VOL_H  22

/* Console struct — mirrors esp_main.c definition */
typedef struct { void *pc; uint8_t *fb1; uint8_t *fb; } OSD_Console;

/* Pre-bswapped RGB565 color constants */
static inline uint16_t px(uint16_t rgb565) { return __builtin_bswap16(rgb565); }
#define COL_BG      px(0x2104u)  /* dark grey background */
#define COL_WHITE   px(0xFFFFu)  /* white text */
#define COL_GREEN   px(0x07E0u)  /* green volume bar */
#define COL_YELLOW  px(0xFFE0u)  /* charging bolt */
#define COL_BLACK   0x0000u

/* ------------------------------------------------------------------ */
/* Minimal 5×7 bitmap font for status bar text                         */
/* Each glyph: 7 bytes, each byte = one row, bits 4..0 = columns 0..4 */
/* ------------------------------------------------------------------ */
static const uint8_t FONT5X7[][7] = {
    /* '0' */ {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E},
    /* '1' */ {0x04,0x06,0x04,0x04,0x04,0x04,0x0E},
    /* '2' */ {0x1E,0x10,0x10,0x1E,0x01,0x01,0x1F},
    /* '3' */ {0x1E,0x10,0x10,0x1E,0x10,0x10,0x1E},
    /* '4' */ {0x11,0x11,0x11,0x1F,0x10,0x10,0x10},
    /* '5' */ {0x1F,0x01,0x01,0x1E,0x10,0x10,0x1F},
    /* '6' */ {0x1E,0x01,0x01,0x1F,0x11,0x11,0x1E},
    /* '7' */ {0x1F,0x10,0x08,0x08,0x04,0x04,0x04},
    /* '8' */ {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    /* '9' */ {0x1E,0x11,0x11,0x1E,0x10,0x10,0x1E},
    /* '%' */ {0x11,0x09,0x04,0x04,0x12,0x11,0x00},
    /* 'B' */ {0x0F,0x11,0x11,0x0F,0x11,0x11,0x0F},
    /* 'C' */ {0x1E,0x01,0x01,0x01,0x01,0x01,0x1E},
    /* '+' */ {0x00,0x04,0x04,0x1F,0x04,0x04,0x00},
    /* ' ' */ {0x00,0x00,0x00,0x00,0x00,0x00,0x00},
};

static int char_to_glyph(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    switch (c) {
    case '%': return 10;
    case 'B': return 11;
    case 'C': return 12;
    case '+': return 13;
    default:  return 14; /* space */
    }
}

static void fill_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t color)
{
    for (int row = y; row < y + h; row++) {
        uint16_t *p = fb + row * LCD_W + x;
        for (int col = 0; col < w; col++) {
            p[col] = color;
        }
    }
}

static void draw_char(uint16_t *fb, int x, int y, char c, uint16_t fg, uint16_t bg)
{
    const uint8_t *glyph = FONT5X7[char_to_glyph(c)];
    for (int row = 0; row < 7; row++) {
        uint8_t bits = glyph[row];
        for (int col = 0; col < 5; col++) {
            int px_y = y + row;
            int px_x = x + col;
            if (px_y < 0 || px_y >= LCD_H || px_x < 0 || px_x >= LCD_W) continue;
            fb[px_y * LCD_W + px_x] = (bits & (0x10u >> col)) ? fg : bg;
        }
    }
}

static void draw_string(uint16_t *fb, int x, int y, const char *s,
                        uint16_t fg, uint16_t bg)
{
    for (; *s; s++, x += 6) {
        draw_char(fb, x, y, *s, fg, bg);
    }
}

/* ------------------------------------------------------------------ */

static int64_t s_volume_until_us = 0;

void osd_init(void)
{
    s_volume_until_us = 0;
    ESP_LOGI(TAG, "osd_init: ready");
}

void osd_update(void)
{
    OSD_Console *c = (OSD_Console *)globals.pc_console;
    if (!c || !c->fb) return;
    uint16_t *fb = (uint16_t *)c->fb;

    /* Clear expired volume overlay and exit volume mode */
    if (s_volume_until_us > 0 && esp_timer_get_time() > s_volume_until_us) {
        fill_rect(fb, VOL_X, VOL_Y, VOL_W, VOL_H, COL_BLACK);
        s_volume_until_us  = 0;
        g_osd_volume_mode  = false;
    }

    /* Draw status bar background */
    fill_rect(fb, 0, OSD_Y, LCD_W, OSD_H, COL_BG);

    /* Battery percentage */
    int   pct = pwr_battery_pct();
    bool  chg = pwr_is_charging();
    char  buf[16];
    snprintf(buf, sizeof(buf), "B%3d%%", pct);
    draw_string(fb, 4, OSD_Y + 2, buf, COL_WHITE, COL_BG);

    /* Charging indicator */
    if (chg) {
        draw_char(fb, 52, OSD_Y + 2, '+', COL_YELLOW, COL_BG);
    }

    /* LoRa signal bars (task 6.3) — right edge of status bar
     * 4 bars (each 3 px wide, 2 px gap) showing signal strength:
     *   bar1 (lowest)  — lit if RSSI ≥ -110 dBm  or  paired
     *   bar2           — lit if RSSI ≥ -100 dBm
     *   bar3           — lit if RSSI ≥ -90 dBm
     *   bar4 (highest) — lit if RSSI ≥ -70 dBm
     */
    if (lora_is_paired()) {
        int rssi = lora_rssi_dbm();
        int bars = (rssi >= -70) ? 4 :
                   (rssi >= -90) ? 3 :
                   (rssi >= -100) ? 2 : 1;
        const int bar_base_x = LCD_W - 22; /* right-aligned */
        for (int b = 0; b < 4; b++) {
            int bx = bar_base_x + b * 5;
            int bh = 3 + b * 2;             /* bars grow taller left→right */
            int by = OSD_Y + OSD_H - bh - 1;
            uint16_t col = (b < bars) ? COL_GREEN : COL_BG;
            fill_rect(fb, bx, by, 3, bh, col);
        }
    }

    ESP_LOGD(TAG, "osd_update: bat=%d%% chg=%d lora_paired=%d rssi=%d",
             pct, (int)chg, (int)lora_is_paired(), lora_rssi_dbm());
}

void osd_show_volume(int pct)
{
    OSD_Console *c = (OSD_Console *)globals.pc_console;
    if (!c || !c->fb) return;
    uint16_t *fb = (uint16_t *)c->fb;

    if (pct < 0)   pct = 0;
    if (pct > 100) pct = 100;

    /* Background */
    fill_rect(fb, VOL_X, VOL_Y, VOL_W, VOL_H, COL_BG);

    /* Green fill proportional to volume */
    int bar_w = pct * (VOL_W - 4) / 100;
    if (bar_w > 0) {
        fill_rect(fb, VOL_X + 2, VOL_Y + 4, bar_w, VOL_H - 8, COL_GREEN);
    }

    /* Auto-clear after 3 s */
    s_volume_until_us = esp_timer_get_time() + 3000000LL;
}
