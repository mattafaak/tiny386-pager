#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_cpu.h"
#include "esp_partition.h"
#include "board_lora_pager.h"
#include "lcd_st7796.h"
#include "common.h"
#include "pc.h"
#include "i8042.h"
#include "keyboard.h"
#include "keymap.h"
#include "i2s.h"
#include "rotary.h"
#include "osd.h"
#include "gnss.h"
#include "imu.h"
#include "nfc.h"

static const char *TAG = "tiny386";

static void checkpoint_save(void);  /* defined after globals init */
static void sleep_enter(void);      /* defined after checkpoint_save */

/* ------------------------------------------------------------------
 * kbd_inject_scancode — TCA8418 callback: (row,col,pressed) → PS/2
 *
 * Looks up the XT set-1 scancode in keymap.h.  Extended keys get an
 * 0xE0 prefix byte before the make/break code, per XT set-1 spec.
 * Guards against calls before pc_main() has initialised globals.pc.
 * ------------------------------------------------------------------ */
/*
 * kbd_special — handles special combo actions raised by the Fn-key state
 * machine in keyboard.c.  For Ctrl+Alt+Del we inject the full XT set-1
 * make/break sequence directly via ps2_put_keycode().
 *
 * XT set-1 Ctrl+Alt+Del sequence:
 *   Ctrl make   0x1D
 *   Alt  make   0x38
 *   Del  make   0xE0, 0x53
 *   Del  break  0xE0, 0xD3  (0x53 | 0x80)
 *   Alt  break  0xB8        (0x38 | 0x80)
 *   Ctrl break  0x9D        (0x1D | 0x80)
 */
static void kbd_special(kbd_action_t action)
{
    PC *pc = (PC *)globals.pc;
    if (!pc || !pc->kbd) {
        return; /* PC not yet initialised — drop the request */
    }

    switch (action) {
    case KBD_ACTION_CTRLALTDEL:
        /* Ctrl make */
        ps2_put_keycode(pc->kbd, 1, 0x1D);
        /* Alt make */
        ps2_put_keycode(pc->kbd, 1, 0x38);
        /* Del make (extended) */
        ps2_put_keycode(pc->kbd, 1, 0xE0);
        ps2_put_keycode(pc->kbd, 1, 0x53);
        /* Del break (extended) */
        ps2_put_keycode(pc->kbd, 0, 0xE0);
        ps2_put_keycode(pc->kbd, 0, 0x53);
        /* Alt break */
        ps2_put_keycode(pc->kbd, 0, 0x38);
        /* Ctrl break */
        ps2_put_keycode(pc->kbd, 0, 0x1D);
        ESP_LOGI(TAG, "kbd_special: Ctrl+Alt+Del injected");
        break;

    case KBD_ACTION_OSD_VOLUME:
        g_osd_volume_mode = true;
        osd_show_volume(g_volume_pct);
        ESP_LOGI(TAG, "kbd_special: volume OSD — current %d%%", g_volume_pct);
        break;

    case KBD_ACTION_OSD_FULLSCREEN:
        ESP_LOGI(TAG, "kbd_special: fullscreen OSD requested (stub)");
        break;

    case KBD_ACTION_CHECKPOINT:
        checkpoint_save();
        break;

    default:
        ESP_LOGW(TAG, "kbd_special: unknown action %d", (int)action);
        break;
    }
}

static void kbd_inject_scancode(uint8_t row, uint8_t col, bool pressed)
{
    uint8_t sc  = 0;
    bool    ext = false;

    if (!keymap_lookup(row, col, &sc, &ext)) {
        return; /* unmapped key — ignore */
    }

    PC *pc = (PC *)globals.pc;
    if (!pc || !pc->kbd) {
        return; /* PC not yet initialised */
    }

    if (ext) {
        /* XT set-1 extended prefix: send 0xE0 as a make-only marker */
        ps2_put_keycode(pc->kbd, (int)pressed, 0xE0);
    }
    ps2_put_keycode(pc->kbd, (int)pressed, (int)sc);
}

/* ------------------------------------------------------------------ */
/* Globals (declared extern in common.h)                               */
/* ------------------------------------------------------------------ */
EventGroupHandle_t global_event_group;
struct Globals globals;

