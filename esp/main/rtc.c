/* rtc.c — PCF85063A RTC → PC CMOS sync (task 7.1)
 *
 * Reads the current time from the PCF85063A real-time clock over I2C and
 * writes it into the emulated PC's CMOS so that the guest OS sees the correct
 * wall-clock time on boot.
 *
 * PCF85063A I2C address : 0x51
 * I2C bus               : I2C_NUM_0  (SDA=GPIO3, SCL=GPIO2)
 * Time registers        : 0x04–0x0A (sec, min, hr, day, wday, mon, yr), BCD
 * Control_1 register    : 0x00  — bit 5 is the oscillator-stop (OS) flag
 */

#include "rtc.h"

#include "driver/i2c_master.h"
#include "esp_log.h"

/* Pull in the PC struct so we can reach pc->cmos */
#include "../../core/pc.h"
/* cmos_set() lives in misc.h which is already included transitively via pc.h,
 * but include explicitly for clarity. */
#include "../../core/misc.h"

static const char *TAG = "rtc";

/* PCF85063A constants ---------------------------------------------------- */
#define PCF85063A_ADDR          0x51
#define PCF85063A_REG_CTRL1     0x00
#define PCF85063A_OS_BIT        (1u << 5)   /* Oscillator Stop flag in Ctrl1 */
#define PCF85063A_REG_SECONDS   0x04        /* start of 7-byte time block    */
#define PCF85063A_TIME_LEN      7           /* sec min hr day wday mon yr    */

/* PC AT CMOS register addresses ------------------------------------------ */
#define CMOS_SECONDS    0x00
#define CMOS_MINUTES    0x02
#define CMOS_HOURS      0x04
#define CMOS_WEEKDAY    0x06  /* 1 = Sunday */
#define CMOS_DAY        0x07
#define CMOS_MONTH      0x08
#define CMOS_YEAR       0x09  /* BCD, last two digits */
#define CMOS_CENTURY    0x32  /* BCD, e.g. 0x20 for 2000–2099 */

/* ----------------------------------------------------------------------- */

static inline uint8_t bcd2bin(uint8_t v)
{
    return (uint8_t)((v >> 4) * 10u + (v & 0x0Fu));
}

static inline uint8_t bin2bcd(uint8_t v)
{
    return (uint8_t)(((v / 10u) << 4) | (v % 10u));
}

void rtc_sync_cmos(void *pc_ptr, i2c_master_bus_handle_t bus)
{
    esp_err_t err;

    /* ------------------------------------------------------------------
     * 1. Add the PCF85063A device onto the shared I2C bus at 400 kHz.
     * ------------------------------------------------------------------ */
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = PCF85063A_ADDR,
        .scl_speed_hz    = 400000,
    };

    i2c_master_dev_handle_t dev;
    err = i2c_master_bus_add_device(bus, &dev_cfg, &dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add PCF85063A to I2C bus: %s",
                 esp_err_to_name(err));
        return;
    }

    /* ------------------------------------------------------------------
     * 2. Read Control_1 register; bail if the oscillator-stop bit is set.
     * ------------------------------------------------------------------ */
    uint8_t ctrl1_reg = PCF85063A_REG_CTRL1;
    uint8_t ctrl1     = 0;
    err = i2c_master_transmit_receive(dev, &ctrl1_reg, 1, &ctrl1, 1, 100);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read PCF85063A Control_1: %s",
                 esp_err_to_name(err));
        goto cleanup;
    }
    if (ctrl1 & PCF85063A_OS_BIT) {
        ESP_LOGW(TAG, "PCF85063A oscillator stopped (OS bit set) — "
                      "skipping CMOS sync");
        goto cleanup;
    }

    /* ------------------------------------------------------------------
     * 3. Sequential read: 7 bytes starting at register 0x04
     *    buf[0]=sec  buf[1]=min  buf[2]=hr   buf[3]=day
     *    buf[4]=wday buf[5]=mon  buf[6]=yr
     * ------------------------------------------------------------------ */
    uint8_t reg_start = PCF85063A_REG_SECONDS;
    uint8_t buf[PCF85063A_TIME_LEN];
    err = i2c_master_transmit_receive(dev, &reg_start, 1,
                                      buf, PCF85063A_TIME_LEN, 100);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read PCF85063A time registers: %s",
                 esp_err_to_name(err));
        goto cleanup;
    }

    /* ------------------------------------------------------------------
     * 4. Decode BCD fields (mask away status bits per PCF85063A datasheet).
     * ------------------------------------------------------------------ */
    uint8_t sec   = bcd2bin(buf[0] & 0x7Fu); /* bits[6:0] */
    uint8_t min   = bcd2bin(buf[1] & 0x7Fu); /* bits[6:0] */
    uint8_t hr    = bcd2bin(buf[2] & 0x3Fu); /* bits[5:0], 24h mode */
    uint8_t day   = bcd2bin(buf[3] & 0x3Fu); /* bits[5:0] */
    uint8_t wday  = bcd2bin(buf[4] & 0x07u); /* bits[2:0] (0=Sun on PCF) */
    uint8_t mon   = bcd2bin(buf[5] & 0x1Fu); /* bits[4:0] */
    uint8_t yr    = bcd2bin(buf[6]);          /* bits[7:0], offset from 2000 */

    /* PCF85063A weekday 0 = Sunday; CMOS weekday 1 = Sunday */
    uint8_t cmos_wday = (uint8_t)(wday + 1u);

    /* Full 4-digit year */
    uint16_t full_year = (uint16_t)(2000u + yr);

    ESP_LOGI(TAG, "RTC: %04d-%02d-%02d %02d:%02d:%02d -> CMOS synced",
             (int)full_year, (int)mon, (int)day,
             (int)hr, (int)min, (int)sec);

    /* ------------------------------------------------------------------
     * 5. Write into PC CMOS via cmos_set().
     *    cmos_set signature: uint8_t cmos_set(void *cmos, int addr, uint8_t val)
     *    Values must be in BCD format (MC146818 default mode).
     * ------------------------------------------------------------------ */
    PC     *pc   = (PC *)pc_ptr;
    CMOS   *cmos = pc->cmos;

    cmos_set(cmos, CMOS_SECONDS, bin2bcd(sec));
    cmos_set(cmos, CMOS_MINUTES, bin2bcd(min));
    cmos_set(cmos, CMOS_HOURS,   bin2bcd(hr));
    cmos_set(cmos, CMOS_WEEKDAY, bin2bcd(cmos_wday));
    cmos_set(cmos, CMOS_DAY,     bin2bcd(day));
    cmos_set(cmos, CMOS_MONTH,   bin2bcd(mon));
    cmos_set(cmos, CMOS_YEAR,    bin2bcd(yr));                /* last 2 digits */
    cmos_set(cmos, CMOS_CENTURY, bin2bcd((uint8_t)(full_year / 100u)));

cleanup:
    i2c_master_bus_rm_device(dev);
}
