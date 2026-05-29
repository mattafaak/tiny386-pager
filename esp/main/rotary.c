/*
 * rotary.c — Rotary encoder quadrature decoder + center button for T-LoRa Pager
 *
 * Rotation decoding:
 *   On every ROTARY_A edge, sample ROTARY_B.  If A==B on rising edge (or A!=B
 *   on falling edge) the encoder turned clockwise; otherwise counter-clockwise.
 *   One detent = one wheel tick → ps2_mouse_event(mouse, 0, 0, ±1, 0).
 *
 * Center button (ROTARY_C, active-low):
 *   Short press (<500 ms): inject Enter scancode (0x1C).
 *   Long press  (≥500 ms): set osd_menu_requested flag; cleared by OSD task.
 */

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "board_lora_pager.h"
#include "common.h"
#include "pc.h"
#include "i8042.h"
#include "rotary.h"

static const char *TAG = "rotary";

volatile bool osd_menu_requested = false;
extern volatile bool g_sleep_requested;  /* defined in esp_main.c */

/* Timestamp of center button press (µs), 0 when not pressed */
static volatile int64_t center_press_us = 0;

/* ------------------------------------------------------------------
 * ISR: quadrature edge on ROTARY_A
 * ------------------------------------------------------------------ */
static void IRAM_ATTR rotary_a_isr(void *arg)
{
    (void)arg;
    int a = gpio_get_level(ROTARY_A);
    int b = gpio_get_level(ROTARY_B);

    /* Standard grey-code: CW when A and B match on rising, differ on falling */
    int dz = (a == b) ? -1 : 1;

    g_last_input_us = esp_timer_get_time();

    if (g_osd_volume_mode) {
        /* Adjust volume: ±5% per detent, clamped to [0, 100] */
        int v = g_volume_pct + dz * 5;
        if (v < 0)   v = 0;
        if (v > 100) v = 100;
        g_volume_pct = v;
        return;
    }

    PC *pc = (PC *)globals.pc;
    if (!pc || !pc->mouse) return;
    ps2_mouse_event(pc->mouse, 0, 0, dz, 0);
}

/* ------------------------------------------------------------------
 * ISR: center button edge on ROTARY_C
 * ------------------------------------------------------------------ */
static void IRAM_ATTR rotary_c_isr(void *arg)
{
    (void)arg;
    int level = gpio_get_level(ROTARY_C);

    if (level == 0) {
        /* Falling edge = button pressed */
        g_last_input_us = esp_timer_get_time();
        center_press_us = esp_timer_get_time();
    } else {
        /* Rising edge = button released */
        if (center_press_us == 0) return;
        int64_t held_ms = (esp_timer_get_time() - center_press_us) / 1000;
        center_press_us = 0;

        PC *pc = (PC *)globals.pc;
        if (!pc || !pc->kbd) return;

        if (held_ms >= 2000) {
            /* Very long press: request deep sleep + checkpoint */
            g_sleep_requested = true;
        } else if (held_ms >= 500) {
            osd_menu_requested = true;
        } else {
            /* Short press: inject Enter make then break */
            ps2_put_keycode(pc->kbd, 1, 0x1C);
            ps2_put_keycode(pc->kbd, 0, 0x1C);
        }
    }
}

/* ------------------------------------------------------------------
 * rotary_init — configure GPIO and install ISRs
 * ------------------------------------------------------------------ */
void rotary_init(void)
{
    /* Phase A and B: inputs with pull-ups, interrupt on both edges */
    gpio_config_t enc_cfg = {
        .intr_type    = GPIO_INTR_ANYEDGE,
        .mode         = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << ROTARY_A) | (1ULL << ROTARY_B),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&enc_cfg);

    /* Center button: input with pull-up, interrupt on both edges */
    gpio_config_t btn_cfg = {
        .intr_type    = GPIO_INTR_ANYEDGE,
        .mode         = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << ROTARY_C),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn_cfg);

    /* ISR service was already installed by keyboard.c; just add handlers */
    gpio_isr_handler_add(ROTARY_A, rotary_a_isr, NULL);
    gpio_isr_handler_add(ROTARY_C, rotary_c_isr, NULL);

    ESP_LOGI(TAG, "rotary encoder ready (A=%d B=%d C=%d)",
             ROTARY_A, ROTARY_B, ROTARY_C);
}