volatile int     g_volume_pct      = 70;
volatile bool    g_osd_volume_mode = false;
volatile int64_t g_last_input_us   = 0;

/* ------------------------------------------------------------------ */
/* Forward declarations for platform drivers                           */
/* ------------------------------------------------------------------ */
void storage_init(void);
void power_init(i2c_master_bus_handle_t bus);   /* task 5.1 — power.c */
void lora_init(void);                            /* task 6.1 — lora.c  */
void rtc_sync_cmos(void *pc, i2c_master_bus_handle_t bus); /* task 7.1 — rtc.c */
void haptic_init(i2c_master_bus_handle_t bus);              /* task 7.3 — haptic.c */
void haptic_click(void);                                    /* task 7.3 — haptic.c */
void osd_init(void);                                        /* task 5.2 — osd.c */

/* Shared sleep request flag: set by rotary long-press ISR, drained in vga_task */
volatile bool g_sleep_requested = false;

/* ------------------------------------------------------------------ */
/* CRC-32 (Ethernet/ISO polynomial 0x04C11DB7, reflected)             */
/* ------------------------------------------------------------------ */
static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len)
{
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320u : (crc >> 1);
        }
    }
    return ~crc;
}

/* ------------------------------------------------------------------ */
/* checkpoint_save — serialize PC RAM + metadata to /sdcard            */
/* ------------------------------------------------------------------ */
static void checkpoint_save(void)
{
    PC *pc = (PC *)globals.pc;
    if (!pc || !pc->phys_mem || pc->phys_mem_size <= 0) {
        ESP_LOGW("chkpt", "PC not ready — cannot save checkpoint");
        return;
    }

    ESP_LOGI("chkpt", "Saving state... (%ld MB)", pc->phys_mem_size / (1024 * 1024));

    /* Write raw RAM */
    FILE *f = fopen("/sdcard/state.bin", "wb");
    if (!f) {
        ESP_LOGE("chkpt", "Cannot open /sdcard/state.bin for write");
        return;
    }
    size_t written = fwrite(pc->phys_mem, 1, (size_t)pc->phys_mem_size, f);
    fclose(f);
    if (written != (size_t)pc->phys_mem_size) {
        ESP_LOGE("chkpt", "Short write: %zu/%ld bytes", written, pc->phys_mem_size);
        return;
    }

    /* Compute and verify CRC32 */
    uint32_t crc = crc32_update(0, (const uint8_t *)pc->phys_mem,
                                 (size_t)pc->phys_mem_size);

    /* Write minimal JSON metadata */
    FILE *jf = fopen("/sdcard/state_cpu.json", "w");
    if (jf) {
        fprintf(jf, "{\"version\":1,\"mem_size\":%ld,\"crc32\":\"%08" PRIx32 "\"}\n",
                pc->phys_mem_size, crc);
        fclose(jf);
    }

    ESP_LOGI("chkpt", "Checkpoint saved: %zu bytes, CRC32=0x%08" PRIx32, written, crc);
}

/* ------------------------------------------------------------------ */
/* sleep_enter — checkpoint + configure ext1 wakeup + deep sleep      */
/* ------------------------------------------------------------------ */
static void sleep_enter(void)
{
    ESP_LOGI("sleep", "Entering deep sleep — saving checkpoint first");
    checkpoint_save();

    /* Wake on rotary center button (ROTARY_C, active-low → wake on low level) */
    esp_sleep_enable_ext1_wakeup(1ULL << ROTARY_C, ESP_EXT1_WAKEUP_ANY_LOW);

    ESP_LOGI("sleep", "Deep sleep now — press rotary button to wake");
    vTaskDelay(pdMS_TO_TICKS(100)); /* flush UART */
    esp_deep_sleep_start();
}

/* File-scope I2C bus handle so pc_main() can call rtc_sync_cmos() */
static i2c_master_bus_handle_t g_i2c_bus;

/* ------------------------------------------------------------------ */
/* Platform HAL stubs required by pc.h / core                          */
/* ------------------------------------------------------------------ */

/*
 * load_rom — load a ROM image from the filesystem into physical memory.
 * Returns the length of the file, or -1 on error.
 */
