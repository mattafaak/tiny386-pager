/*
 * lcd_st7796.c — ST7796U SPI LCD driver for LilyGO T-LoRa Pager (480x222)
 *
 * The ESP-IDF 5.2 esp_lcd component does not include an esp_lcd_new_panel_st7796()
 * factory function, so this file embeds a complete ST7796 panel driver adapted from
 * the LilyGoLib reference implementation (Apache-2.0).
 *
 * Backlight is driven via LEDC PWM on LCD_BL (GPIO 42).
 * The SPI bus (SPI2_HOST) is shared with SD and LoRa; bus initialisation tolerates
 * ESP_ERR_INVALID_STATE (bus already initialised by the storage driver).
 */

#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_interface.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_commands.h"
#include "board_lora_pager.h"
#include "lcd_st7796.h"

#include <stdlib.h>
#include <sys/cdefs.h>

static const char *TAG = "lcd";

/* ── Module-level handles ─────────────────────────────────────────────────── */
static esp_lcd_panel_io_handle_t io_handle   = NULL;
static esp_lcd_panel_handle_t    panel_handle = NULL;

/* ══════════════════════════════════════════════════════════════════════════ */
/*  Embedded ST7796 panel driver (no external component required)            */
/* ══════════════════════════════════════════════════════════════════════════ */

typedef struct {
    esp_lcd_panel_t            base;
    esp_lcd_panel_io_handle_t  io;
    int                        reset_gpio_num;
    bool                       reset_level;
    int                        x_gap;
    int                        y_gap;
    uint8_t                    fb_bits_per_pixel;
    uint8_t                    madctl_val;
    uint8_t                    colmod_val;
} st7796_panel_t;

/* Forward declarations of panel ops */
static esp_err_t panel_st7796_del(esp_lcd_panel_t *panel);
static esp_err_t panel_st7796_reset(esp_lcd_panel_t *panel);
static esp_err_t panel_st7796_init(esp_lcd_panel_t *panel);
static esp_err_t panel_st7796_draw_bitmap(esp_lcd_panel_t *panel,
        int x_start, int y_start, int x_end, int y_end, const void *color_data);
static esp_err_t panel_st7796_invert_color(esp_lcd_panel_t *panel, bool invert);
static esp_err_t panel_st7796_mirror(esp_lcd_panel_t *panel, bool mx, bool my);
static esp_err_t panel_st7796_swap_xy(esp_lcd_panel_t *panel, bool swap);
static esp_err_t panel_st7796_set_gap(esp_lcd_panel_t *panel, int xg, int yg);
static esp_err_t panel_st7796_disp_on_off(esp_lcd_panel_t *panel, bool on_off);

/* Vendor-specific init sequence (from LilyGoLib esp_lcd_st7796.c, Apache-2.0) */
typedef struct {
    uint8_t cmd;
    uint8_t data[16];
    uint8_t data_bytes; /* 0xFF = end-of-table sentinel */
} lcd_init_cmd_t;

static const lcd_init_cmd_t s_st7796_init_cmds[] = {
    { 0xf0, { 0xc3 }, 1 },
    { 0xf0, { 0x96 }, 1 },
    { 0xb4, { 0x01 }, 1 },
    { 0xb7, { 0xc6 }, 1 },
    { 0xe8, { 0x40, 0x8a, 0x00, 0x00, 0x29, 0x19, 0xa5, 0x33 }, 8 },
    { 0xc1, { 0x06 }, 1 },
    { 0xc2, { 0xa7 }, 1 },
    { 0xc5, { 0x18 }, 1 },
    { 0xe0, { 0xf0, 0x09, 0x0b, 0x06, 0x04, 0x15, 0x2f,
              0x54, 0x42, 0x3c, 0x17, 0x14, 0x18, 0x1b }, 14 },
    { 0xe1, { 0xf0, 0x09, 0x0b, 0x06, 0x04, 0x03, 0x2d,
              0x43, 0x42, 0x3b, 0x16, 0x14, 0x17, 0x1b }, 14 },
    { 0xf0, { 0x3c }, 1 },
    { 0xf0, { 0x69 }, 1 },
    { 0,    { 0 },    0xff },   /* end */
};

