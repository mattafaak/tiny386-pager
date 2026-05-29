#pragma once
#include <stdint.h>
#include <stdbool.h>

void lora_init(void);
void lora_send(const uint8_t *data, uint8_t len);
void lora_send_beacon(void);

/* Task 6.3: pairing state + RSSI for OSD signal bars */
bool lora_is_paired(void);
int  lora_rssi_dbm(void);  /* last received packet RSSI; 0 if not paired */
