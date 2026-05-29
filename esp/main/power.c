/* power.c — BQ25896 + BQ27220 power management (tasks 5.1, 5.3, 7.6) */

#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "power.h"
#include "common.h"
#include "lcd_st7796.h"
#include "haptic.h"
#include "pc.h"
#include "i8042.h"

static const char *TAG = "power";

/* ------------------------------------------------------------------ */
/* I2C device addresses                                                 */
/* ------------------------------------------------------------------ */
#define BQ27220_ADDR  0x55   /* fuel gauge */
#define BQ25896_ADDR  0x6B   /* charger    */

/* ------------------------------------------------------------------ */
/* BQ27220 register offsets (standard gauge command set)               */
/* ------------------------------------------------------------------ */
#define BQ27220_REG_VOLTAGE       0x08   /* word, mV          */
#define BQ27220_REG_AVG_CURRENT   0x14   /* word, mA (signed) */
#define BQ27220_REG_SOC           0x2C   /* word, 1 %         */

/* ------------------------------------------------------------------ */
/* BQ25896 register offsets                                            */
/* ------------------------------------------------------------------ */
#define BQ25896_REG_BUS_STAT      0x0B   /* BUS_STAT / CHRG_STAT      */
#define BQ25896_CHRG_STAT_MASK    0x18   /* bits [4:3]                */
#define BQ25896_CHRG_STAT_SHIFT   3

/* ------------------------------------------------------------------ */
/* Cached values — updated by pwr_task, read by API callers            */
/* ------------------------------------------------------------------ */
static volatile int  s_battery_pct  = 100;
static volatile bool s_is_charging  = false;

/* ------------------------------------------------------------------ */
/* I2C device handles                                                  */
/* ------------------------------------------------------------------ */
static i2c_master_dev_handle_t s_bq27220;
static i2c_master_dev_handle_t s_bq25896;

/* ------------------------------------------------------------------ */
/* Helper: read a 16-bit little-endian word from an I2C register       */
/* ------------------------------------------------------------------ */
static uint16_t bq_read_word(i2c_master_dev_handle_t dev, uint8_t reg)
{
    uint8_t buf[2] = {0};
    i2c_master_transmit_receive(dev, &reg, 1, buf, 2, 100);
    return (uint16_t)(buf[0] | (buf[1] << 8));  /* little-endian */
}

/* ------------------------------------------------------------------ */
/* Helper: read a single byte from an I2C register                     */
/* ------------------------------------------------------------------ */
static uint8_t bq_read_byte(i2c_master_dev_handle_t dev, uint8_t reg)
{
    uint8_t val = 0;
    i2c_master_transmit_receive(dev, &reg, 1, &val, 1, 100);
    return val;
}

/* ------------------------------------------------------------------ */
/* Low-battery threshold tracking                                      */
/* ------------------------------------------------------------------ */
#define BAT_WARN_PCT   10   /* OSD warning + haptic alert */
#define BAT_ACPI_PCT    5   /* inject ACPI power button */
#define BAT_SLEEP_PCT   3   /* emergency deep sleep */
#define BAT_HYSTERESIS 15   /* re-arm threshold (charge above this) */

