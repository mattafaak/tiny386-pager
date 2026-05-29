/* haptic.c — DRV2605L LRA haptic feedback driver (task 7.3)
 *
 * Hardware: DRV2605L at I2C 0x5A, LRA mode.
 * Device is optional — if not present, all calls are no-ops.
 */

#include "haptic.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include <stdint.h>

#define TAG          "haptic"
#define DRV2605_ADDR 0x5A

/* DRV2605L register addresses */
#define REG_MODE        0x01
#define REG_LIBRARY     0x03
#define REG_WAVESEQ1    0x04
#define REG_WAVESEQ2    0x05
#define REG_GO          0x0C
#define REG_FB_CTRL     0x1A
#define REG_CTRL3       0x22

static i2c_master_dev_handle_t s_dev = NULL;

static esp_err_t drv_write(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(s_dev, buf, 2, 10);
}

static esp_err_t drv_read(uint8_t reg, uint8_t *out)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, out, 1, 10);
}

void haptic_init(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = DRV2605_ADDR,
        .scl_speed_hz    = 400000,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &cfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "DRV2605L not found (0x%x) — haptic disabled", err);
        s_dev = NULL;
        return;
    }

    /* Internal trigger mode (wake from standby) */
    drv_write(REG_MODE, 0x00);

    /* LRA mode: set bit 7 of FEEDBACK_CTRL */
    uint8_t fb = 0;
    drv_read(REG_FB_CTRL, &fb);
    drv_write(REG_FB_CTRL, (uint8_t)(fb | 0x80u));

    /* Select LRA library */
    drv_write(REG_LIBRARY, 0x06);

    /* LRA open-loop: set bit 5 of CTRL3 */
    uint8_t c3 = 0;
    drv_read(REG_CTRL3, &c3);
    drv_write(REG_CTRL3, (uint8_t)(c3 | 0x20u));

    /* Terminate sequence at slot 2 */
    drv_write(REG_WAVESEQ2, 0x00);

    ESP_LOGI(TAG, "DRV2605L haptic init OK (LRA mode)");
}

static void drv_play(uint8_t effect)
{
    if (!s_dev) return;
    drv_write(REG_WAVESEQ1, effect);
    drv_write(REG_WAVESEQ2, 0x00);
    drv_write(REG_GO, 0x01);
}

void haptic_click(void)
{
    drv_play(0x01);  /* effect 1: Strong Click 100% */
}

void haptic_alert(void)
{
    drv_play(0x2F);  /* effect 47: Alert 750ms */
}
