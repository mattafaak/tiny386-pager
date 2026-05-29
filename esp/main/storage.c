/*
 * storage.c — SD card (SPI) + SPI flash FAT fallback for T-LoRa Pager
 *
 * Primary storage: SD card on SPI2_HOST via sdspi_host driver, mounted at /sdcard.
 * Fallback storage: 'storage' FAT partition in SPI flash, mounted at /spiflash.
 *
 * The T-LoRa Pager shares SPI2 among LCD, SD, LoRa, and NFC peripherals.
 * storage_init() initialises the SPI bus if it has not already been done;
 * if spi_bus_initialize() returns ESP_ERR_INVALID_STATE the bus was already
 * initialised by another driver, which is fine.
 */

#include <string.h>
#include <inttypes.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/spi_common.h"
#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include "esp_system.h"
#include "sdmmc_cmd.h"
#include "esp_log.h"
#include "wear_levelling.h"
#include "board_lora_pager.h"

static const char *TAG = "storage";

/* Raw SD card handle — exposed for use by disk image layer */
void *rawsd;

/* Wear-levelling handle for the /spiflash fallback partition */
static wl_handle_t s_wl_handle = WL_INVALID_HANDLE;

void storage_init(void)
{
    bool sd_mount_ok = false;
    esp_err_t ret;

    /* ------------------------------------------------------------------ */
    /* Step 1: Initialise SPI2 bus (shared with LCD, LoRa, NFC)           */
    /* ------------------------------------------------------------------ */
    ESP_LOGI(TAG, "Initialising SPI2 bus for SD card (MOSI=%d MISO=%d SCK=%d)",
             SD_CMD, SD_D0, SD_CLK);

    spi_bus_config_t bus_cfg = {
        .mosi_io_num     = SD_CMD,   /* GPIO 34 */
        .miso_io_num     = SD_D0,    /* GPIO 33 */
        .sclk_io_num     = SD_CLK,   /* GPIO 35 */
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = 4096,
    };

    ret = spi_bus_initialize(SPI2_HOST, &bus_cfg, SDSPI_DEFAULT_DMA);
    if (ret == ESP_ERR_INVALID_STATE) {
        /* Bus was already initialised by another driver (e.g. LCD) — that is fine */
        ESP_LOGD(TAG, "SPI2 bus already initialised, reusing");
    } else if (ret != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(ret));
        /* Continue anyway — mount will fail and we fall back to spiflash */
    }

    /* ------------------------------------------------------------------ */
    /* Step 2: Mount SD card via sdspi (SPI-mode SDMMC)                   */
    /* ------------------------------------------------------------------ */
    ESP_LOGI(TAG, "Mounting SD card at /sdcard (CS=GPIO%d)", SD_CS);

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files              = 8,
        .allocation_unit_size   = 16 * 1024,
    };

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();

    sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_config.gpio_cs = SD_CS;       /* GPIO 21 */
    slot_config.host_id = SPI2_HOST;

    sdmmc_card_t *card = NULL;

    /*
     * Try mounting at full speed first, then fall back to 400 kHz
     * (identification speed) if the first attempts fail.  Cold-boot
     * timing issues are common on shared-bus designs.
     */
    static const int freqs_khz[] = {
        SDMMC_FREQ_DEFAULT,  /* 20 MHz */
        SDMMC_FREQ_DEFAULT,  /* retry at same speed */
        400,                 /* identification speed */
    };

    for (int i = 0; i < (int)(sizeof(freqs_khz) / sizeof(freqs_khz[0])); i++) {
        host.max_freq_khz = freqs_khz[i];
        ESP_LOGI(TAG, "SD mount attempt %d: freq=%d kHz", i + 1, freqs_khz[i]);
        ret = esp_vfs_fat_sdspi_mount("/sdcard", &host, &slot_config,
                                      &mount_config, &card);
        if (ret == ESP_OK) {
            break;
        }
        ESP_LOGW(TAG, "  attempt %d failed: %s", i + 1, esp_err_to_name(ret));
    }

    if (ret == ESP_OK && card != NULL) {
        uint64_t size_mb = ((uint64_t)card->csd.capacity * card->csd.sector_size)
                           / (1024ULL * 1024ULL);
        ESP_LOGI(TAG, "SD mounted at /sdcard, size: %" PRIu64 " MB", size_mb);
        rawsd = card;
        sd_mount_ok = true;
    } else {
        if (ret == ESP_FAIL) {
            ESP_LOGE(TAG, "Failed to mount SD filesystem "
                     "(card present but filesystem unreadable; "
                     "set format_if_mount_failed=true to reformat)");
        } else {
            ESP_LOGE(TAG, "Failed to initialise SD card (%s) — "
                     "check pull-ups and SPI wiring", esp_err_to_name(ret));
        }
    }

    /* ------------------------------------------------------------------ */
    /* Step 3: Fallback — mount 'storage' flash FAT partition at /spiflash */
    /* ------------------------------------------------------------------ */
    if (!sd_mount_ok) {
        ESP_LOGW(TAG, "SD unavailable; mounting SPI flash partition at /spiflash");

        const esp_vfs_fat_mount_config_t spiflash_cfg = {
            .max_files              = 4,
            .format_if_mount_failed = false,
            .allocation_unit_size   = CONFIG_WL_SECTOR_SIZE,
        };

        ret = esp_vfs_fat_spiflash_mount_rw_wl("/spiflash", "storage",
                                                &spiflash_cfg, &s_wl_handle);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "SPI flash FAT partition mounted at /spiflash");
        } else {
            ESP_LOGE(TAG, "Failed to mount /spiflash (%s)", esp_err_to_name(ret));
        }
    }
}
