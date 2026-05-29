/*
 * keyboard.c — TCA8418 I2C keyboard matrix scanner for T-LoRa Pager
 *
 * The TCA8418 scans a physical keyboard matrix and buffers key events.
 * An interrupt on GPIO6 fires whenever the FIFO is non-empty.
 * kbd_task() blocks on that interrupt, drains the FIFO, and converts
 * each event to (row, col, pressed) for scancode injection (Task 3.2).
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "board_lora_pager.h"
#include "common.h"
#include "keyboard.h"

static const char *TAG = "kbd";

#define TCA8418_ADDR            0x34
#define TCA8418_REG_CFG         0x01
#define TCA8418_REG_INT_STAT    0x02
#define TCA8418_REG_KEY_LCK_EC  0x03  /* key event count (lower 4 bits) */
#define TCA8418_REG_KEY_EVENT_A 0x04  /* key event FIFO */
#define TCA8418_CFG_AI          (1 << 2)  /* auto-increment */
#define TCA8418_CFG_KE_IEN      (1 << 0)  /* key event interrupt enable */
#define TCA8418_INT_K_INT       (1 << 0)  /* key event interrupt flag */

/* Number of columns in the TCA8418 matrix (row-major key code divisor) */
#define TCA8418_COLS            10

static i2c_master_bus_handle_t i2c_bus = NULL;
static i2c_master_dev_handle_t tca_dev = NULL;
static SemaphoreHandle_t kbd_sem;

/* Callback to inject key events — set by kbd_init(), called from kbd_task() */
static void (*kbd_event_cb)(uint8_t row, uint8_t col, bool pressed) = NULL;

/* Callback for special combo actions (Ctrl+Alt+Del, OSD toggles) */
static void (*kbd_special_cb)(kbd_action_t action) = NULL;

/* Fn modifier state — true while the Fn key (row=3, col=0) is held */
static bool fn_held = false;

/* ------------------------------------------------------------------
 * Low-level I2C register access
 * ------------------------------------------------------------------ */

static esp_err_t tca_write(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    esp_err_t ret = i2c_master_transmit(tca_dev, buf, sizeof(buf), 100 /* ms */);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "tca_write reg=0x%02x val=0x%02x err=%s",
                 reg, val, esp_err_to_name(ret));
    }
    return ret;
}

static esp_err_t tca_read(uint8_t reg, uint8_t *val)
{
    esp_err_t ret = i2c_master_transmit_receive(tca_dev,
                                                &reg, 1,
                                                val, 1,
                                                100 /* ms */);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "tca_read reg=0x%02x err=%s", reg, esp_err_to_name(ret));
    }
    return ret;
}

/* ------------------------------------------------------------------
 * GPIO interrupt service routine — gives the semaphore from ISR context
 * ------------------------------------------------------------------ */

static void IRAM_ATTR kbd_isr(void *arg)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(kbd_sem, &woken);
    portYIELD_FROM_ISR(woken);
}

/* ------------------------------------------------------------------
 * kbd_task — blocks on the semaphore, drains FIFO, dispatches events
 * ------------------------------------------------------------------ */

