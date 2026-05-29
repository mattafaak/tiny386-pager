/* osd.c — On-screen display: status bar + volume overlay (tasks 4.3, 5.2)
 *
 * Reserves the bottom 12 rows of the frame buffer for a status bar
 * showing battery %, LoRa signal bars, and the current time.
 * Full implementation: tasks 4.3, 5.2
 */

#include "osd.h"
#include "esp_log.h"

static const char *TAG = "osd";

void osd_init(void)
{
    ESP_LOGI(TAG, "osd_init: stub (tasks 4.3, 5.2)");
}

void osd_update(void)
{
    /* task 5.2: render battery%, LoRa bars, clock into bottom 12 fb rows */
}
