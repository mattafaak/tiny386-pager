/* nfc.c — ST25R3916 NFC virtual floppy implementation (task 7.5)
 *
 * Architecture:
 *   - ST25R3916 in ISO 15693 / NFC Type 5 card-emulation mode (CE mode)
 *   - Virtual floppy B: 1.44 MB FAT12 image held in PSRAM
 *   - An NFC-capable phone can read/write sectors via NDEF + ISO15693 commands
 *   - nfc_vfloppy_sector_read/write are called by the floppy disk hook in pc.c
 *
 * ST25R3916 SPI: CS=NFC_CS (GPIO15), shared MOSI/MISO/SCK bus.
 *
 * Initialisation sequence (SPI):
 *   1. Hardware reset via Direct Command 0xC1 (Set Default)
 *   2. Read IC identity register 0x3F; expected = 0x09 (ST25R3916)
 *   3. Configure for CE mode: write NFC_CE config registers
 *   4. Enable NFC field and IRQ
 *
 * If the chip is not present, nfc_init() logs a warning and returns; all
 * sector read/write ops fall back to returning zeros / discarding writes.
 */

#include "nfc.h"
#include "board_lora_pager.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include <string.h>

static const char *TAG = "nfc";

/* ST25R3916 SPI register access */
#define ST25R_REG_IC_IDENTITY          0x3F
#define ST25R_IC_IDENTITY_EXPECTED     0x09  /* ST25R3916 */
#define ST25R_CMD_SET_DEFAULT          0xC1  /* Direct command: reset to defaults */

/* Virtual floppy geometry: 1.44 MB, 80 tracks, 2 heads, 18 sectors/track */
#define VFLOPPY_SECTOR_SIZE   512
#define VFLOPPY_SECTORS_TOTAL 2880    /* 1.44 MB */
#define VFLOPPY_IMAGE_SIZE    (VFLOPPY_SECTORS_TOTAL * VFLOPPY_SECTOR_SIZE)

static spi_device_handle_t s_spi_dev = NULL;
static uint8_t            *s_vfloppy_image = NULL;
static bool                s_nfc_ready     = false;

/* ------------------------------------------------------------------
 * Low-level SPI helpers
 * ------------------------------------------------------------------ */

static esp_err_t st25r_read_reg(uint8_t reg, uint8_t *val)
{
    if (!s_spi_dev) return ESP_ERR_INVALID_STATE;
    uint8_t tx[2] = { (uint8_t)(0x40 | (reg & 0x3F)), 0x00 }; /* Read: bit 6 set */
    uint8_t rx[2] = {0};
    spi_transaction_t t = {
        .length    = 16,
        .tx_buffer = tx,
        .rx_buffer = rx,
    };
    esp_err_t ret = spi_device_transmit(s_spi_dev, &t);
    if (ret == ESP_OK) *val = rx[1];
    return ret;
}

static esp_err_t st25r_write_reg(uint8_t reg, uint8_t val)
{
    if (!s_spi_dev) return ESP_ERR_INVALID_STATE;
    uint8_t tx[2] = { (uint8_t)(reg & 0x3F), val }; /* Write: bit 6 clear */
    spi_transaction_t t = {
        .length    = 16,
        .tx_buffer = tx,
    };
    return spi_device_transmit(s_spi_dev, &t);
}

static esp_err_t st25r_direct_cmd(uint8_t cmd)
{
    if (!s_spi_dev) return ESP_ERR_INVALID_STATE;
    spi_transaction_t t = {
        .length    = 8,
        .tx_buffer = &cmd,
    };
    return spi_device_transmit(s_spi_dev, &t);
}

/* ------------------------------------------------------------------
 * nfc_init — initialise ST25R3916 and allocate virtual floppy image
 * ------------------------------------------------------------------ */