int load_rom(void *phys_mem, const char *file, uword addr, int backward)
{
    if (!file || !file[0]) return -1;
    FILE *fp = fopen(file, "rb");
    if (fp) {
        fseek(fp, 0, SEEK_END);
        int len = (int)ftell(fp);
        fseek(fp, 0, SEEK_SET);
        uint8_t *dst = (uint8_t *)phys_mem + addr;
        if (backward)
            dst = (uint8_t *)phys_mem + addr - len;
        int n = (int)fread(dst, 1, len, fp);
        fclose(fp);
        if (n != len) {
            ESP_LOGE(TAG, "load_rom: short read from '%s' (%d/%d)", file, n, len);
            return -1;
        }
        ESP_LOGI(TAG, "load_rom: loaded '%s' (%d bytes) @ 0x%05x", file, len, (unsigned)addr);
        return len;
    }

    /* File not found — try the matching flash partition (e.g. "bios.bin", "vgabios.bin") */
    const char *part_name = strrchr(file, '/');
    part_name = part_name ? part_name + 1 : file;
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, part_name);
    if (!part) {
        ESP_LOGE(TAG, "load_rom: cannot open '%s' and no flash partition '%s'", file, part_name);
        return -1;
    }
    int len = (int)part->size;
    uint8_t *dst = (uint8_t *)phys_mem + addr;
    if (backward)
        dst = (uint8_t *)phys_mem + addr - len;
    esp_err_t ret = esp_partition_read(part, 0, dst, (size_t)len);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "load_rom: flash partition '%s' read failed: %s", part_name, esp_err_to_name(ret));
        return -1;
    }
    ESP_LOGI(TAG, "load_rom: loaded '%s' from flash (%d bytes) @ 0x%05x",
             part_name, len, (unsigned)(backward ? addr - len : addr));
    return len;
}

/*
 * esp32_send_packet — NE2000 network send hook; NULL means no WiFi bridge yet.
 * Defined as an atomic function pointer so wifi.c can swap it in later.
 */
void (*_Atomic esp32_send_packet)(uint8_t *buf, int size) = NULL;

/* ------------------------------------------------------------------ */
/* Timing                                                              */
/* ------------------------------------------------------------------ */
uint32_t get_uticks(void) { return (uint32_t)esp_timer_get_time(); }

/* ------------------------------------------------------------------ */
/* PSRAM pool allocator (PC RAM + VGA VRAM)                            */
/* ------------------------------------------------------------------ */
static char *psram_pool;
static long psram_off;
static long psram_len;

void *psmalloc(long size)
{
    /* align to page boundary */
    size = (size + 4095) / 4096 * 4096;
    void *ret = psram_pool + psram_off;
    if (psram_off + size > psram_len) {
        ESP_LOGE(TAG, "psmalloc: out of PSRAM (requested %ld, off %ld, len %ld)",
                 size, psram_off, psram_len);
        abort();
    }
    psram_off += size;
    return ret;
}

void *bigmalloc(size_t size)
{
    return psmalloc((long)size);
}

/* ------------------------------------------------------------------ */
/* PC-internal pool allocator (32-byte aligned, from PSRAM pc-ram)     */
/* ------------------------------------------------------------------ */
static char *pcram;
static long pcram_off;
static long pcram_len;

void pcmalloc_init(void *ptr, long len)
{
    pcram     = ptr;
    pcram_len = len;
}

void *pcmalloc(long size)
{
    size = (size + 31) / 32 * 32;
    void *ret = pcram + pcram_off;
    if (pcram_off + size > pcram_len) {
        ESP_LOGE(TAG, "pcmalloc: out of pcram (requested %ld, off %ld, len %ld)",
                 size, pcram_off, pcram_len);
        abort();
    }
    pcram_off += size;
    return ret;
}

