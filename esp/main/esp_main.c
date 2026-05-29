#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "board_lora_pager.h"
#include "lcd_st7796.h"

static const char *TAG = "tiny386";

/* Forward declarations for platform drivers */
void storage_init(void);

/* Stub implementations — replaced by real drivers in later tasks */
uint32_t get_uticks(void) { return (uint32_t)esp_timer_get_time(); }
void *bigmalloc(size_t size) { return heap_caps_malloc(size, MALLOC_CAP_SPIRAM); }
void pcmalloc_init(void *ptr, long len) { (void)ptr; (void)len; }
void *pcmalloc(long size) { return heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM); }
/* lcd_draw() is defined in lcd_st7796.c */

void app_main(void) {
    ESP_LOGI(TAG, "tiny386-pager: initializing (stub)");
    storage_init();
    lcd_init();
    /* Full initialization in tasks 3.1, 4.1, 5.1, 6.1 */
}