/* ── Factory function ─────────────────────────────────────────────────────── */
static esp_err_t esp_lcd_new_panel_st7796_local(
        const esp_lcd_panel_io_handle_t io,
        const esp_lcd_panel_dev_config_t *cfg,
        esp_lcd_panel_handle_t *ret_panel)
{
    esp_err_t ret = ESP_OK;
    st7796_panel_t *st7796 = NULL;

    if (!io || !cfg || !ret_panel) {
        return ESP_ERR_INVALID_ARG;
    }

    st7796 = calloc(1, sizeof(st7796_panel_t));
    if (!st7796) {
        return ESP_ERR_NO_MEM;
    }

    /* Configure optional hardware reset GPIO */
    if (cfg->reset_gpio_num >= 0) {
        gpio_config_t gc = {
            .mode         = GPIO_MODE_OUTPUT,
            .pin_bit_mask = 1ULL << cfg->reset_gpio_num,
        };
        ret = gpio_config(&gc);
        if (ret != ESP_OK) {
            goto err;
        }
    }

    /* Determine MADCTL byte from colour order */
    switch (cfg->rgb_endian) {
    case LCD_RGB_ENDIAN_RGB:
        st7796->madctl_val = 0;
        break;
    case LCD_RGB_ENDIAN_BGR:
        st7796->madctl_val = LCD_CMD_BGR_BIT;
        break;
    default:
        ret = ESP_ERR_NOT_SUPPORTED;
        goto err;
    }

    /* Determine COLMOD byte from bpp */
    switch (cfg->bits_per_pixel) {
    case 16:
        st7796->colmod_val        = 0x55; /* RGB565 */
        st7796->fb_bits_per_pixel = 16;
        break;
    case 18:
        st7796->colmod_val        = 0x66; /* RGB666 */
        st7796->fb_bits_per_pixel = 24;   /* 3 bytes per pixel */
        break;
    default:
        ret = ESP_ERR_NOT_SUPPORTED;
        goto err;
    }

    st7796->io             = io;
    st7796->reset_gpio_num = cfg->reset_gpio_num;
    st7796->reset_level    = cfg->flags.reset_active_high;

    /* Wire up panel vtable */
    st7796->base.del         = panel_st7796_del;
    st7796->base.reset       = panel_st7796_reset;
    st7796->base.init        = panel_st7796_init;
    st7796->base.draw_bitmap = panel_st7796_draw_bitmap;
    st7796->base.invert_color = panel_st7796_invert_color;
    st7796->base.set_gap     = panel_st7796_set_gap;
    st7796->base.mirror      = panel_st7796_mirror;
    st7796->base.swap_xy     = panel_st7796_swap_xy;
    st7796->base.disp_on_off = panel_st7796_disp_on_off;

    *ret_panel = &st7796->base;
    ESP_LOGD(TAG, "new st7796 panel @%p", st7796);
    return ESP_OK;

err:
    free(st7796);
    return ret;
}

/* ── Panel ops ────────────────────────────────────────────────────────────── */

static esp_err_t panel_st7796_del(esp_lcd_panel_t *panel)
{
    st7796_panel_t *st7796 = __containerof(panel, st7796_panel_t, base);
    if (st7796->reset_gpio_num >= 0) {
        gpio_reset_pin(st7796->reset_gpio_num);
    }
    free(st7796);
    return ESP_OK;
}

