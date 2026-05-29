/* power.h — BQ25896 + BQ27220 power management (task 5.1) */
#pragma once

#include <stdbool.h>
#include "driver/i2c_master.h"

/**
 * power_init — register BQ27220 fuel-gauge and BQ25896 charger on the shared
 * I2C bus and start the background pwr_task (Core 0, priority 1, 4 KB stack).
 *
 * @param bus  Initialised i2c_master_bus_handle_t (I2C_NUM_0, 400 kHz capable).
 */
void power_init(i2c_master_bus_handle_t bus);

/**
 * pwr_battery_pct — return the last cached StateOfCharge value.
 *
 * @return  0–100 (percent).  Returns 100 until the first pwr_task cycle
 *          completes successfully.
 */
int  pwr_battery_pct(void);

/**
 * pwr_is_charging — return true when the BQ25896 CHRG_STAT field indicates an
 * active charge cycle (pre-charge or fast charge; not "no charge" or "done").
 */
bool pwr_is_charging(void);
