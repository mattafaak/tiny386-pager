/*
 * i2s.h — ES8311 audio codec + I2S playback interface
 *
 * Initialises the ES8311 codec via I2C and I2S on the LilyGO T-LoRa Pager.
 * A FreeRTOS task (i2s_task) continuously calls the registered mixer
 * callback to fill 128-sample stereo buffers and writes them to the codec.
 */

#pragma once

#include "driver/i2c_master.h"

/**
 * audio_init — bring up the I2S TX channel and ES8311 codec.
 *
 * @param i2c_bus  Handle to the pre-initialised shared I2C master bus
 *                 (I2C_NUM_0, SDA=3, SCL=2).
 *
 * Must be called once from app_main() after kbd_init().
 */
void audio_init(i2c_master_bus_handle_t i2c_bus);

/**
 * audio_set_volume — set output volume (0 = mute, 100 = full scale).
 */
void audio_set_volume(int vol_pct);

/**
 * mixer_cb_t — callback invoked by i2s_task to fill a buffer.
 *
 * @param pc   Opaque pointer passed to audio_set_mixer() (PC context).
 * @param buf  Output buffer — @p len int16_t stereo interleaved samples.
 * @param len  Number of int16_t values to produce (always 256 = 128 frames).
 */
typedef void (*mixer_cb_t)(void *pc, int16_t *buf, int len);

/**
 * audio_set_mixer — register the mixer callback.
 *
 * Thread-safe: may be called at any time after audio_init().
 *
 * @param cb      Mixer callback (NULL disables audio output — silence).
 * @param pc_ctx  Opaque pointer forwarded to @p cb as its first argument.
 */
void audio_set_mixer(mixer_cb_t cb, void *pc_ctx);
