/*
 * test_power.c — Unit tests for power management logic (tiny386-pager, Task 8.6)
 *
 * Strategy:
 *   - The BQ27220/BQ25896 I2C hardware is not available on the host build.
 *     Instead, the three pieces of pure logic are extracted inline here:
 *       decode_soc()     — clamp raw 16-bit StateOfCharge to 0-100
 *       decode_charging() — extract CHRG_STAT[4:3] from BQ25896 reg 0x0B
 *       pwr_threshold()  — map battery percent to low-battery action level
 *   - All tests use ASSERT_EQ / ASSERT_NE from test_runner.h only; no I2C
 *     calls are made.
 *
 * Coverage:
 *   1. BCD/raw SoC decoding — normal values, boundary 100, above 100, zero
 *   2. CHRG_STAT decoding — all four 2-bit states
 *   3. Threshold boundary logic — 11%, 10%, 9%, 5%, 4%, 3%, 2%
 *   4. SoC clamping — values > 100 clamp to 100; 0 stays 0
 */

#include "test_runner.h"
#include <stdint.h>
#include <stdbool.h>

/* ── Inline power logic (mirrors esp/main/power.c, no I2C dependency) ────── */

/**
 * decode_soc — clamp raw 16-bit little-endian StateOfCharge register value to
 * a 0-100 percent integer.  The BQ27220 already reports 0-100 under normal
 * operation, but can report > 100 during calibration; clamp defensively.
 */
static int decode_soc(uint16_t raw)
{
    if (raw > 100) return 100;
    return (int)raw;
}

/**
 * decode_charging — extract CHRG_STAT field (bits [4:3]) from the BQ25896
 * REG0B bus-status byte and return true when an active charge is in progress.
 *
 * CHRG_STAT encoding:
 *   0b00 (0) — not charging   → false
 *   0b01 (1) — pre-charge     → true
 *   0b10 (2) — fast charge    → true
 *   0b11 (3) — charge done    → false
 */
#define CHRG_STAT_MASK  0x18u
#define CHRG_STAT_SHIFT 3
static bool decode_charging(uint8_t bus_stat)
{
    uint8_t chrg = (uint8_t)((bus_stat & CHRG_STAT_MASK) >> CHRG_STAT_SHIFT);
    return (chrg == 1u || chrg == 2u);
}

/**
 * pwr_threshold — map battery percentage to a low-battery action level.
 *
 * Returns:
 *   0 — battery OK (pct > 10)
 *   1 — warning threshold  (pct <= 10, > 5)
 *   2 — ACPI shutdown threshold (pct <= 5, > 3)
 *   3 — deep-sleep threshold (pct <= 3)
 */
static int pwr_threshold(int pct)
{
    if (pct <= 3) return 3;
    if (pct <= 5) return 2;
    if (pct <= 10) return 1;
    return 0;
}

/* ══════════════════════════════════════════════════════════════════════════
   TEST FUNCTIONS
   ══════════════════════════════════════════════════════════════════════════ */

/*
 * test_soc_normal_values — decode_soc() must return the raw value unchanged
 * for inputs within the valid 0-100 range.
 */
static void test_soc_normal_values(void)
{
    ASSERT_EQ(decode_soc(0),   0);
    ASSERT_EQ(decode_soc(1),   1);
    ASSERT_EQ(decode_soc(50),  50);
    ASSERT_EQ(decode_soc(99),  99);
    ASSERT_EQ(decode_soc(100), 100);
}

/*
 * test_soc_clamping — raw values above 100 must clamp to exactly 100.
 * Covers calibration artifacts and register wrap-around.
 */
static void test_soc_clamping(void)
{
    ASSERT_EQ(decode_soc(101),   100);
    ASSERT_EQ(decode_soc(200),   100);
    ASSERT_EQ(decode_soc(0xFFFF), 100);  /* maximum uint16 */
}

/*
 * test_soc_zero — a fully-discharged (or uninitialised) register value of 0
 * must not be clamped or altered.
 */
static void test_soc_zero(void)
{
    ASSERT_EQ(decode_soc(0), 0);
}

/*
 * test_chrg_stat_not_charging — CHRG_STAT = 0b00 → not charging.
 *
 * REG0B with bits [4:3] = 0b00: raw byte 0x00 (all other bits cleared).
 */
