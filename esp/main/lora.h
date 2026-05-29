#pragma once
#include <stdint.h>

void lora_init(void);
void lora_send(const uint8_t *data, uint8_t len);
