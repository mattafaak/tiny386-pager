#pragma once

/*
 * rotary.h — Rotary encoder input for T-LoRa Pager (Task 3.4)
 *
 * GPIO40 (A), GPIO41 (B): quadrature encoder → PS/2 mouse wheel
 * GPIO7  (C): center button → Enter key; long-press (>500ms) → OSD menu
 */

void rotary_init(void);