static void test_chrg_stat_not_charging(void)
{
    /* bits [4:3] = 0b00 → 0x00 */
    ASSERT_EQ((int)decode_charging(0x00u), (int)false);
}

/*
 * test_chrg_stat_precharge — CHRG_STAT = 0b01 → pre-charge → is_charging=true.
 *
 * Bit pattern for bits [4:3] = 0b01: byte value 0x08.
 */
static void test_chrg_stat_precharge(void)
{
    /* bits [4:3] = 0b01 → 0x08 */
    ASSERT_EQ((int)decode_charging(0x08u), (int)true);
}

/*
 * test_chrg_stat_fast_charge — CHRG_STAT = 0b10 → fast charge → is_charging=true.
 *
 * Bit pattern for bits [4:3] = 0b10: byte value 0x10.
 */
static void test_chrg_stat_fast_charge(void)
{
    /* bits [4:3] = 0b10 → 0x10 */
    ASSERT_EQ((int)decode_charging(0x10u), (int)true);
}

/*
 * test_chrg_stat_charge_done — CHRG_STAT = 0b11 → charge termination done
 * → is_charging=false (battery full, no active charge current).
 *
 * Bit pattern for bits [4:3] = 0b11: byte value 0x18.
 */
static void test_chrg_stat_charge_done(void)
{
    /* bits [4:3] = 0b11 → 0x18 */
    ASSERT_EQ((int)decode_charging(0x18u), (int)false);
}

/*
 * test_chrg_stat_other_bits_ignored — bits outside [4:3] must not affect the
 * charging decision.  Verify with all-ones surrounding bits for both
 * "charging" and "not-charging" CHRG_STAT values.
 */
static void test_chrg_stat_other_bits_ignored(void)
{
    /* CHRG_STAT=0b01 with noise in other bits → still true */
    ASSERT_EQ((int)decode_charging(0xE7u | 0x08u), (int)true);
    /* CHRG_STAT=0b00 with noise in other bits → still false */
    ASSERT_EQ((int)decode_charging(0xE7u & ~CHRG_STAT_MASK), (int)false);
}

/*
 * test_threshold_ok — percentage above 10 must return level 0 (battery OK).
 */
static void test_threshold_ok(void)
{
    ASSERT_EQ(pwr_threshold(100), 0);
    ASSERT_EQ(pwr_threshold(50),  0);
    ASSERT_EQ(pwr_threshold(11),  0);
}

/*
 * test_threshold_warn10 — exactly 10% triggers warning (level 1).
 * pct=9 is also within the warning band (> 5).
 */
static void test_threshold_warn10(void)
{
    ASSERT_EQ(pwr_threshold(10), 1);
    ASSERT_EQ(pwr_threshold(9),  1);
    ASSERT_EQ(pwr_threshold(6),  1);
}

/*
 * test_threshold_acpi5 — pct <= 5 and > 3 triggers ACPI shutdown (level 2).
 */
static void test_threshold_acpi5(void)
{
    ASSERT_EQ(pwr_threshold(5), 2);
    ASSERT_EQ(pwr_threshold(4), 2);
}

/*
 * test_threshold_sleep3 — pct <= 3 triggers deep sleep (level 3).
 */
static void test_threshold_sleep3(void)
{
    ASSERT_EQ(pwr_threshold(3), 3);
    ASSERT_EQ(pwr_threshold(2), 3);
    ASSERT_EQ(pwr_threshold(1), 3);
    ASSERT_EQ(pwr_threshold(0), 3);
}

/*
 * test_threshold_boundary_11_not_warn — pct=11 must NOT trigger any action.
 */
static void test_threshold_boundary_11_not_warn(void)
{
    ASSERT_NE(pwr_threshold(11), 1);
    ASSERT_EQ(pwr_threshold(11), 0);
}

/* ══════════════════════════════════════════════════════════════════════════
   main
   ══════════════════════════════════════════════════════════════════════════ */

int main(void)
{
    test_soc_normal_values();
    test_soc_clamping();
    test_soc_zero();
    test_chrg_stat_not_charging();
    test_chrg_stat_precharge();
    test_chrg_stat_fast_charge();
    test_chrg_stat_charge_done();
    test_chrg_stat_other_bits_ignored();
    test_threshold_ok();
    test_threshold_warn10();
    test_threshold_acpi5();
    test_threshold_sleep3();
    test_threshold_boundary_11_not_warn();

    TEST_SUMMARY();
}
