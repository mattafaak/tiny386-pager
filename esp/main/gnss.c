/* gnss.c — GNSS time sync via UART NMEA (task 7.2)
 *
 * Reads $GPRMC sentences from the UBlox MIA-M10Q on UART1.
 * On a valid fix: writes the parsed time to the PCF85063A RTC over I2C,
 * then re-syncs the PC CMOS by calling rtc_sync_cmos().
 *
 * GPS UART: UART1, RX=GPIO44, TX=GPIO43, 9600 baud, 8N1.
 * PCF85063A: I2C address 0x51, shared bus.
 */

#include "gnss.h"
#include "common.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "driver/i2c_master.h"
#include <string.h>
#include <stdlib.h>
#include <stdint.h>

/* rtc_sync_cmos() from rtc.c re-reads the PCF85063A and updates CMOS */
extern void rtc_sync_cmos(void *pc_ptr, i2c_master_bus_handle_t bus);

#define TAG        "gnss"
#define GPS_BAUD   9600
#define BUF_SIZE   256

/* PCF85063A time write registers */
#define PCF85063A_ADDR        0x51
#define PCF85063A_REG_SECONDS 0x04
#define PCF85063A_TIME_LEN    7    /* sec min hr day wday mon yr */

/* File-scope I2C bus handle, set in gnss_init() */
static i2c_master_bus_handle_t s_bus;

static inline uint8_t bin2bcd(uint8_t v)
{
    return (uint8_t)(((v / 10u) << 4) | (v % 10u));
}

/* Parse NMEA decimal-format HHMMSS.ss time field into H, M, S */
static bool parse_time(const char *field, int *h, int *m, int *s)
{
    if (!field || strlen(field) < 6) return false;
    char tmp[3] = {0};
    tmp[0] = field[0]; tmp[1] = field[1]; *h = atoi(tmp);
    tmp[0] = field[2]; tmp[1] = field[3]; *m = atoi(tmp);
    tmp[0] = field[4]; tmp[1] = field[5]; *s = atoi(tmp);
    return true;
}

/* Parse NMEA DDMMYY date field */
static bool parse_date(const char *field, int *day, int *mon, int *yr)
{
    if (!field || strlen(field) < 6) return false;
    char tmp[3] = {0};
    tmp[0] = field[0]; tmp[1] = field[1]; *day = atoi(tmp);
    tmp[0] = field[2]; tmp[1] = field[3]; *mon  = atoi(tmp);
    tmp[0] = field[4]; tmp[1] = field[5]; *yr   = atoi(tmp);
    return true;
}

/* Write parsed UTC time to PCF85063A; wday derived simply as 0 (unknown) */
static void pcf_write_time(int h, int m, int s, int day, int mon, int yr)
{
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = PCF85063A_ADDR,
        .scl_speed_hz    = 400000,
    };
    i2c_master_dev_handle_t dev;
    if (i2c_master_bus_add_device(s_bus, &dev_cfg, &dev) != ESP_OK) {
        ESP_LOGE(TAG, "PCF85063A not found on I2C bus");
        return;
    }

    /* Register 0x04 = sec, 0x05 = min, 0x06 = hr, 0x07 = day,
     * 0x08 = wday (0=Sun), 0x09 = mon, 0x0A = yr (offset from 2000) */
    uint8_t wbuf[8] = {
        PCF85063A_REG_SECONDS,
        bin2bcd((uint8_t)s),
        bin2bcd((uint8_t)m),
        bin2bcd((uint8_t)h),
        bin2bcd((uint8_t)day),
        0,                         /* weekday unknown — set to Sunday */
        bin2bcd((uint8_t)mon),
        bin2bcd((uint8_t)(yr % 100)),
    };
    esp_err_t ret = i2c_master_transmit(dev, wbuf, sizeof(wbuf), 100);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "PCF85063A write failed: %s", esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "PCF85063A updated: 20%02d-%02d-%02d %02d:%02d:%02d UTC",
                 yr % 100, mon, day, h, m, s);
    }
    i2c_master_bus_rm_device(dev);
}

static void gnss_task(void *arg)
{
    (void)arg;
    uint8_t buf[BUF_SIZE];

    for (;;) {
        int len = uart_read_bytes(GNSS_UART_NUM, buf, BUF_SIZE - 1, pdMS_TO_TICKS(1000));
        if (len <= 0) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        buf[len] = '\0';

        /* Find $GPRMC sentence */
        char *rmc = strstr((char *)buf, "$GPRMC");
        if (!rmc) continue;

        /* Copy and terminate at first \r or \n */
        char copy[BUF_SIZE];
        strncpy(copy, rmc, BUF_SIZE - 1);
        copy[BUF_SIZE - 1] = '\0';
        for (int i = 0; copy[i]; i++) {
            if (copy[i] == '\r' || copy[i] == '\n') { copy[i] = '\0'; break; }
        }

        /* Fields: $GPRMC,time,status,lat,N,lon,E,spd,cog,date,... */
        char *fields[12];
        int   nf = 0;
        char *p  = copy;
        while (nf < 12 && p) {
            fields[nf++] = p;
            p = strchr(p, ',');
            if (p) *p++ = '\0';
        }
        if (nf < 10) continue;

        /* Status [2]: 'A' = active/valid fix */
        if (!fields[2] || fields[2][0] != 'A') {
            ESP_LOGD(TAG, "GPRMC: no fix");
            continue;
        }

        int h, m, s, day, mon, yr;
        if (!parse_time(fields[1], &h, &m, &s)) continue;
        if (!parse_date(fields[9], &day, &mon, &yr)) continue;

        ESP_LOGI(TAG, "GPS fix: 20%02d-%02d-%02d %02d:%02d:%02d UTC",
                 yr, mon, day, h, m, s);

        /* Write to PCF85063A hardware RTC */
        pcf_write_time(h, m, s, day, mon, yr);

        /* Re-sync the PC CMOS from the freshly-updated RTC */
        if (globals.pc) {
            rtc_sync_cmos(globals.pc, s_bus);
        }

        vTaskDelay(pdMS_TO_TICKS(60000)); /* re-check once per minute */
    }
}

void gnss_init(i2c_master_bus_handle_t bus)
{
    s_bus = bus;

    uart_config_t cfg = {
        .baud_rate  = GPS_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
    };
    if (uart_driver_install(GNSS_UART_NUM, BUF_SIZE * 2, 0, 0, NULL, 0) != ESP_OK) {
        ESP_LOGW(TAG, "UART driver already installed or failed");
    }
    uart_param_config(GNSS_UART_NUM, &cfg);
    uart_set_pin(GNSS_UART_NUM, GNSS_TX_PIN, GNSS_RX_PIN,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);

    xTaskCreatePinnedToCore(gnss_task, "gnss_task", 4096, NULL, 1, NULL, 0);
    ESP_LOGI(TAG, "GNSS init: UART%d RX=%d TX=%d @ %d baud",
             GNSS_UART_NUM, GNSS_RX_PIN, GNSS_TX_PIN, GPS_BAUD);
}
