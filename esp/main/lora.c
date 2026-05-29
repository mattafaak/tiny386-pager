/* lora.c — SX1262 LoRa driver at 915.0 MHz (task 6.1)
 *
 * Hardware (T-LoRa Pager):
 *   SPI2_HOST (shared), CS=GPIO36, IRQ/DIO1=GPIO14, RST=GPIO47, BUSY=GPIO48
 *   915 MHz, SF7, BW125 kHz, CR4/5, explicit header, CRC on
 */

#include "lora.h"
#include "board_lora_pager.h"

#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

#include <string.h>
#include "common.h"
#include "pc.h"
#include "i8042.h"

static const char *TAG = "lora";

/* ------------------------------------------------------------------ */
/* SX1262 opcode constants                                              */
/* ------------------------------------------------------------------ */
#define SX_SET_STANDBY          0x80
#define SX_SET_PACKET_TYPE      0x8A
#define SX_SET_RF_FREQ          0x86
#define SX_SET_TX_PARAMS        0x8E
#define SX_SET_MOD_PARAMS       0x8B
#define SX_SET_PKT_PARAMS       0x8C
#define SX_SET_DIO_IRQ_PARAMS   0x08
#define SX_SET_RX               0x82
#define SX_GET_IRQ_STATUS       0x12
#define SX_CLR_IRQ_STATUS       0x02
#define SX_GET_RX_BUFFER_STATUS 0x13
#define SX_READ_BUFFER          0x1E
#define SX_WRITE_BUFFER         0x0E
#define SX_SET_TX               0x83

/* IRQ bit masks */
#define IRQ_TX_DONE             (1 << 0)
#define IRQ_RX_DONE             (1 << 1)

/* SX1262 GetPacketStatus opcode */
#define SX_GET_PACKET_STATUS    0x14

/* Pairing state (task 6.3) */
static volatile bool s_paired   = false;
static volatile int  s_rssi_dbm = 0;     /* RSSI of last received packet in dBm */

/* 915 MHz RF frequency word: round(915e6 / 32e6 * 2^25) = 0x39300000 */
#define RF_FREQ_WORD            0x39300000UL

/* Remote keyboard packet protocol (task 6.2)
 * Format: { magic[2], seq, scancode, state, crc8 }  — 6 bytes total
 * magic = { 0x74 't', 0x38 '8' }
 * state: 1 = make (key down), 0 = break (key up)
 * crc8: CRC-8/SMBUS of bytes [0..4]
 */
#define PKT_MAGIC0  0x74u  /* 't' */
#define PKT_MAGIC1  0x38u  /* '8' */
#define PKT_SIZE    6

