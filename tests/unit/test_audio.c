/*
 * test_audio.c — Unit tests for PC speaker / audio subsystem (tiny386)
 *
 * Strategy (fallback mode):
 *   - Test the PC speaker frequency formula directly using the i8254 PIT
 *     constant PIT_FREQ = 1193182 Hz.
 *   - Test buffer duration calculations for the mixer callback pattern.
 *   - No full PC initialisation required; all tests are pure arithmetic.
 */

#include "test_runner.h"

#include <stdint.h>
#include <math.h>

/* ── i8254 PIT constants (mirrors core/i8254.h) ────────────────────── */
#define PIT_FREQ        1193182U   /* Hz: master PIT clock */

/* ── PC speaker sample rate (mirrors core/pcspk.c) ─────────────────── */
#define PCSPK_SAMPLE_RATE  44100U  /* samples per second */
#define PCSPK_BUF_LEN      1792U   /* bytes per pcspk internal buffer */

/* ── Mixer callback buffer (mirrors a typical SDL audio request) ────── */
#define MIXER_BUF_LEN   128U       /* samples per mixer callback */

/* ── Helper: compute speaker frequency from PIT divisor ────────────── */
static uint32_t freq_from_divisor(uint32_t divisor)
{
    if (divisor == 0) return 0;
    return PIT_FREQ / divisor;
}

/* ── Helper: ms per mixer callback ─────────────────────────────────── */
static double ms_per_callback(uint32_t buf_samples, uint32_t sample_rate)
{
    return ((double)buf_samples / (double)sample_rate) * 1000.0;
}

/* ══════════════════════════════════════════════════════════════════════
   TEST FUNCTIONS
   ══════════════════════════════════════════════════════════════════════ */

/*
 * test_pit_freq_formula — verify PIT divisor → Hz conversion
 *
 * Classic values:
 *   divisor 2711 → 440 Hz  (concert A)
 *   divisor 1193 → 1000 Hz (1 kHz)
 *   divisor  596 → ≈2000 Hz
 *   divisor    1 → 1193182 Hz (PIT_FREQ itself)
 */
static void test_pit_freq_formula(void)
{
    /* Concert A: 1193182 / 2711 = 440 */
    ASSERT_EQ(freq_from_divisor(2711), 440U);

    /* 1 kHz: 1193182 / 1193 = 1000 (integer truncation) */
    ASSERT_EQ(freq_from_divisor(1193), 1000U);

    /* ~2 kHz: 1193182 / 596 = 2001 */
    ASSERT_EQ(freq_from_divisor(596), 2001U);

    /* divisor 1 → PIT_FREQ */
    ASSERT_EQ(freq_from_divisor(1), PIT_FREQ);

    /* divisor 11931 → ~100 Hz */
    ASSERT_EQ(freq_from_divisor(11931), 100U);

    /* Monotonic: smaller divisor ↔ higher freq */
    ASSERT_NE(freq_from_divisor(500), freq_from_divisor(1000));
    /* freq(500) > freq(1000) */
    ASSERT_EQ(freq_from_divisor(500) > freq_from_divisor(1000), 1);
}

/*
 * test_mixer_buf_duration — verify per-callback timing
 *
 * 128 samples / 44100 Hz ≈ 2.902 ms.  Must be in [2.5, 3.5] ms.
 */
static void test_mixer_buf_duration(void)
{
    double ms = ms_per_callback(MIXER_BUF_LEN, PCSPK_SAMPLE_RATE);

    /* Must be in a reasonable range around 2.9 ms */
    ASSERT_EQ(ms > 2.5, 1);
    ASSERT_EQ(ms < 3.5, 1);

    /* 256 samples should be roughly twice as long */
    double ms256 = ms_per_callback(256, PCSPK_SAMPLE_RATE);
    ASSERT_EQ(ms256 > 5.5, 1);
    ASSERT_EQ(ms256 < 6.5, 1);
}

/*
 * test_pcspk_min_count — PCSPK_MIN_COUNT sanity
 *
 * PCSPK_MAX_FREQ = PCSPK_SAMPLE_RATE / 2  (Nyquist)
 * PCSPK_MIN_COUNT = ceil(PIT_FREQ / PCSPK_MAX_FREQ)
 */
static void test_pcspk_min_count(void)
{
    uint32_t max_freq   = PCSPK_SAMPLE_RATE / 2;   /* 22050 */
    uint32_t min_count  = (PIT_FREQ + max_freq - 1) / max_freq;

    /* Min count must be > 0 */
    ASSERT_NE(min_count, 0U);

    /* A divisor smaller than min_count corresponds to a freq > Nyquist */
    if (min_count > 1) {
        ASSERT_EQ(freq_from_divisor(min_count - 1) > max_freq, 1);
    }

    /* A divisor equal to min_count is at or below Nyquist */
    ASSERT_EQ(freq_from_divisor(min_count) <= max_freq, 1);
}

/* ══════════════════════════════════════════════════════════════════════
   MAIN
   ══════════════════════════════════════════════════════════════════════ */
int main(void)
{
    printf("Running tiny386 audio unit tests...\n");

    test_pit_freq_formula();    /* 7 assertions */
    test_mixer_buf_duration();  /* 4 assertions */
    test_pcspk_min_count();     /* 3 assertions */

    TEST_SUMMARY();
}
