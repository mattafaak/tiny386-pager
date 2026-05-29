#pragma once

#include <stdint.h>
#include <stddef.h>

/* NFC virtual floppy — ST25R3916 card emulation (task 7.5)
 *
 * nfc_init()      — initialise ST25R3916 SPI driver + configure card emulation
 * nfc_vfloppy_sector_read()  — called by floppy B drive hook to serve sectors
 * nfc_vfloppy_sector_write() — called by floppy B drive hook to receive sectors
 */

void nfc_init(void);

/* Read 512-byte sector from virtual floppy image.
 * sector: logical sector number (0-based).
 * buf:    destination buffer (must be 512 bytes). */
int nfc_vfloppy_sector_read(uint32_t sector, uint8_t *buf);

/* Write 512-byte sector to virtual floppy image. */
int nfc_vfloppy_sector_write(uint32_t sector, const uint8_t *buf);

/* Returns pointer to the full 1.44 MB PSRAM floppy image buffer and its size.
 * Valid after nfc_init(). Allows callers to load content into the buffer. */
void *nfc_vfloppy_get_buf(size_t *out_size);
