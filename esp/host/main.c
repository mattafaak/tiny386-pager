/*
 * tiny386-host — SDL 1.2 frontend for the tiny386 PC emulator.
 * Task 0.3: Linux/SDL host build.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/time.h>
#include <sys/mman.h>

#include "pc.h"
#include "SDL.h"

/* ── Platform HAL ─────────────────────────────────────────────────── */

uint32_t get_uticks(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint32_t)((uint64_t)tv.tv_sec * 1000000 + tv.tv_usec);
}

void *bigmalloc(size_t size)
{
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        perror("bigmalloc: mmap");
        abort();
    }
    return p;
}

void pcmalloc_init(void *ptr, long len)
{
    (void)ptr; (void)len; /* no-op on host */
}

void *pcmalloc(long size)
{
    /* On host the core uses malloc directly through pcmalloc calls
       in non-ESP paths; just delegate to malloc. */
    return malloc((size_t)size);
}

int load_rom(void *phys_mem, const char *file, uword addr, int backward)
{
    FILE *fp = fopen(file, "rb");
    if (!fp) {
        fprintf(stderr, "load_rom: open %s failed: %s\n", file, strerror(errno));
        abort();
    }
    fseek(fp, 0, SEEK_END);
    int len = (int)ftell(fp);
    fprintf(stderr, "load_rom: %s, len %d\n", file, len);
    rewind(fp);
    char *base = (char *)phys_mem;
    if (backward)
        fread(base + addr - len, 1, len, fp);
    else
        fread(base + addr, 1, len, fp);
    fclose(fp);
    return len;
}

/* ── SDL Console ──────────────────────────────────────────────────── */

typedef struct {
    int           width, height;
    SDL_Surface  *screen;
    PC           *pc;
} Console;

static Console *g_console = NULL;

static void redraw(void *opaque, int x, int y, int w, int h)
{
    Console *s = opaque;
    (void)x; (void)y; (void)w; (void)h;
    SDL_Flip(s->screen);
    SDL_PumpEvents();
}

static Console *console_init(int width, int height)
{
    Console *s = malloc(sizeof(Console));
    s->width  = width;
    s->height = height;
    s->pc     = NULL;

    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
    s->screen = SDL_SetVideoMode(width, height, BPP, SDL_SWSURFACE);
    if (!s->screen) {
        fprintf(stderr, "SDL_SetVideoMode failed: %s\n", SDL_GetError());
        exit(1);
    }
    SDL_EnableKeyRepeat(SDL_DEFAULT_REPEAT_DELAY, SDL_DEFAULT_REPEAT_INTERVAL);
    SDL_WM_SetCaption("tiny386 — Ctrl+] grab/ungrab", NULL);
    return s;
}

static void console_set_audio(Console *console)
{
    SDL_AudioSpec spec = {0};
    spec.freq     = 44100;
    spec.format   = AUDIO_S16SYS;
    spec.channels = 2;
    spec.samples  = 512;
    spec.callback = mixer_callback;
    spec.userdata = console->pc;
    if (SDL_OpenAudio(&spec, NULL) < 0) {
        fprintf(stderr, "SDL_OpenAudio failed: %s\n", SDL_GetError());
        /* non-fatal — continue without audio */
        return;
    }
    SDL_PauseAudio(0);
}

/* ── Keyboard handling ────────────────────────────────────────────── */

#define KEYCODE_MAX 127
static uint8_t key_pressed[KEYCODE_MAX + 1];

static int sdl_get_keycode(const SDL_KeyboardEvent *ev)
{
    int keycode = ev->keysym.scancode;
    int sym     = ev->keysym.sym;
    switch (sym) {
    case SDLK_UP:        return 0x67;
    case SDLK_DOWN:      return 0x6c;
    case SDLK_LEFT:      return 0x69;
    case SDLK_RIGHT:     return 0x6a;
    case SDLK_HOME:      return 0x66;
    case SDLK_END:       return 0x6b;
    case SDLK_PAGEUP:    return 0x68;
    case SDLK_PAGEDOWN:  return 0x6d;
    case SDLK_INSERT:    return 0x6e;
    case SDLK_DELETE:    return 0x6f;
    case SDLK_KP_DIVIDE: return 0x62;
    case SDLK_KP_ENTER:  return 0x60;
    case SDLK_RCTRL:     return 0x61;
    case SDLK_PAUSE:     return 0x77;
    case SDLK_PRINT:     return 0x63;
    case SDLK_RALT:      return 0x64;
    default:
        if (keycode == 0) return 0;
    }
    if (keycode < 9)
        keycode = 0;
    else if (keycode < 127 + 9)
        keycode -= 8;
    else
        keycode = 0;
    return keycode;
}

