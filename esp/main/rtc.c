/* rtc.c — PCF85063A RTC → CMOS sync stub (task 7.1) */
#include "driver/i2c_master.h"
#include "esp_log.h"

static const char *TAG = "rtc";

void rtc_sync_cmos(void *pc, i2c_master_bus_handle_t bus)
{
    (void)pc; (void)bus;
    ESP_LOGW(TAG, "rtc_sync_cmos: stub — task 7.1 not yet implemented");
}