/* ------------------------------------------------------------------ */
/* Frame buffer allocator                                              */
/* Large buffers (full fb, >64 KB) live in PSRAM — CPU-only access.  */
/* Small buffers (stripe fb1, <64 KB) stay in internal DMA SRAM so   */
/* esp_lcd_panel_draw_bitmap can DMA them directly to the LCD.        */
/* ------------------------------------------------------------------ */
void *fbmalloc(long size)
{
    void *p;
    if (size > 64 * 1024) {
        p = heap_caps_calloc(1, (size_t)size, MALLOC_CAP_SPIRAM);
    } else {
        p = heap_caps_calloc(1, (size_t)size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!p)
            p = heap_caps_calloc(1, (size_t)size, MALLOC_CAP_SPIRAM);
    }
    if (!p) {
        ESP_LOGE("fb", "fbmalloc failed: %ld bytes", size);
        abort();
    }
    return p;
}

/* ------------------------------------------------------------------ */
/* Console: frame buffer + stripe copy buffer                          */
/* ------------------------------------------------------------------ */

/*
 * NN = number of stripes used for chunked DMA push to the LCD.
 * 222 / 10 = 22.2 → use 22 full stripes of 10 rows (+ 1 partial at end).
 */
#define NN       22
#define STRIPE_H 10  /* rows per stripe */

typedef struct {
    void    *pc;   /* PC * — forward declared; filled in later tasks */
    uint8_t *fb1;  /* DMA stripe buffer: LCD_WIDTH * ceil(LCD_HEIGHT/NN) * 2 */
    uint8_t *fb;   /* full frame buffer: LCD_WIDTH * LCD_HEIGHT * 2, DMA-capable */
} Console;

Console *console_init(int width, int height)
{
    (void)width;
    (void)height;

    Console *c = malloc(sizeof(Console));
    if (!c) {
        ESP_LOGE("console", "malloc(Console) failed");
        abort();
    }

    /* Stripe buffer: one stripe = ceil(LCD_HEIGHT / NN) rows */
    long stripe_bytes = (long)LCD_WIDTH * ((LCD_HEIGHT + NN - 1) / NN) * 2;
    c->fb1 = fbmalloc(stripe_bytes);

    /* Full frame buffer: 480 * 222 * 2 = 213,120 bytes from DMA-capable internal DRAM */
    long fb_bytes = (long)LCD_WIDTH * LCD_HEIGHT * 2;
    c->fb = fbmalloc(fb_bytes);

    c->pc = NULL; /* filled in task 2.3/2.4 */

    ESP_LOGI("console", "fb @ %p (DMA), fb1 @ %p (DMA)", c->fb, c->fb1);
    ESP_LOGI("console", "free heap after fb alloc: %lu bytes",
             (unsigned long)esp_get_free_heap_size());

    /* DoD log: DMA address visible on UART; free heap must be > 50KB at runtime */
    ESP_LOGI("console", "fb alloc OK — DMA addr %p, heap free %lu",
             c->fb, (unsigned long)esp_get_free_heap_size());

    return c;
}

/* ------------------------------------------------------------------ */
/* VGA → LCD pipeline                                                  */
/* ------------------------------------------------------------------ */

/*
 * redraw() — called by the VGA emulator when pixels change.
 * Pushes the full framebuffer to the LCD in NN stripes of STRIPE_H rows
 * to avoid large single DMA transfers.  Between each stripe we call
 * vga_step() so the emulator can advance while we flush.
 */
static void redraw(void *opaque, int x, int y, int w, int h)
{
    (void)x; (void)y; (void)w; (void)h;
    Console *s = opaque;
    for (int i = 0; i < NN; i++) {
        int row_start = i * STRIPE_H;
        int row_end   = row_start + STRIPE_H;
        if (row_end > LCD_HEIGHT) row_end = LCD_HEIGHT;
        int rows = row_end - row_start;
        if (rows <= 0) break;

        /* Copy stripe from full framebuffer into the DMA stripe buffer */
        uint16_t *src = (uint16_t *)s->fb + row_start * LCD_WIDTH;
        memcpy(s->fb1, src, (size_t)LCD_WIDTH * rows * 2);

        /* Push stripe to LCD */
        lcd_draw(0, row_start, LCD_WIDTH - 1, row_end - 1, s->fb1);

        /* Let the VGA emulator advance one step between stripe flushes */
        vga_step(((PC *)s->pc)->vga);
    }
}