/* ------------------------------------------------------------------ */
/* pwr_task — reads both ICs every 30 s; low-battery and backlight     */
/* ------------------------------------------------------------------ */
static void pwr_task(void *arg)
{
    (void)arg;

    static int  s_last_pct = 100;
    static bool s_dimmed   = false;

    /* Flags to avoid re-triggering threshold actions on every poll */
    static bool s_warned   = false;
    static bool s_acpi_sent = false;

    for (;;) {
        /* --- BQ27220: fuel-gauge readings --- */
        uint16_t soc     = bq_read_word(s_bq27220, BQ27220_REG_SOC);
        uint16_t voltage = bq_read_word(s_bq27220, BQ27220_REG_VOLTAGE);
        int16_t  current = (int16_t)bq_read_word(s_bq27220, BQ27220_REG_AVG_CURRENT);

        /* clamp SoC to 0-100 in case of register noise */
        if (soc > 100) soc = 100;
        s_battery_pct = (int)soc;

        /* --- BQ25896: charger status --- */
        uint8_t bus_stat  = bq_read_byte(s_bq25896, BQ25896_REG_BUS_STAT);
        uint8_t chrg_stat = (bus_stat & BQ25896_CHRG_STAT_MASK) >> BQ25896_CHRG_STAT_SHIFT;

        s_is_charging = (chrg_stat == 1 || chrg_stat == 2);

        const char *chg_str;
        switch (chrg_stat) {
        case 0:  chg_str = "off";  break;
        case 1:  chg_str = "pre";  break;
        case 2:  chg_str = "fast"; break;
        case 3:  chg_str = "done"; break;
        default: chg_str = "?";    break;
        }

        ESP_LOGI(TAG, "BAT: %d%% %dmV %dmA CHG:%s",
                 (int)soc, (int)voltage, (int)current, chg_str);

        /* Re-arm thresholds once battery recovers above hysteresis level */
        if ((int)soc >= BAT_HYSTERESIS) {
            s_warned    = false;
            s_acpi_sent = false;
        }

        /* 3% — emergency deep sleep (no hysteresis: always enforce) */
        if ((int)soc <= BAT_SLEEP_PCT && !s_is_charging) {
            ESP_LOGE(TAG, "EMERGENCY: %d%% battery — entering deep sleep", (int)soc);
            esp_deep_sleep_start();
        }

        /* 5% — inject ACPI power button (XT set-1 extended: E0 5E) */
        if (!s_acpi_sent && (int)soc <= BAT_ACPI_PCT && !s_is_charging) {
            ESP_LOGW(TAG, "CRITICAL: %d%% battery — sending ACPI power button", (int)soc);
            PC *pc = (PC *)globals.pc;
            if (pc && pc->kbd) {
                ps2_put_keycode(pc->kbd, 1, 0xE0);
                ps2_put_keycode(pc->kbd, 1, 0x5E);
                ps2_put_keycode(pc->kbd, 0, 0xE0);
                ps2_put_keycode(pc->kbd, 0, 0x5E);
            }
            haptic_alert();
            s_acpi_sent = true;
        }

        /* 10% — OSD warning flash + haptic alert */
        if (!s_warned && (int)soc <= BAT_WARN_PCT && !s_is_charging) {
            ESP_LOGW(TAG, "LOW: %d%% battery — warning", (int)soc);
            haptic_alert();
            s_warned = true;
        }

        s_last_pct = (int)soc;
        (void)s_last_pct;

        /* ----------------------------------------------------------------
         * Backlight auto-dim (task 7.6):
         * Dim to 30% after 60s of inactivity; restore on next input.
         * ---------------------------------------------------------------- */
        int64_t now = esp_timer_get_time();
        if (g_last_input_us > 0) {
            bool inactive = (now - g_last_input_us) > 60000000LL; /* 60 s */
            if (inactive && !s_dimmed) {
                lcd_set_brightness(77);  /* ~30% of 255 */
                s_dimmed = true;
                ESP_LOGD(TAG, "backlight dimmed (inactivity)");
            } else if (!inactive && s_dimmed) {
                lcd_set_brightness(255);
                s_dimmed = false;
                ESP_LOGD(TAG, "backlight restored");
            }
        }

        vTaskDelay(pdMS_TO_TICKS(30000));
    }
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

void power_init(i2c_master_bus_handle_t bus)
{
    /* Register BQ27220 fuel gauge at 400 kHz */
    i2c_device_config_t bq27220_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = BQ27220_ADDR,
        .scl_speed_hz    = 400000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &bq27220_cfg, &s_bq27220));

    /* Register BQ25896 charger at 400 kHz */
    i2c_device_config_t bq25896_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = BQ25896_ADDR,
        .scl_speed_hz    = 400000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &bq25896_cfg, &s_bq25896));

    /* Spawn background task pinned to Core 0, priority 1, 4 KB stack */
    xTaskCreatePinnedToCore(pwr_task, "pwr_task", 4096, NULL, 1, NULL, 0);

    ESP_LOGI(TAG, "power_init: BQ27220 @ 0x%02X, BQ25896 @ 0x%02X — pwr_task started",
             BQ27220_ADDR, BQ25896_ADDR);
}

int pwr_battery_pct(void)
{
    return s_battery_pct;
}

bool pwr_is_charging(void)
{
    return s_is_charging;
}
