/*
 * i2s.c — ES8311 audio codec initialisation and I2S playback task
 *
 * Hardware:
 *   I2S:  MCLK=GPIO10, BCLK=GPIO11, WS=GPIO18, DOUT=GPIO45
 *   I2C:  SDA=GPIO3, SCL=GPIO2 (I2C_NUM_0, shared bus)
 *   Amp:  NS4150B PA enable is wired through the XL9555 I/O expander
 *         (not a direct GPIO) so it is left to a higher-level driver.
 *
 * The i2s_task loop:
 *   1. Calls the registered mixer_cb (if any) to produce 128 stereo frames
 *      (256 int16_t = 512 bytes) of audio from the PC emulator.
 *   2. Writes those frames to the ES8311 DAC via esp_codec_dev_write().
 *   If no mixer is registered the task writes silence.
 */

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"

#include "board_lora_pager.h"
#include "common.h"
#include "osd.h"
#include "i2s.h"

static const char *TAG = "i2s";

/* ------------------------------------------------------------------ */
/* Constants                                                           */
/* ------------------------------------------------------------------ */

#define AUDIO_SAMPLE_RATE   44100
#define AUDIO_CHANNELS      2
#define AUDIO_BITS          16
#define AUDIO_BUF_FRAMES    128                       /* frames per callback */
#define AUDIO_BUF_SAMPLES   (AUDIO_BUF_FRAMES * AUDIO_CHANNELS)  /* int16_t values */
#define AUDIO_BUF_BYTES     (AUDIO_BUF_SAMPLES * sizeof(int16_t)) /* 512 bytes */

/* ------------------------------------------------------------------ */
/* Module-level state                                                  */
/* ------------------------------------------------------------------ */

static esp_codec_dev_handle_t  s_codec_dev  = NULL;
static i2s_chan_handle_t        s_tx_chan    = NULL;

/* Mixer callback — written/read from two tasks; use volatile + atomic swap */
static volatile mixer_cb_t  s_mixer_cb  = NULL;
static volatile void       *s_mixer_ctx = NULL;

/* ------------------------------------------------------------------ */
/* i2s_task — Core 0, priority 1                                       */
/* ------------------------------------------------------------------ */

