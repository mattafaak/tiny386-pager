#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"

/* Special action codes delivered via the special_cb registered in kbd_init() */
typedef enum {
    KBD_ACTION_CTRLALTDEL     = 1,  /* Fn+(W or .) — request Ctrl+Alt+Del */
    KBD_ACTION_OSD_VOLUME     = 2,  /* Fn+, — toggle volume OSD */
    KBD_ACTION_OSD_FULLSCREEN = 3,  /* Fn+Space — toggle fullscreen OSD */
    KBD_ACTION_CHECKPOINT     = 4,  /* Fn+S — save state to SD */
} kbd_action_t;

bool kbd_init(i2c_master_bus_handle_t bus,
              void (*event_cb)(uint8_t row, uint8_t col, bool pressed),
              void (*special_cb)(kbd_action_t action));
void kbd_task(void *arg);