static void sdl_reset_keys(PC *pc)
{
    for (int i = 1; i <= KEYCODE_MAX; i++) {
        if (key_pressed[i]) {
            ps2_put_keycode(pc->kbd, 0, i);
            key_pressed[i] = 0;
        }
    }
}

static void sdl_handle_key_event(const SDL_KeyboardEvent *ev, PC *pc)
{
    int keycode = sdl_get_keycode(ev);
    if (keycode) {
        int keypress = (ev->type == SDL_KEYDOWN);
        if (keycode <= KEYCODE_MAX)
            key_pressed[keycode] = (uint8_t)keypress;
        ps2_put_keycode(pc->kbd, keypress, keycode);
    } else if (ev->type == SDL_KEYUP) {
        sdl_reset_keys(pc);
    }
}

static void sdl_send_mouse_event(PC *pc, int x, int y, int dz, int state,
                                 int is_absolute)
{
    int buttons = 0;
    if (state & SDL_BUTTON(SDL_BUTTON_LEFT))   buttons |= (1 << 0);
    if (state & SDL_BUTTON(SDL_BUTTON_RIGHT))  buttons |= (1 << 1);
    if (state & SDL_BUTTON(SDL_BUTTON_MIDDLE)) buttons |= (1 << 2);
    if (is_absolute) { x = 0; y = 0; }
    ps2_mouse_event(pc->mouse, x, y, dz, buttons);
}

static void sdl_handle_mouse_motion(const SDL_Event *ev, PC *pc)
{
    sdl_send_mouse_event(pc, ev->motion.xrel, ev->motion.yrel,
                         0, ev->motion.state, 0);
}

static void sdl_handle_mouse_button(const SDL_Event *ev, PC *pc)
{
    int dz = 0;
    if (ev->type == SDL_MOUSEBUTTONDOWN) {
        if (ev->button.button == SDL_BUTTON_WHEELUP)   dz = -1;
        if (ev->button.button == SDL_BUTTON_WHEELDOWN) dz =  1;
    }
    int state = SDL_GetMouseState(NULL, NULL);
    if (ev->type == SDL_MOUSEBUTTONDOWN)
        state |=  SDL_BUTTON(ev->button.button);
    else
        state &= ~SDL_BUTTON(ev->button.button);
    sdl_send_mouse_event(pc, 0, 0, dz, state, 0);
}

static void poll_events(Console *s)
{
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
        case SDL_KEYDOWN:
        case SDL_KEYUP:
            sdl_handle_key_event(&ev.key, s->pc);
            break;
        case SDL_MOUSEMOTION:
            sdl_handle_mouse_motion(&ev, s->pc);
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            sdl_handle_mouse_button(&ev, s->pc);
            break;
        case SDL_QUIT:
            exit(0);
        }
    }
}

/* ── main ─────────────────────────────────────────────────────────── */

static void print_usage(const char *prog)
{
    fprintf(stdout,
        "Usage: %s [OPTIONS] [config.ini]\n"
        "\n"
        "Options:\n"
        "  --help    Print this help and exit\n"
        "\n"
        "If no config file is given, tiny386.ini in the current directory is used.\n"
        "\n"
        "The config file is an INI file understood by the tiny386 core.\n"
        "Example keys: bios=, vga_bios=, disk0=, mem_size=, width=, height=\n",
        prog);
}

int main(int argc, char *argv[])
{
    const char *config_path = "tiny386.ini";

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        }
        config_path = argv[i];
    }

    PCConfig conf;
    memset(&conf, 0, sizeof(conf));
    /* Sensible defaults */
    conf.mem_size     = 8  * 1024 * 1024;
    conf.vga_mem_size = 256 * 1024;
    conf.width        = 720;
    conf.height       = 480;
    conf.cpu_gen      = 4;
    conf.fpu          = 0;

    int err = ini_parse(config_path, parse_conf_ini, &conf);
    if (err) {
        fprintf(stderr, "Failed to parse config '%s': error %d\n",
                config_path, err);
        return 1;
    }

    Console *console = console_init(conf.width, conf.height);
    u8 *fb = (u8 *)console->screen->pixels;
    PC *pc = pc_new(redraw, console, fb, &conf);
    console->pc = pc;
    g_console   = console;

    console_set_audio(console);
    load_bios_and_reset(pc);

    pc->boot_start_time = (int64_t)get_uticks();

    while (pc->shutdown_state != 8) {
        pc_step(pc);
        poll_events(console);
        pc_vga_step(pc);
    }

    SDL_Quit();
    return 0;
}