void kbd_task(void *arg)
{
    (void)arg;

    for (;;) {
        /* Block until the ISR fires (TCA8418 asserts INT low) */
        xSemaphoreTake(kbd_sem, portMAX_DELAY);

        /* Read INT_STAT to confirm a key event is pending */
        uint8_t int_stat = 0;
        if (tca_read(TCA8418_REG_INT_STAT, &int_stat) != ESP_OK) {
            continue;
        }

        if (!(int_stat & TCA8418_INT_K_INT)) {
            /* Spurious interrupt — clear and continue */
            tca_write(TCA8418_REG_INT_STAT, 0xFF);
            continue;
        }

        /* Read the key event count (bits [3:0] of KEY_LCK_EC) */
        uint8_t ec = 0;
        if (tca_read(TCA8418_REG_KEY_LCK_EC, &ec) != ESP_OK) {
            tca_write(TCA8418_REG_INT_STAT, 0xFF);
            continue;
        }
        uint8_t count = ec & 0x0F;

        /* Drain the FIFO */
        for (uint8_t i = 0; i < count; i++) {
            uint8_t event = 0;
            if (tca_read(TCA8418_REG_KEY_EVENT_A, &event) != ESP_OK) {
                break;
            }

            bool pressed = (event & 0x80) != 0;
            if (pressed) g_last_input_us = esp_timer_get_time();
            uint8_t keycode = event & 0x7F;

            if (keycode == 0) {
                /* keycode 0 is reserved / invalid */
                continue;
            }

            /* Convert 1-based row-major key code to (row, col)
             * keycode 1 → row 0, col 0
             * keycode 10 → row 0, col 9
             * keycode 11 → row 1, col 0
             */
            uint8_t row = (keycode - 1) / TCA8418_COLS;
            uint8_t col = (keycode - 1) % TCA8418_COLS;

            ESP_LOGD(TAG, "key row=%d col=%d pressed=%d (code=%d)",
                     row, col, (int)pressed, keycode);

            /* --- Fn key modifier (row=3, col=0) -------------------------------- */
            if (row == 3 && col == 0) {
                fn_held = pressed;
                continue; /* never pass Fn itself to the normal callback */
            }

            /* --- Fn combo interception (key-down only) ------------------------- */
            if (fn_held && pressed) {
                if ((row == 0 && col == 1) || (row == 2 && col == 8)) {
                    /* Fn+W or Fn+. → Ctrl+Alt+Del */
                    if (kbd_special_cb) {
                        kbd_special_cb(KBD_ACTION_CTRLALTDEL);
                    }
                    continue;
                }
                if (row == 3 && col == 5) {
                    /* Fn+, → volume OSD */
                    if (kbd_special_cb) {
                        kbd_special_cb(KBD_ACTION_OSD_VOLUME);
                    }
                    continue;
                }
                if (row == 3 && col == 3) {
                    /* Fn+Space → fullscreen OSD */
                    if (kbd_special_cb) {
                        kbd_special_cb(KBD_ACTION_OSD_FULLSCREEN);
                    }
                    continue;
                }
                if (row == 1 && col == 1) {
                    /* Fn+S → state checkpoint */
                    if (kbd_special_cb) {
                        kbd_special_cb(KBD_ACTION_CHECKPOINT);
                    }
                    continue;
                }
                /* Any other Fn+key falls through to the normal callback */
            }

            if (kbd_event_cb) {
                kbd_event_cb(row, col, pressed);
            }
        }

        /* Clear all pending interrupt flags */
        tca_write(TCA8418_REG_INT_STAT, 0xFF);
    }
}

/* ------------------------------------------------------------------
 * kbd_init — configure TCA8418, install ISR, spawn kbd_task
 * ------------------------------------------------------------------ */

bool kbd_init(i2c_master_bus_handle_t bus,
              void (*event_cb)(uint8_t row, uint8_t col, bool pressed),
              void (*special_cb)(kbd_action_t action))
{
    i2c_bus = bus;
    kbd_event_cb    = event_cb;
    kbd_special_cb  = special_cb;
    kbd_sem = xSemaphoreCreateBinary();
    if (!kbd_sem) {
        ESP_LOGE(TAG, "kbd_init: failed to create semaphore");
        return false;
    }

    /* Add TCA8418 as a device on the shared I2C bus */
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = TCA8418_ADDR,
        .scl_speed_hz    = 400000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus, &dev_cfg, &tca_dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "TCA8418 not found: %s", esp_err_to_name(ret));
        return false;
    }

    /* Configure TCA8418: enable key-event interrupt, auto-increment */
    tca_write(TCA8418_REG_CFG, TCA8418_CFG_KE_IEN | TCA8418_CFG_AI);

    /* Configure GPIO6 as input with falling-edge interrupt (INT is active-low) */
    gpio_config_t io_conf = {
        .intr_type    = GPIO_INTR_NEGEDGE,
        .mode         = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << TCA8418_INT),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io_conf);
    gpio_install_isr_service(0);
    gpio_isr_handler_add(TCA8418_INT, kbd_isr, NULL);

    /* Spawn the keyboard task on Core 0 at priority 2 (per spec) */
    xTaskCreatePinnedToCore(kbd_task, "kbd_task", 4096, NULL, 2, NULL, 0);

    ESP_LOGI(TAG, "TCA8418 keyboard ready on GPIO%d", TCA8418_INT);
    return true;
}