static void i2s_task(void *arg)
{
    (void)arg;

    /* Static buffer: avoids heap allocation in the hot loop */
    static int16_t buf[AUDIO_BUF_SAMPLES];

    ESP_LOGI(TAG, "i2s_task running on core %d", (int)xPortGetCoreID());

    int last_vol = 70;

    for (;;) {
        /* Apply volume changes from rotary encoder in OSD volume mode */
        if (g_osd_volume_mode) {
            int cur_vol = g_volume_pct;
            if (cur_vol != last_vol) {
                audio_set_volume(cur_vol);
                osd_show_volume(cur_vol);
                last_vol = cur_vol;
            }
        }

        mixer_cb_t  cb  = (mixer_cb_t)s_mixer_cb;
        void       *ctx = (void *)s_mixer_ctx;

        if (cb) {
            cb(ctx, buf, AUDIO_BUF_SAMPLES);
        } else {
            memset(buf, 0, AUDIO_BUF_BYTES);
        }

        if (s_codec_dev) {
            esp_codec_dev_write(s_codec_dev, buf, AUDIO_BUF_BYTES);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

void audio_init(i2c_master_bus_handle_t i2c_bus)
{

    /* ----------------------------------------------------------------
     * 1. Create I2S TX channel
     * -------------------------------------------------------------- */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0,
                                                             I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_tx_chan, NULL));

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                      I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_MCLK,   /* GPIO10 */
            .bclk = I2S_BCLK,   /* GPIO11 */
            .ws   = I2S_WS,     /* GPIO18 */
            .dout = I2S_DOUT,   /* GPIO45 */
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv   = false,
            },
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx_chan, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx_chan));

    /* ----------------------------------------------------------------
     * 2. Create esp_codec_dev I2S data interface
     * -------------------------------------------------------------- */
    audio_codec_i2s_cfg_t i2s_cfg = {
        .port      = I2S_NUM_0,
        .rx_handle = NULL,
        .tx_handle = s_tx_chan,
    };
    const audio_codec_data_if_t *i2s_data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (!i2s_data_if) {
        ESP_LOGE(TAG, "audio_codec_new_i2s_data failed");
        return;
    }

    /* ----------------------------------------------------------------
     * 3. Create esp_codec_dev I2C control interface
     *    ES8311 I2C address: 0x30 (ADDR pin low) — defined in es8311_codec.h
     * -------------------------------------------------------------- */
    audio_codec_i2c_cfg_t i2c_cfg = {
        .port       = ES8311_I2C_NUM,            /* I2C_NUM_0 = 0 */
        .addr       = ES8311_CODEC_DEFAULT_ADDR, /* 0x30 */
        .bus_handle = i2c_bus,                   /* new i2c_master driver; avoids old/new driver conflict */
    };
    const audio_codec_ctrl_if_t *i2c_ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if (!i2c_ctrl_if) {
        ESP_LOGE(TAG, "audio_codec_new_i2c_ctrl failed");
        return;
    }

    /* ----------------------------------------------------------------
     * 4. Create ES8311 codec interface
     *    PA is routed through the XL9555 I/O expander, not a bare GPIO,
     *    so pa_pin is set to -1 (codec driver skips PA toggling).
     * -------------------------------------------------------------- */
    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if     = i2c_ctrl_if,
        .gpio_if     = NULL,              /* no GPIO interface needed */
        .codec_mode  = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin      = -1,                /* PA via XL9555 expander — not a GPIO */
        .pa_reverted = false,
        .master_mode = false,             /* codec is I2S slave */
        .use_mclk    = true,
        .digital_mic = false,
        .invert_mclk = false,
        .invert_sclk = false,
        .hw_gain = {
            .pa_voltage      = 5.0f,
            .codec_dac_voltage = 3.3f,
        },
    };
    const audio_codec_if_t *codec_if = es8311_codec_new(&es8311_cfg);
    if (!codec_if) {
        ESP_LOGE(TAG, "es8311_codec_new failed");
        return;
    }

    /* ----------------------------------------------------------------
     * 5. Create and open codec device
     * -------------------------------------------------------------- */
    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = codec_if,
        .data_if  = i2s_data_if,
    };
    s_codec_dev = esp_codec_dev_new(&dev_cfg);
    if (!s_codec_dev) {
        ESP_LOGE(TAG, "esp_codec_dev_new failed");
        return;
    }

    esp_codec_dev_sample_info_t fs = {
        .sample_rate    = AUDIO_SAMPLE_RATE,
        .channel        = AUDIO_CHANNELS,
        .bits_per_sample = AUDIO_BITS,
    };
    int err = esp_codec_dev_open(s_codec_dev, &fs);
    if (err != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "esp_codec_dev_open failed: %d", err);
        return;
    }

    /* ----------------------------------------------------------------
     * 6. Set initial volume (70%)
     * -------------------------------------------------------------- */
    esp_codec_dev_set_out_vol(s_codec_dev, 70);

    ESP_LOGI(TAG, "ES8311 codec opened at %d Hz stereo 16-bit",
             AUDIO_SAMPLE_RATE);

    /* ----------------------------------------------------------------
     * 7. Launch playback task on Core 0, priority 1, 8KB stack
     * -------------------------------------------------------------- */
    xTaskCreatePinnedToCore(i2s_task, "i2s_task", 8192, NULL, 1, NULL, 0);
}

void audio_set_volume(int vol_pct)
{
    if (s_codec_dev) {
        esp_codec_dev_set_out_vol(s_codec_dev, vol_pct);
    }
}

void audio_set_mixer(mixer_cb_t cb, void *pc_ctx)
{
    /* Writes are naturally atomic on Xtensa for aligned word stores;
     * set context before callback so the task never sees a stale ctx. */
    s_mixer_ctx = pc_ctx;
    s_mixer_cb  = cb;
}
