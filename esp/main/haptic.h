#pragma once
#include "driver/i2c_master.h"

void haptic_init(i2c_master_bus_handle_t bus);
void haptic_click(void);
void haptic_alert(void);
