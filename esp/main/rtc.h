#pragma once
#include "driver/i2c_master.h"

/**
 * rtc_sync_cmos — read time from the PCF85063A RTC (I2C 0x51) and write it
 * into the emulated PC's MC146818-compatible CMOS registers.
 *
 * @param pc   Pointer to the emulated PC struct (PC * from core/pc.h).
 * @param bus  Initialised i2c_master_bus_handle_t (I2C_NUM_0).
 *
 * If the RTC oscillator-stop (OS) bit is set the function logs a warning and
 * returns without touching CMOS so the BIOS retains its own defaults.
 */
void rtc_sync_cmos(void *pc, i2c_master_bus_handle_t bus);
