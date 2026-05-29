#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include <stdbool.h>
#include <stdint.h>

struct Globals {
    void *pc;
    void *kbd;
    void *mouse;
    void *panel;
    void *panel_fb;   /* NULL for T-LoRa (no RGB DMA panel — uses SPI) */
    void *pc_console; /* Console* — shared between i386_task and vga_task */
};

extern EventGroupHandle_t global_event_group;
extern struct Globals globals;

#define EVENT_PC_READY  (1 << 0)
#define EVENT_LCD_READY (1 << 1)

/* Shared volatile state — written from ISR or tasks, read by other tasks */
extern volatile int     g_volume_pct;       /* audio output level 0–100 (default 70) */
extern volatile bool    g_osd_volume_mode;  /* true = rotary adjusts volume, not mouse */
extern volatile int64_t g_last_input_us;    /* µs timestamp of last user input (backlight dim) */
