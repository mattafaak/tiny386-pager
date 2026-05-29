#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "board_lora_pager.h"
#include "lcd_st7796.h"
#include "common.h"

static const char *TAG = "tiny386";

/* ------------------------------------------------------------------ */
/* Globals (declared extern in common.h)                               */
/* ------------------------------------------------------------------ */
EventGroupHandle_t global_event_group;
struct Globals globals;

/* ------------------------------------------------------------------ */
/* Forward declarations for platform drivers                           */
/* ------------------------------------------------------------------ */
void storage_init(void);

/* ------------------------------------------------------------------ */
/* Timing                                                              */
/* ------------------------------------------------------------------ */
uint32_t get_uticks(void) { return (uint32_t)esp_timer_get_time(); }

/* ------------------------------------------------------------------ */
/* PSRAM pool allocator (PC RAM + VGA VRAM)                            */
/* ------------------------------------------------------------------ */
static char *psram_pool;
static long psram_off;
static long psram_len;

void *psmalloc(long size)
{
    /* align to page boundary */
    size = (size + 4095) / 4096 * 4096;
    void *ret = psram_pool + psram_off;
    if (psram_off + size > psram_len) {
        ESP_LOGE(TAG, "psmalloc: out of PSRAM (requested %ld, off %ld, len %ld)",
                 size, psram_off, psram_len);
        abort();
    }
    psram_off += size;
    return ret;
}

void *bigmalloc(size_t size)
{
    return psmalloc((long)size);
}

/* ------------------------------------------------------------------ */
/* PC-internal pool allocator (32-byte aligned, from PSRAM pc-ram)     */
/* ------------------------------------------------------------------ */
static char *pcram;
static long pcram_off;
static long pcram_len;

void pcmalloc_init(void *ptr, long len)
{
    pcram     = ptr;
    pcram_len = len;
}

void *pcmalloc(long size)
{
    size = (size + 31) / 32 * 32;
    void *ret = pcram + pcram_off;
    if (pcram_off + size > pcram_len) {
        ESP_LOGE(TAG, "pcmalloc: out of pcram (requested %ld, off %ld, len %ld)",
                 size, pcram_off, pcram_len);
        abort();
    }
    pcram_off += size;
    return ret;
}

/* ------------------------------------------------------------------ */
/* DMA-capable allocator for frame buffer (internal DRAM only)         */
/* ------------------------------------------------------------------ */
void *fbmalloc(long size)
{
    void *p = heap_caps_calloc(1, (size_t)size,
                               MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!p) {
        ESP_LOGE("fb", "fbmalloc failed: %ld bytes", size);
        abort();
    }
    return p;
}

/* ------------------------------------------------------------------ */
/* Console: frame buffer + stripe copy buffer                          */
/* ------------------------------------------------------------------ */

/*
 * NN = number of stripes used for chunked DMA push to the LCD.
 * 222 / 10 = 22.2 → use 22 full stripes of 10 rows (+ 1 partial at end).
 */
#define NN 22

typedef struct {
    void    *pc;   /* PC * — forward declared; filled in later tasks */
    uint8_t *fb1;  /* DMA stripe buffer: LCD_WIDTH * ceil(LCD_HEIGHT/NN) * 2 */
    uint8_t *fb;   /* full frame buffer: LCD_WIDTH * LCD_HEIGHT * 2, DMA-capable */
} Console;

Console *console_init(int width, int height)
{
    (void)width;
    (void)height;

    Console *c = malloc(sizeof(Console));
    if (!c) {
        ESP_LOGE("console", "malloc(Console) failed");
        abort();
    }

    /* Stripe buffer: one stripe = ceil(LCD_HEIGHT / NN) rows */
    long stripe_bytes = (long)LCD_WIDTH * ((LCD_HEIGHT + NN - 1) / NN) * 2;
    c->fb1 = fbmalloc(stripe_bytes);

    /* Full frame buffer: 480 * 222 * 2 = 213,120 bytes from DMA-capable internal DRAM */
    long fb_bytes = (long)LCD_WIDTH * LCD_HEIGHT * 2;
    c->fb = fbmalloc(fb_bytes);

    c->pc = NULL; /* filled in task 2.3/2.4 */

    ESP_LOGI("console", "fb @ %p (DMA), fb1 @ %p (DMA)", c->fb, c->fb1);
    ESP_LOGI("console", "free heap after fb alloc: %lu bytes",
             (unsigned long)esp_get_free_heap_size());

    /* DoD log: DMA address visible on UART; free heap must be > 50KB at runtime */
    ESP_LOGI("console", "fb alloc OK — DMA addr %p, heap free %lu",
             c->fb, (unsigned long)esp_get_free_heap_size());

    return c;
}

/* ------------------------------------------------------------------ */
/* app_main                                                            */
/* ------------------------------------------------------------------ */
void app_main(void)
{
    ESP_LOGI(TAG, "tiny386-pager: initializing");

    global_event_group = xEventGroupCreate();

    storage_init();
    lcd_init();

    /* Initialise PSRAM and carve out a 7 MB pool for the PC emulator */
    esp_psram_init();

    psram_pool = heap_caps_malloc(7 * 1024 * 1024, MALLOC_CAP_SPIRAM);
    psram_len  = 7 * 1024 * 1024;
    if (!psram_pool) {
        ESP_LOGE(TAG, "PSRAM alloc failed — check PSRAM is enabled in sdkconfig");
        abort();
    }
    ESP_LOGI(TAG, "PSRAM pool: %p, %lu MB",
             psram_pool, (unsigned long)psram_len / (1024UL * 1024UL));

    /* Allocate DMA frame buffer */
    Console *console = console_init(LCD_WIDTH, LCD_HEIGHT);
    (void)console; /* used in tasks 2.3, 2.4 */

    /* pc_new() and task creation are wired up in tasks 2.3, 2.4 */

    xEventGroupSetBits(global_event_group, EVENT_LCD_READY);
    ESP_LOGI(TAG, "tiny386-pager: init complete (stub)");
}
