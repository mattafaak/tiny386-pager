#pragma once

#include "driver/i2c_master.h"

/* imu_init — configure BHI260AP for significant-motion interrupt.
 * Wires IMU_INT_PIN as an ext1 deep-sleep wakeup source so the device
 * can wake from deep sleep when the user picks it up.
 * Gracefully no-ops if the chip is not present on the bus. */
void imu_init(i2c_master_bus_handle_t bus);