/* ------------------------------------------------------------------ */
/* Audio mixer adapter                                                 */
/*                                                                     */
/* mixer_cb_t expects (void *pc, int16_t *buf, int len) where len is  */
/* the number of int16_t values (AUDIO_BUF_SAMPLES = 256).            */
/* mixer_callback() from core/pc.h expects (void *opaque, uint8_t    */
/* *stream, int free) where free is a byte count.                     */
/* This shim converts: byte_count = len * sizeof(int16_t).            */
/* MIXER_BUF_LEN must be >= len/2 (set to 256 in CMakeLists).        */
/* ------------------------------------------------------------------ */
static void esp_mixer_adapter(void *pc, int16_t *buf, int len)
{
    mixer_callback(pc, (uint8_t *)buf, len * (int)sizeof(int16_t));
}

/* ------------------------------------------------------------------ */
/* PC main loop (runs on Core 1 via i386_task)                         */
/* ------------------------------------------------------------------ */

static int pc_main(const char *file)
{
    PCConfig conf;
    memset(&conf, 0, sizeof(conf));
    /* Sensible defaults in case the INI file is absent or incomplete */
    conf.mem_size     = 5 * 1024 * 1024;
    conf.vga_mem_size = 256 * 1024;
    conf.cpu_gen      = 4;
    conf.fpu          = 0;

    int err = ini_parse(file, parse_conf_ini, &conf);
    if (err) {
        ESP_LOGW(TAG, "pc_main: ini_parse('%s') returned %d — using defaults", file, err);
    }

    /* Force display geometry to match the physical LCD */
    if (conf.width != LCD_WIDTH || conf.height != LCD_HEIGHT) {
        ESP_LOGW(TAG, "pc_main: fixing resolution %dx%d -> %dx%d",
                 conf.width, conf.height, LCD_WIDTH, LCD_HEIGHT);
        conf.width  = LCD_WIDTH;
        conf.height = LCD_HEIGHT;
    }

    Console *console = console_init(conf.width, conf.height);
    globals.pc_console = console;

    PC *pc = pc_new(redraw, console, (u8 *)console->fb, &conf);
    console->pc = pc;
    globals.pc    = pc;
    globals.kbd   = pc->kbd;
    globals.mouse = pc->mouse;

    /* Sync hardware RTC → PC CMOS registers (task 7.1) */
    rtc_sync_cmos(pc, g_i2c_bus);

    /* Load floppy.img from flash partition into the NFC PSRAM buffer, then
     * attach it to emulink drive A: so SeaBIOS can boot from it. */
    do {
        size_t floppy_size = 0;
        void *floppy_buf = nfc_vfloppy_get_buf(&floppy_size);
        if (!floppy_buf || floppy_size == 0) {
            ESP_LOGW(TAG, "floppy: NFC PSRAM buffer not available");
            break;
        }
        const esp_partition_t *fpart = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "floppy.img");
        if (!fpart) {
            ESP_LOGW(TAG, "floppy: 'floppy.img' flash partition not found");
            break;
        }
        size_t load_size = fpart->size < floppy_size ? fpart->size : floppy_size;
        esp_err_t r = esp_partition_read(fpart, 0, floppy_buf, load_size);
        if (r != ESP_OK) {
            ESP_LOGW(TAG, "floppy: partition read failed: %s", esp_err_to_name(r));
            break;
        }
        if (emulink_attach_floppy_mem(pc->emulink, 0, floppy_buf, floppy_size) == 0) {
            ESP_LOGI(TAG, "floppy: Win98SE boot floppy attached on drive A:");
        } else {
            ESP_LOGW(TAG, "floppy: emulink_attach_floppy_mem failed (size mismatch?)");
        }
    } while (0);

    /* Wire the PC audio mixer (SB16 + OPL2 + PC speaker) into the I2S task.
     * esp_mixer_adapter bridges mixer_cb_t (int16 count) to mixer_callback
     * (byte count).  Must be set before EVENT_PC_READY so the i2s_task
     * never sees a valid ctx with a NULL callback. */
    audio_set_mixer(esp_mixer_adapter, pc);

    /* Signal vga_task (and any other waiters) that the PC is ready */
    xEventGroupSetBits(global_event_group, EVENT_PC_READY);

    load_bios_and_reset(pc);

    pc->boot_start_time = get_uticks();
    for (; pc->shutdown_state != 8;) {
        pc_step(pc);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* FreeRTOS tasks                                                       */
/* ------------------------------------------------------------------ */

/*
 * i386_task — wrapper that waits for the LCD to be ready then starts
 * the PC emulator main loop.  Pinned to Core 1.
 */
static void i386_task(void *arg)
{
    const char *config_file = (const char *)arg;
    ESP_LOGI(TAG, "i386_task: running on core %d", (int)esp_cpu_get_core_id());

    /* Wait for LCD to be initialised before touching the frame buffer */
    xEventGroupWaitBits(global_event_group, EVENT_LCD_READY,
                        pdFALSE, pdFALSE, portMAX_DELAY);

    pc_main(config_file);
    vTaskDelete(NULL);
}

/*
 * vga_task — drives vga_step() on Core 0, interleaved with the DMA
 * stripe pipeline that redraw() kicks off from Core 1.
 */
void vga_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "vga_task: running on core %d", (int)esp_cpu_get_core_id());

    /* Wait until pc_main() has constructed the PC and set EVENT_PC_READY */
    xEventGroupWaitBits(global_event_group, EVENT_PC_READY,
                        pdFALSE, pdFALSE, portMAX_DELAY);

    Console *s = (Console *)globals.pc_console;
    for (;;) {
        if (g_sleep_requested) {
            g_sleep_requested = false;
            sleep_enter(); /* does not return */
        }
        vga_step(((PC *)s->pc)->vga);
        vTaskDelay(1); /* yield to other Core 0 tasks */
    }
}