static uint8_t crc8_smbus(const uint8_t *data, int len)
{
    uint8_t crc = 0;
    for (int i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0x07u)
                                : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static spi_device_handle_t s_spi = NULL;

/* ------------------------------------------------------------------ */
/* Low-level SPI helpers                                                */
/* ------------------------------------------------------------------ */

/**
 * sx_wait_busy — block until BUSY (GPIO48) is low.
 * Timeout: 100 ms.  Logs a warning if the timeout fires.
 */
static void sx_wait_busy(void)
{
    const int64_t deadline_us = esp_timer_get_time() + 100 * 1000; /* 100 ms */
    while (gpio_get_level(LORA_BUSY)) {
        if (esp_timer_get_time() > deadline_us) {
            ESP_LOGW(TAG, "sx_wait_busy: timeout");
            return;
        }
        /* Tight-spin is fine for the short busy-waits SX1262 needs (<1 ms). */
    }
}

/**
 * sx_cmd — full-duplex SPI transfer.
 * @tx: bytes to transmit (must be non-NULL, length = len)
 * @rx: buffer for received bytes, or NULL to discard
 * @len: number of bytes
 */
static void sx_cmd(const uint8_t *tx, uint8_t *rx, int len)
{
    spi_transaction_t t = {
        .length    = (size_t)len * 8,   /* bits */
        .tx_buffer = tx,
        .rx_buffer = rx,
    };
    ESP_ERROR_CHECK(spi_device_polling_transmit(s_spi, &t));
}

/* ------------------------------------------------------------------ */
/* High-level SX1262 command wrappers                                   */
/* ------------------------------------------------------------------ */

static void sx_set_standby(uint8_t mode)
{
    sx_wait_busy();
    uint8_t buf[2] = { SX_SET_STANDBY, mode };
    sx_cmd(buf, NULL, 2);
}

static void sx_set_packet_type(uint8_t pkt_type)
{
    sx_wait_busy();
    uint8_t buf[2] = { SX_SET_PACKET_TYPE, pkt_type };
    sx_cmd(buf, NULL, 2);
}

static void sx_set_rf_frequency(uint32_t freq_word)
{
    sx_wait_busy();
    uint8_t buf[5] = {
        SX_SET_RF_FREQ,
        (uint8_t)((freq_word >> 24) & 0xFF),
        (uint8_t)((freq_word >> 16) & 0xFF),
        (uint8_t)((freq_word >>  8) & 0xFF),
        (uint8_t)( freq_word        & 0xFF),
    };
    sx_cmd(buf, NULL, 5);
}

static void sx_set_tx_params(int8_t power, uint8_t ramp_time)
{
    sx_wait_busy();
    uint8_t buf[3] = { SX_SET_TX_PARAMS, (uint8_t)power, ramp_time };
    sx_cmd(buf, NULL, 3);
}

static void sx_set_modulation_params(uint8_t sf, uint8_t bw,
                                     uint8_t cr, uint8_t ldro)
{
    sx_wait_busy();
    uint8_t buf[5] = { SX_SET_MOD_PARAMS, sf, bw, cr, ldro };
    sx_cmd(buf, NULL, 5);
}

static void sx_set_packet_params(uint16_t preamble_len, uint8_t hdr_type,
                                 uint8_t payload_len, uint8_t crc_on,
                                 uint8_t invert_iq)
{
    sx_wait_busy();
    uint8_t buf[7] = {
        SX_SET_PKT_PARAMS,
        (uint8_t)((preamble_len >> 8) & 0xFF),
        (uint8_t)( preamble_len       & 0xFF),
        hdr_type,
        payload_len,
        crc_on,
        invert_iq,
    };
    sx_cmd(buf, NULL, 7);
}

static void sx_set_dio_irq_params(uint16_t irq_mask,
                                  uint16_t dio1_mask,
                                  uint16_t dio2_mask,
                                  uint16_t dio3_mask)
{
    sx_wait_busy();
    uint8_t buf[9] = {
        SX_SET_DIO_IRQ_PARAMS,
        (uint8_t)((irq_mask  >> 8) & 0xFF), (uint8_t)(irq_mask  & 0xFF),
        (uint8_t)((dio1_mask >> 8) & 0xFF), (uint8_t)(dio1_mask & 0xFF),
        (uint8_t)((dio2_mask >> 8) & 0xFF), (uint8_t)(dio2_mask & 0xFF),
        (uint8_t)((dio3_mask >> 8) & 0xFF), (uint8_t)(dio3_mask & 0xFF),
    };
    sx_cmd(buf, NULL, 9);
}

static void sx_set_rx(uint32_t timeout)
{
    sx_wait_busy();
    uint8_t buf[4] = {
        SX_SET_RX,
        (uint8_t)((timeout >> 16) & 0xFF),
        (uint8_t)((timeout >>  8) & 0xFF),
        (uint8_t)( timeout        & 0xFF),
    };
    sx_cmd(buf, NULL, 4);
}

static void sx_set_tx(uint32_t timeout)
{
    sx_wait_busy();
    uint8_t buf[4] = {
        SX_SET_TX,
        (uint8_t)((timeout >> 16) & 0xFF),
        (uint8_t)((timeout >>  8) & 0xFF),
        (uint8_t)( timeout        & 0xFF),
    };
    sx_cmd(buf, NULL, 4);
}

static uint16_t sx_get_irq_status(void)
{
    sx_wait_busy();
    uint8_t tx[4] = { SX_GET_IRQ_STATUS, 0x00, 0x00, 0x00 };
    uint8_t rx[4] = { 0 };
    sx_cmd(tx, rx, 4);
    return (uint16_t)((rx[2] << 8) | rx[3]);
}

static void sx_clr_irq_status(uint16_t mask)
{
    sx_wait_busy();
    uint8_t buf[3] = {
        SX_CLR_IRQ_STATUS,
        (uint8_t)((mask >> 8) & 0xFF),
        (uint8_t)( mask       & 0xFF),
    };
    sx_cmd(buf, NULL, 3);
}

/**
 * sx_get_rssi_pkt — read RSSI of last received packet (dBm).
 * SX1262 GetPacketStatus returns: NOP, status, RssiPkt, SnrPkt, SignalRssiPkt
 * RSSI in dBm = -(RssiPkt / 2)
 */
static int sx_get_rssi_pkt(void)
{
    sx_wait_busy();
    uint8_t tx[5] = { SX_GET_PACKET_STATUS, 0, 0, 0, 0 };
    uint8_t rx[5] = { 0 };
    sx_cmd(tx, rx, 5);
    /* rx[2] = RssiPkt (unsigned, RSSI = -RssiPkt/2 dBm) */
    return -(int)rx[2] / 2;
}

/**
 * sx_get_rx_buffer_status — retrieve payload length and buffer offset.
 * @out_len:    filled with payload byte count
 * @out_offset: filled with start address in the 256-byte SX1262 FIFO
 */
static void sx_get_rx_buffer_status(uint8_t *out_len, uint8_t *out_offset)
{
    sx_wait_busy();
    uint8_t tx[4] = { SX_GET_RX_BUFFER_STATUS, 0x00, 0x00, 0x00 };
    uint8_t rx[4] = { 0 };
    sx_cmd(tx, rx, 4);
    *out_len    = rx[2];
    *out_offset = rx[3];
}

/**
 * sx_read_buffer — read @len bytes starting at @offset from the SX1262 FIFO.
 * Returns bytes into @out (caller must provide at least @len bytes).
 */
static void sx_read_buffer(uint8_t offset, uint8_t *out, uint8_t len)
{
    /* ReadBuffer: opcode, offset, NOP status byte, then len data bytes */
    int total = 3 + (int)len;
    uint8_t tx[3 + 255];   /* max packet = 255 bytes */
    uint8_t rx[3 + 255];
    memset(tx, 0x00, (size_t)total);
    tx[0] = SX_READ_BUFFER;
    tx[1] = offset;
    /* tx[2] = 0x00 NOP, data follows */
    sx_wait_busy();
    sx_cmd(tx, rx, total);
    memcpy(out, &rx[3], len);
}

/**
 * sx_write_buffer — write @len bytes starting at offset 0 into the SX1262 FIFO.
 */
static void sx_write_buffer(const uint8_t *data, uint8_t len)
{
    int total = 2 + (int)len;
    uint8_t tx[2 + 255];
    tx[0] = SX_WRITE_BUFFER;
    tx[1] = 0x00;   /* start offset */
    memcpy(&tx[2], data, len);
    sx_wait_busy();
    sx_cmd(tx, NULL, total);
}

/* ------------------------------------------------------------------ */
/* Public API: lora_send                                                */
/* ------------------------------------------------------------------ */

void lora_send(const uint8_t *data, uint8_t len)
{
    if (!s_spi) {
        ESP_LOGE(TAG, "lora_send: not initialised");
        return;
    }

    sx_set_standby(0x00);                   /* STDBY_RC */
    sx_write_buffer(data, len);

    /* Update payload length in PacketParams (field index 3, 0-based byte 4) */
    sx_set_packet_params(8, 0x00, len, 0x01, 0x00);

    /* Enable TxDone IRQ on DIO1 */
    sx_set_dio_irq_params(IRQ_TX_DONE, IRQ_TX_DONE, 0x0000, 0x0000);

    sx_set_tx(0x000000);    /* no timeout */

    /* Wait for TxDone (up to 3 s) */
    const int64_t deadline_us = esp_timer_get_time() + 3000 * 1000;
    while (!(sx_get_irq_status() & IRQ_TX_DONE)) {
        if (esp_timer_get_time() > deadline_us) {
            ESP_LOGW(TAG, "lora_send: TxDone timeout");
            break;
        }
        vTaskDelay(1);
    }
    sx_clr_irq_status(0xFFFF);

    /* Restore RxDone IRQ on DIO1 and re-enter continuous RX */
    sx_set_dio_irq_params(IRQ_TX_DONE | IRQ_RX_DONE,
                          IRQ_TX_DONE | IRQ_RX_DONE,
                          0x0000, 0x0000);
    sx_set_rx(0xFFFFFF);    /* continuous */

    ESP_LOGI(TAG, "lora_send: %u bytes transmitted", len);
}

/* ------------------------------------------------------------------ */
/* RX task                                                              */
/* ------------------------------------------------------------------ */

static void lora_task(void *arg)
{
    (void)arg;

    /* Enter continuous receive */
    sx_set_rx(0xFFFFFF);
    ESP_LOGI(TAG, "lora_task: continuous RX started");

    static uint8_t pkt_buf[256];
    uint8_t s_last_seq = 0xFF; /* for packet dedup */

    for (;;) {
        /* Poll DIO1 (active high when IRQ pending) */
        if (gpio_get_level(LORA_IRQ)) {
            uint16_t irq = sx_get_irq_status();

            if (irq & IRQ_RX_DONE) {
                uint8_t pkt_len = 0, buf_offset = 0;
                sx_get_rx_buffer_status(&pkt_len, &buf_offset);
                if (pkt_len > 0) {
                    sx_read_buffer(buf_offset, pkt_buf, pkt_len);

                    /* Update RSSI for OSD signal bars (task 6.3) */
                    s_rssi_dbm = sx_get_rssi_pkt();

                    ESP_LOGD(TAG, "RxDone: %u bytes, RSSI=%d dBm", pkt_len, s_rssi_dbm);

                    /* Remote keyboard packet protocol (task 6.2 + 6.3) */
                    if (pkt_len == PKT_SIZE &&
                        pkt_buf[0] == PKT_MAGIC0 &&
                        pkt_buf[1] == PKT_MAGIC1 &&
                        crc8_smbus(pkt_buf, 5) == pkt_buf[5]) {
                        uint8_t seq      = pkt_buf[2];
                        uint8_t scancode = pkt_buf[3];
                        uint8_t state    = pkt_buf[4]; /* 1=make, 0=break */

                        /* Pairing beacon: seq=0, scancode=0, state=0 (task 6.3) */
                        if (!s_paired && seq == 0 && scancode == 0 && state == 0) {
                            s_paired = true;
                            ESP_LOGI(TAG, "LoRa peer paired, RSSI=%d dBm", s_rssi_dbm);
                        }

                        if (s_paired && seq != s_last_seq) {
                            s_last_seq = seq;
                            PC *pc = (PC *)globals.pc;
                            if (pc && pc->kbd && scancode != 0) {
                                ps2_put_keycode(pc->kbd, (int)state, (int)scancode);
                                ESP_LOGD(TAG, "remote kbd: sc=0x%02X state=%u",
                                         scancode, state);
                            }
                        }
                    }
                }
            }

            if (irq & IRQ_TX_DONE) {
                ESP_LOGD(TAG, "TxDone IRQ in lora_task");
            }

            sx_clr_irq_status(0xFFFF);

            /* Re-enter continuous RX after any IRQ */
            sx_set_rx(0xFFFFFF);
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* ------------------------------------------------------------------ */
/* lora_init                                                            */
/* ------------------------------------------------------------------ */

/* Task 6.3: pairing state getters for OSD */
bool lora_is_paired(void)  { return s_paired; }
int  lora_rssi_dbm(void)   { return s_rssi_dbm; }

void lora_send_beacon(void)
{
    /* Pairing beacon: magic + zero seq/scancode/state, valid CRC */
    uint8_t pkt[PKT_SIZE] = { PKT_MAGIC0, PKT_MAGIC1, 0x00, 0x00, 0x00, 0x00 };
    pkt[5] = crc8_smbus(pkt, 5);
    lora_send(pkt, PKT_SIZE);
    ESP_LOGI(TAG, "lora_send_beacon: beacon transmitted");
}

void lora_init(void)
{
    /* 1. Configure RST and BUSY GPIO directions */
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << LORA_RST),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io_conf));

    io_conf.pin_bit_mask = (1ULL << LORA_BUSY);
    io_conf.mode         = GPIO_MODE_INPUT;
    ESP_ERROR_CHECK(gpio_config(&io_conf));

    io_conf.pin_bit_mask = (1ULL << LORA_IRQ);
    io_conf.mode         = GPIO_MODE_INPUT;
    ESP_ERROR_CHECK(gpio_config(&io_conf));

    /* 2. Hardware reset: pull RST low ≥1 ms then release */
    gpio_set_level(LORA_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(2));
    gpio_set_level(LORA_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));   /* allow BUSY to settle */
    sx_wait_busy();

    /* 3. Attach to the already-initialised SPI2 bus */
    spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = 2 * 1000 * 1000,  /* 2 MHz — conservative */
        .mode           = 0,
        .spics_io_num   = LORA_CS,
        .queue_size     = 1,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &dev_cfg, &s_spi));

    /* 4. SetStandby (STDBY_RC = 0x00) */
    sx_set_standby(0x00);

    /* 5. SetPacketType: LoRa = 0x01 */
    sx_set_packet_type(0x01);

    /* 6. SetRfFrequency: 915 MHz → freq word 0x39300000 */
    sx_set_rf_frequency(RF_FREQ_WORD);

    /* 7. SetTxParams: +22 dBm, ramp time 200 µs (0x04) */
    sx_set_tx_params(22, 0x04);

    /* 8. SetModulationParams: SF7=0x07, BW125=0x04, CR4/5=0x01, LDRO=0x00 */
    sx_set_modulation_params(0x07, 0x04, 0x01, 0x00);

    /* 9. SetPacketParams: preamble=8, explicit hdr=0x00, payload=0xFF,
     *                     CRC on=0x01, IQ not inverted=0x00             */
    sx_set_packet_params(8, 0x00, 0xFF, 0x01, 0x00);

    /* 10. SetDioIrqParams: TxDone|RxDone on DIO1 */
    sx_set_dio_irq_params(IRQ_TX_DONE | IRQ_RX_DONE,
                          IRQ_TX_DONE | IRQ_RX_DONE,
                          0x0000, 0x0000);

    ESP_LOGI(TAG, "LoRa ready at 915.0 MHz");

    /* 11. Spawn the RX task on Core 0, priority 1, 4 KB stack */
    xTaskCreatePinnedToCore(lora_task, "lora_rx", 4096, NULL, 1, NULL, 0);
}
