#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"

bool kbd_init(i2c_master_bus_handle_t bus,
              void (*event_cb)(uint8_t row, uint8_t col, bool pressed));
void kbd_task(void *arg);