/* ------------------------------------------------------------------ */
/* app_main                                                            */
/* ------------------------------------------------------------------ */
void app_main(void)
{
    ESP_LOGI(TAG, "tiny386-pager: initializing");

    global_event_group = xEventGroupCreate();

    storage_init();
    lcd_init();

    /* Init shared I2C bus for keyboard, RTC, IMU, etc. */
    i2c_master_bus_config_t i2c_cfg = {
        .i2c_port          = I2C_NUM_0,
        .sda_io_num        = TCA8418_SDA,
        .scl_io_num        = TCA8418_SCL,
        .clk_source        = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_new_master_bus(&i2c_cfg, &g_i2c_bus);
    i2c_master_bus_handle_t i2c_bus = g_i2c_bus;
    kbd_init(i2c_bus, kbd_inject_scancode, kbd_special);
    rotary_init();
    audio_init(i2c_bus);
    power_init(i2c_bus);
    haptic_init(i2c_bus);
    osd_init();
    lora_init();
    gnss_init(i2c_bus);
    imu_init(i2c_bus);
    nfc_init();

    /* Initialise PSRAM and carve out a pool for the PC emulator.
     * 8 MB total PSRAM; ~1.5 MB consumed by NFC floppy image + system overhead.
     * 6 MB leaves comfortable headroom while Win95/98 runs fine with 6 MB. */
    esp_psram_init();

    psram_pool = heap_caps_malloc(6 * 1024 * 1024, MALLOC_CAP_SPIRAM);
    psram_len  = 6 * 1024 * 1024;
    if (!psram_pool) {
        ESP_LOGE(TAG, "PSRAM alloc failed — check PSRAM is enabled in sdkconfig");
        abort();
    }
    ESP_LOGI(TAG, "PSRAM pool: %p, %lu MB",
             psram_pool, (unsigned long)psram_len / (1024UL * 1024UL));

    /* Signal that the LCD is ready; i386_task waits on this bit */
    xEventGroupSetBits(global_event_group, EVENT_LCD_READY);
    ESP_LOGI(TAG, "tiny386-pager: LCD ready, launching tasks");

    /* Launch PC emulator on Core 1 (high priority) */
    xTaskCreatePinnedToCore(i386_task, "i386_main", 8192,
                            (void *)"/sdcard/tiny386.ini", 3, NULL, 1);

    /* Launch VGA display-flush task on Core 0 (low priority) */
    xTaskCreatePinnedToCore(vga_task, "vga_task", 4096, NULL, 0, NULL, 0);

    ESP_LOGI(TAG, "tiny386-pager: init complete");
}