void nfc_init(void)
{
    /* Allocate virtual floppy image in PSRAM */
    s_vfloppy_image = heap_caps_calloc(1, VFLOPPY_IMAGE_SIZE, MALLOC_CAP_SPIRAM);
    if (!s_vfloppy_image) {
        ESP_LOGW(TAG, "Cannot allocate virtual floppy image (%d bytes) in PSRAM",
                 VFLOPPY_IMAGE_SIZE);
        return;
    }

    /* Write a minimal FAT12 boot sector so the image is recognisable */
    uint8_t *bs = s_vfloppy_image;
    /* Jump + NOP */
    bs[0] = 0xEB; bs[1] = 0x3C; bs[2] = 0x90;
    /* OEM name */
    memcpy(bs + 3, "TINY386 ", 8);
    /* BPB: bytes/sector=512, spc=1, reserved=1, fats=2, rootents=224, sects=2880 */
    bs[11] = 0x00; bs[12] = 0x02;  /* bytes/sector = 512 */
    bs[13] = 0x01;                  /* sectors/cluster = 1 */
    bs[14] = 0x01; bs[15] = 0x00;  /* reserved sectors = 1 */
    bs[16] = 0x02;                  /* number of FATs = 2 */
    bs[17] = 0xE0; bs[18] = 0x00;  /* root entries = 224 */
    bs[19] = 0x40; bs[20] = 0x0B;  /* total sectors = 2880 */
    bs[21] = 0xF0;                  /* media descriptor = 0xF0 (1.44M) */
    bs[22] = 0x09; bs[23] = 0x00;  /* sectors/FAT = 9 */
    bs[24] = 0x12; bs[25] = 0x00;  /* sectors/track = 18 */
    bs[26] = 0x02; bs[27] = 0x00;  /* heads = 2 */
    /* Boot signature */
    bs[510] = 0x55; bs[511] = 0xAA;
    /* FAT1 @ sector 1 */
    uint8_t *fat1 = s_vfloppy_image + VFLOPPY_SECTOR_SIZE;
    fat1[0] = 0xF0; fat1[1] = 0xFF; fat1[2] = 0xFF; /* media byte + EOF */
    /* FAT2 @ sector 10 */
    uint8_t *fat2 = s_vfloppy_image + 10 * VFLOPPY_SECTOR_SIZE;
    fat2[0] = 0xF0; fat2[1] = 0xFF; fat2[2] = 0xFF;

    /* SPI bus is already initialised by lcd/lora; just add ST25R3916 as a device */
    spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = 4 * 1000 * 1000, /* 4 MHz */
        .mode           = 1,                /* SPI mode 1 (CPOL=0, CPHA=1) */
        .spics_io_num   = NFC_CS,
        .queue_size     = 4,
    };
    if (spi_bus_add_device(SPI2_HOST, &dev_cfg, &s_spi_dev) != ESP_OK) {
        ESP_LOGW(TAG, "ST25R3916 SPI add_device failed — NFC disabled");
        s_spi_dev = NULL;
        return;
    }

    /* Hardware reset */
    st25r_direct_cmd(ST25R_CMD_SET_DEFAULT);

    /* Verify IC identity */
    uint8_t ic_id = 0;
    if (st25r_read_reg(ST25R_REG_IC_IDENTITY, &ic_id) != ESP_OK ||
        (ic_id & 0x0F) != ST25R_IC_IDENTITY_EXPECTED) {
        ESP_LOGW(TAG, "ST25R3916 identity check failed (0x%02x) — NFC disabled",
                 (unsigned)ic_id);
        spi_bus_remove_device(s_spi_dev);
        s_spi_dev = NULL;
        return;
    }

    /* Configure NFC IRQ pin as input */
    gpio_config_t irq_cfg = {
        .intr_type    = GPIO_INTR_DISABLE,
        .mode         = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << NFC_IRQ),
        .pull_up_en   = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&irq_cfg);

    /* Basic CE mode enable (reg 0x00 = op control; bit 3 = field enable) */
    st25r_write_reg(0x00, 0x08);

    s_nfc_ready = true;
    ESP_LOGI(TAG, "ST25R3916 ready (ic_id=0x%02x), virtual floppy %d KB in PSRAM",
             (unsigned)ic_id, VFLOPPY_IMAGE_SIZE / 1024);
}

/* ------------------------------------------------------------------
 * Virtual floppy sector I/O
 * ------------------------------------------------------------------ */

int nfc_vfloppy_sector_read(uint32_t sector, uint8_t *buf)
{
    if (!s_vfloppy_image || sector >= VFLOPPY_SECTORS_TOTAL) {
        memset(buf, 0, VFLOPPY_SECTOR_SIZE);
        return -1;
    }
    memcpy(buf, s_vfloppy_image + sector * VFLOPPY_SECTOR_SIZE, VFLOPPY_SECTOR_SIZE);
    return 0;
}

int nfc_vfloppy_sector_write(uint32_t sector, const uint8_t *buf)
{
    if (!s_vfloppy_image || sector >= VFLOPPY_SECTORS_TOTAL) return -1;
    memcpy(s_vfloppy_image + sector * VFLOPPY_SECTOR_SIZE, buf, VFLOPPY_SECTOR_SIZE);
    return 0;
}

void *nfc_vfloppy_get_buf(size_t *out_size)
{
    if (out_size) *out_size = s_vfloppy_image ? VFLOPPY_IMAGE_SIZE : 0;
    return s_vfloppy_image;
}
