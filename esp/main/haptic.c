/* haptic.c — DRV2605L haptic driver stub (task 7.3)
 *
 * DRV2605L I2C address: 0x5A
 * LRA (Linear Resonance Actuator) mode, 205 Hz
 * Full implementation: task 7.3
 */

#include "haptic.h"
#include "esp_log.h"

static const char *TAG = "haptic";

void haptic_init(i2c_master_bus_handle_t bus)
{
    (void)bus;
    ESP_LOGI(TAG, "haptic_init: stub (task 7.3)");
}

void haptic_click(void)
{
    /* task 7.3: play waveform effect 1 (single click) */
}

void haptic_alert(void)
{
    /* task 7.3: play waveform effect 47 (alert) */
}
