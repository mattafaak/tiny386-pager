/* power.c — BQ25896 + BQ27220 power management stub (task 5.1) */
#include <stdbool.h>
#include "driver/i2c_master.h"
#include "esp_log.h"

static const char *TAG = "power";

void power_init(i2c_master_bus_handle_t bus)
{
    (void)bus;
    ESP_LOGW(TAG, "power_init: stub — task 5.1 not yet implemented");
}

int pwr_battery_pct(void)  { return 100; }
bool pwr_is_charging(void) { return false; }