static esp_err_t panel_st7796_reset(esp_lcd_panel_t *panel)
{
    st7796_panel_t *st7796 = __containerof(panel, st7796_panel_t, base);
    esp_lcd_panel_io_handle_t io = st7796->io;

    if (st7796->reset_gpio_num >= 0) {
        gpio_set_level(st7796->reset_gpio_num,  st7796->reset_level);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level(st7796->reset_gpio_num, !st7796->reset_level);
        vTaskDelay(pdMS_TO_TICKS(10));
    } else {
        /* Software reset */
        esp_lcd_panel_io_tx_param(io, LCD_CMD_SWRESET, NULL, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return ESP_OK;
}

static esp_err_t panel_st7796_init(esp_lcd_panel_t *panel)
{
    st7796_panel_t *st7796 = __containerof(panel, st7796_panel_t, base);
    esp_lcd_panel_io_handle_t io = st7796->io;

    /* Exit sleep mode */
    esp_lcd_panel_io_tx_param(io, LCD_CMD_SLPOUT, NULL, 0);
    vTaskDelay(pdMS_TO_TICKS(100));

    /* Memory access control (pixel order / RGB-BGR) */
    esp_lcd_panel_io_tx_param(io, LCD_CMD_MADCTL,
        (uint8_t[]){ st7796->madctl_val }, 1);

    /* Pixel format */
    esp_lcd_panel_io_tx_param(io, LCD_CMD_COLMOD,
        (uint8_t[]){ st7796->colmod_val }, 1);

    /* Vendor-specific init sequence */
    for (int i = 0; s_st7796_init_cmds[i].data_bytes != 0xff; i++) {
        esp_lcd_panel_io_tx_param(io,
            s_st7796_init_cmds[i].cmd,
            s_st7796_init_cmds[i].data,
            s_st7796_init_cmds[i].data_bytes);
    }

    return ESP_OK;
}

static esp_err_t panel_st7796_draw_bitmap(esp_lcd_panel_t *panel,
        int x_start, int y_start, int x_end, int y_end, const void *color_data)
{
    st7796_panel_t *st7796 = __containerof(panel, st7796_panel_t, base);
    esp_lcd_panel_io_handle_t io = st7796->io;

    x_start += st7796->x_gap;
    x_end   += st7796->x_gap;
    y_start += st7796->y_gap;
    y_end   += st7796->y_gap;

    /* Column address set */
    esp_lcd_panel_io_tx_param(io, LCD_CMD_CASET, (uint8_t[]){
        (x_start >> 8) & 0xff,
         x_start       & 0xff,
        ((x_end - 1) >> 8) & 0xff,
         (x_end - 1)       & 0xff,
    }, 4);

    /* Row address set */
    esp_lcd_panel_io_tx_param(io, LCD_CMD_RASET, (uint8_t[]){
        (y_start >> 8) & 0xff,
         y_start       & 0xff,
        ((y_end - 1) >> 8) & 0xff,
         (y_end - 1)       & 0xff,
    }, 4);

    /* Write pixel data */
    size_t len = (size_t)(x_end - x_start) * (size_t)(y_end - y_start)
                 * st7796->fb_bits_per_pixel / 8;
    esp_lcd_panel_io_tx_color(io, LCD_CMD_RAMWR, color_data, len);

    return ESP_OK;
}

static esp_err_t panel_st7796_invert_color(esp_lcd_panel_t *panel, bool invert)
{
    st7796_panel_t *st7796 = __containerof(panel, st7796_panel_t, base);
    esp_lcd_panel_io_handle_t io = st7796->io;
    esp_lcd_panel_io_tx_param(io,
        invert ? LCD_CMD_INVON : LCD_CMD_INVOFF, NULL, 0);
    return ESP_OK;
}

static esp_err_t panel_st7796_mirror(esp_lcd_panel_t *panel, bool mx, bool my)
{
    st7796_panel_t *st7796 = __containerof(panel, st7796_panel_t, base);
    esp_lcd_panel_io_handle_t io = st7796->io;
    if (mx) { st7796->madctl_val |=  LCD_CMD_MX_BIT; }
    else     { st7796->madctl_val &= ~LCD_CMD_MX_BIT; }
    if (my) { st7796->madctl_val |=  LCD_CMD_MY_BIT; }
    else     { st7796->madctl_val &= ~LCD_CMD_MY_BIT; }
    esp_lcd_panel_io_tx_param(io, LCD_CMD_MADCTL,
        (uint8_t[]){ st7796->madctl_val }, 1);
    return ESP_OK;
}

static esp_err_t panel_st7796_swap_xy(esp_lcd_panel_t *panel, bool swap)
{
    st7796_panel_t *st7796 = __containerof(panel, st7796_panel_t, base);
    esp_lcd_panel_io_handle_t io = st7796->io;
    if (swap) { st7796->madctl_val |=  LCD_CMD_MV_BIT; }
    else       { st7796->madctl_val &= ~LCD_CMD_MV_BIT; }
    esp_lcd_panel_io_tx_param(io, LCD_CMD_MADCTL,
        (uint8_t[]){ st7796->madctl_val }, 1);
    return ESP_OK;
}

static esp_err_t panel_st7796_set_gap(esp_lcd_panel_t *panel, int xg, int yg)
{
    st7796_panel_t *st7796 = __containerof(panel, st7796_panel_t, base);
    st7796->x_gap = xg;
    st7796->y_gap = yg;
    return ESP_OK;
}

static esp_err_t panel_st7796_disp_on_off(esp_lcd_panel_t *panel, bool on_off)
{
    st7796_panel_t *st7796 = __containerof(panel, st7796_panel_t, base);
    esp_lcd_panel_io_handle_t io = st7796->io;
    esp_lcd_panel_io_tx_param(io,
        on_off ? LCD_CMD_DISPON : LCD_CMD_DISPOFF, NULL, 0);
    return ESP_OK;
}

/* ══════════════════════════════════════════════════════════════════════════ */
/*  Public API                                                               */
/* ══════════════════════════════════════════════════════════════════════════ */

void lcd_init(void)
{
    /* ── 1. SPI bus (shared with SD / LoRa) ───────────────────────────── */
    const spi_bus_config_t buscfg = {
        .mosi_io_num     = LCD_MOSI,   /* 34 */
        .miso_io_num     = -1,
        .sclk_io_num     = LCD_SCLK,   /* 35 */
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = LCD_WIDTH * 10 * 2,  /* one stripe */
    };
    esp_err_t bus_err = spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if (bus_err != ESP_OK && bus_err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(bus_err));
        return;
    }
    if (bus_err == ESP_ERR_INVALID_STATE) {
        ESP_LOGI(TAG, "SPI2 bus already initialised (shared) — continuing");
    }

    /* ── 2. SPI panel IO ─────────────────────────────────────────────── */
    const esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num       = LCD_DC,        /* 37 */
        .cs_gpio_num       = LCD_CS,        /* 38 */
        .pclk_hz           = 40 * 1000 * 1000,
        .lcd_cmd_bits      = 8,
        .lcd_param_bits    = 8,
        .spi_mode          = 0,
        .trans_queue_depth = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(
        (esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_config, &io_handle));

    /* ── 3. ST7796 panel ─────────────────────────────────────────────── */
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num  = LCD_RST,              /* -1 (software reset) */
        .rgb_endian      = LCD_RGB_ENDIAN_BGR,   /* ST7796 uses BGR */
        .bits_per_pixel  = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7796_local(
        io_handle, &panel_config, &panel_handle));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_handle, true));

    /*
     * 480×222 window centred on a physical 480×320 panel.
     * Gap = (320 - 222) / 2 = 49 pixels on the y axis.
     */
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(panel_handle, 0, 49));

    ESP_LOGI(TAG, "ST7796 panel initialised (480x222 window, y_gap=49)");

    /* ── 4. LEDC backlight PWM ───────────────────────────────────────── */
    const ledc_timer_config_t ledc_timer = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .timer_num       = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .freq_hz         = 1000,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&ledc_timer));

    const ledc_channel_config_t ledc_channel = {
        .gpio_num   = LCD_BL,               /* 42 */
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = LEDC_CHANNEL_0,
        .timer_sel  = LEDC_TIMER_0,
        .duty       = 204,                  /* ~80% of 255 */
        .hpoint     = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ledc_channel));

    ESP_LOGI(TAG, "Backlight on GPIO %d at ~80%% brightness", LCD_BL);
}

void lcd_draw(int x1, int y1, int x2, int y2, void *src)
{
    if (!panel_handle) {
        return;
    }
    /*
     * esp_lcd_panel_draw_bitmap expects exclusive end coordinates
     * (x2, y2 not included). The caller convention here uses inclusive
     * coordinates, so pass x2+1, y2+1.
     */
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(
        panel_handle, x1, y1, x2 + 1, y2 + 1, src));
}

void lcd_set_brightness(uint8_t level)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, level);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}
