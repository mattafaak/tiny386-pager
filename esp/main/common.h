#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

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
