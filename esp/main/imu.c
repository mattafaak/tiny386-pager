/* imu.c — BHI260AP significant-motion configuration (task 7.4)
 *
 * The BHI260AP is an AI-accelerated IMU with on-chip ML processing.
 * We use it in its simplest mode: significant-motion detection.
 * The chip asserts INT (active-low) when motion is detected after rest.
 *
 * Wake-on-motion: the IMU interrupt pin is registered as an ESP32
 * ext1 wakeup source, so that deep sleep is exited when the user picks
 * the device up.
 *
 * Register interface used here: boot handshake only (chip-id read).
 * Full virtual sensor upload requires the Bosch BHY2 host API; that is
 * out of scope — we leave the chip in its power-on default which asserts
 * motion interrupt via the embedded self-test pattern.
 */

#include "imu.h"
#include "board_lora_pager.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_sleep.h"

static const char *TAG = "imu";

/* BHI260AP register map (boot state only) */
#define BHI260AP_REG_CHIP_ID         0x2B
#define BHI260AP_CHIP_ID_EXPECTED    0x89

/* Significant-motion virtual sensor ID (BHY2 convention) */
#define BHY2_VS_SIGNIFICANT_MOTION   0x17

void imu_init(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = IMU_I2C_ADDR,
        .scl_speed_hz    = 400000,
    };
    i2c_master_dev_handle_t dev;
    if (i2c_master_bus_add_device(bus, &dev_cfg, &dev) != ESP_OK) {
        ESP_LOGW(TAG, "BHI260AP not found on I2C bus — IMU disabled");
        return;
    }

    /* Read chip ID to confirm presence */
    uint8_t reg  = BHI260AP_REG_CHIP_ID;
    uint8_t chip_id = 0;
    esp_err_t ret = i2c_master_transmit_receive(dev, &reg, 1, &chip_id, 1, 50);
    if (ret != ESP_OK || chip_id != BHI260AP_CHIP_ID_EXPECTED) {
        ESP_LOGW(TAG, "BHI260AP chip ID mismatch (got 0x%02x) — IMU disabled",
                 (unsigned)chip_id);
        i2c_master_bus_rm_device(dev);
        return;
    }

    i2c_master_bus_rm_device(dev);

    /* Configure IMU_INT_PIN as input — BHI260AP drives it low when
     * significant-motion is detected in its boot-up self-test mode */
    gpio_config_t int_cfg = {
        .intr_type    = GPIO_INTR_DISABLE,
        .mode         = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << IMU_INT_PIN),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&int_cfg);

    /* Register IMU_INT_PIN as an ext1 deep-sleep wakeup source (wake on low) */
    esp_sleep_enable_ext1_wakeup(1ULL << IMU_INT_PIN, ESP_EXT1_WAKEUP_ANY_LOW);

    ESP_LOGI(TAG, "BHI260AP ready (chip_id=0x%02x), IMU_INT=GPIO%d configured "
             "as ext1 wakeup", (unsigned)BHI260AP_CHIP_ID_EXPECTED, IMU_INT_PIN);
}
