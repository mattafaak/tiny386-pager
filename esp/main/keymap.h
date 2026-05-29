/**
 * @file      keymap.h
 * @brief     TCA8418 (row, col) → XT Set-1 scancode table for the LilyGO T-LoRa Pager
 *
 * The TCA8418 keyboard controller scans up to an 8×10 key matrix.
 * A key event byte read from KEY_EVENT_A (register 0x04):
 *   bit7   = 1 pressed / 0 released
 *   bits[6:0] = 1-based keycode in row-major order
 *
 * Conversion:
 *   row = (keycode - 1) / 10
 *   col = (keycode - 1) % 10
 *
 * Physical keyboard layout (BlackBerry-style QWERTY pager keyboard, ~47 keys):
 *
 *   Row 0: Q  W  E  R  T  Y  U  I  O  P
 *   Row 1: A  S  D  F  G  H  J  K  L  BS
 *   Row 2: LSHFT  Z  X  C  V  B  N  M  .  ENTER
 *   Row 3: FN  SYM  LALT  SPACE  LCTRL  ,  UP  DOWN  LEFT  RIGHT
 *   Row 4: CALL  BACK  MENU  [none] [none] [none] [none] [none] [none] [none]
 *
 * Notes:
 *  - Row 4 cols 3-9 are unoccupied on the physical board.
 *  - The TCA8418 matrix registers (KPx_REG) must be programmed to match the
 *    actual wiring; the mapping here reflects the LilyGoLib default wiring.
 *  - "extended" = true means the XT Set-1 scancode requires an 0xE0 prefix
 *    before the make/break byte (e.g. arrow keys, right-Ctrl/Alt, etc.).
 *  - CALL is mapped to F5  (closest pager-phone equivalent; add comment in OSD).
 *  - BACK is mapped to Esc (Android-style back → closest DOS/Win9x key).
 *  - MENU is mapped to F10 (system menu in Win95; matches Windows Menu key intent).
 *  - SYM  is mapped to RightAlt/AltGr (extended 0x38) for symbol layer access.
 *  - FN   is treated as a dead modifier key: mapped to Left-Ctrl (0x1D) so that
 *    Fn+R → Ctrl+R etc. work naturally; the kbd_task Fn-combo logic overrides this.
 *
 * XT Set-1 scancode prefix for extended keys: send 0xE0 then the scancode byte.
 */

#pragma once
#include <stdint.h>
#include <stdbool.h>

/* --------------------------------------------------------------------------
 * KeymapEntry — one physical key → one XT Set-1 scancode mapping
 * -------------------------------------------------------------------------- */
typedef struct {
    uint8_t row;       /**< TCA8418 row  (0-based, derived from (keycode-1)/10) */
    uint8_t col;       /**< TCA8418 col  (0-based, derived from (keycode-1)%10) */
    uint8_t scancode;  /**< XT Set-1 make scancode byte (break = scancode | 0x80) */
    bool    extended;  /**< true → prefix scancode byte with 0xE0 on the wire    */
} KeymapEntry;

/* --------------------------------------------------------------------------
 * KEYMAP[] — complete table; ordered row-major for readability.
 *
 * XT Set-1 scancode reference (make codes; break = make | 0x80):
 *   Q=0x10 W=0x11 E=0x12 R=0x13 T=0x14 Y=0x15 U=0x16 I=0x17 O=0x18 P=0x19
 *   A=0x1E S=0x1F D=0x20 F=0x21 G=0x22 H=0x23 J=0x24 K=0x25 L=0x26
 *   Z=0x2C X=0x2D C=0x2E V=0x2F B=0x30 N=0x31 M=0x32
 *   1=0x02 2=0x03 3=0x04 4=0x05 5=0x06 6=0x07 7=0x08 8=0x09 9=0x0A 0=0x0B
 *   Enter=0x1C  Backspace=0x0E  Space=0x39  Esc=0x01
 *   LShift=0x2A  LCtrl=0x1D  LAlt=0x38  CapsLock=0x3A
 *   F1=0x3B F2=0x3C F3=0x3D F4=0x3E F5=0x3F F6=0x40 F7=0x41 F8=0x42 F9=0x43 F10=0x44
 *   Comma=0x33  Period=0x34  Semicolon=0x27  Apostrophe=0x28
 *   Extended (0xE0 prefix): Left=0x4B Right=0x4D Up=0x48 Down=0x50
 *                            RCtrl=0x1D  RAlt=0x38  Del=0x53
 * -------------------------------------------------------------------------- */
static const KeymapEntry KEYMAP[] = {
    /* ---- Row 0: QWERTYUIOP ---- */
    { 0, 0, 0x10, false },   /* Q */
    { 0, 1, 0x11, false },   /* W */
    { 0, 2, 0x12, false },   /* E */
    { 0, 3, 0x13, false },   /* R */
    { 0, 4, 0x14, false },   /* T */
    { 0, 5, 0x15, false },   /* Y */
    { 0, 6, 0x16, false },   /* U */
    { 0, 7, 0x17, false },   /* I */
    { 0, 8, 0x18, false },   /* O */
    { 0, 9, 0x19, false },   /* P */

    /* ---- Row 1: ASDFGHJKL + Backspace ---- */
    { 1, 0, 0x1E, false },   /* A */
    { 1, 1, 0x1F, false },   /* S */
    { 1, 2, 0x20, false },   /* D */
    { 1, 3, 0x21, false },   /* F */
    { 1, 4, 0x22, false },   /* G */
    { 1, 5, 0x23, false },   /* H */
    { 1, 6, 0x24, false },   /* J */
    { 1, 7, 0x25, false },   /* K */
    { 1, 8, 0x26, false },   /* L */
    { 1, 9, 0x0E, false },   /* Backspace */

    /* ---- Row 2: LShift + ZXCVBNM + Period + Enter ---- */
    { 2, 0, 0x2A, false },   /* Left Shift */
    { 2, 1, 0x2C, false },   /* Z */
    { 2, 2, 0x2D, false },   /* X */
    { 2, 3, 0x2E, false },   /* C */
    { 2, 4, 0x2F, false },   /* V */
    { 2, 5, 0x30, false },   /* B */
    { 2, 6, 0x31, false },   /* N */
    { 2, 7, 0x32, false },   /* M */
    { 2, 8, 0x34, false },   /* Period (.) — closest to pager "." key */
    { 2, 9, 0x1C, false },   /* Enter */

    /* ---- Row 3: Fn, Sym, LAlt, Space, LCtrl, Comma, Up, Down, Left, Right ---- */
    /*
     * FN key: mapped to Left Ctrl (0x1D); the kbd_task Fn-combo handler intercepts
     * Fn+key combinations (Fn+R → Ctrl+Alt+Del, etc.) before passing to i8042.
     */
    { 3, 0, 0x1D, false },   /* Fn  → Left Ctrl (modifier; combo logic in kbd_task) */
    /*
     * SYM key: mapped to Right Alt / AltGr (extended 0x38); gives access to
     * symbol overlays (@ # $ % etc.) that Windows treats as AltGr combinations.
     */
    { 3, 1, 0x38, true  },   /* Sym → Right Alt / AltGr (extended) */
    { 3, 2, 0x38, false },   /* Left Alt */
    { 3, 3, 0x39, false },   /* Space */
    /*
     * LCtrl in row 3: the pager has a dedicated Ctrl key in the bottom row.
     * XT Set-1 Left Ctrl = 0x1D (same byte as Right Ctrl extended).
     */
    { 3, 4, 0x1D, false },   /* Left Ctrl */
    { 3, 5, 0x33, false },   /* Comma (,) */
    { 3, 6, 0x48, true  },   /* Up Arrow    (extended) */
    { 3, 7, 0x50, true  },   /* Down Arrow  (extended) */
    { 3, 8, 0x4B, true  },   /* Left Arrow  (extended) */
    { 3, 9, 0x4D, true  },   /* Right Arrow (extended) */

    /* ---- Row 4: Call, Back, Menu ---- */
    /*
     * CALL: no direct XT equivalent; mapped to F5 (reasonable for phone-style
     * pager usage; the firmware OSD can relabel this key).
     */
    { 4, 0, 0x3F, false },   /* Call → F5 (closest pager-call equivalent) */
    /*
     * BACK: Android-style "back" navigates up/out; mapped to Esc which is the
     * DOS/Windows 9x equivalent for "cancel / go back".
     */
    { 4, 1, 0x01, false },   /* Back → Esc */
    /*
     * MENU: opens application/system menu; mapped to F10 which activates the
     * menu bar in Windows 9x applications and matches the pager's intent.
     */
    { 4, 2, 0x44, false },   /* Menu → F10 */
    /* Cols 3-9 of row 4 are not physically populated on the T-LoRa Pager board. */
};

/** Number of entries in KEYMAP[]. */
#define KEYMAP_SIZE  ((int)(sizeof(KEYMAP) / sizeof(KEYMAP[0])))

/* --------------------------------------------------------------------------
 * keymap_lookup — translate a (row, col) pair to an XT Set-1 scancode.
 *
 * @param  row          TCA8418 row index (0-based)
 * @param  col          TCA8418 column index (0-based)
 * @param  scancode_out pointer to receive the make scancode byte
 * @param  extended_out pointer to receive the extended-key flag
 * @return true  if a mapping was found (scancode_out and extended_out updated)
 * @return false if (row, col) is not in the table (outputs unchanged)
 *
 * Usage:
 *   uint8_t sc; bool ext;
 *   if (keymap_lookup(row, col, &sc, &ext)) {
 *       if (ext)  inject_byte(0xE0);
 *       inject_byte(pressed ? sc : (sc | 0x80));
 *   }
 * -------------------------------------------------------------------------- */
static inline bool keymap_lookup(uint8_t row, uint8_t col,
                                 uint8_t *scancode_out, bool *extended_out)
{
    for (int i = 0; i < KEYMAP_SIZE; i++) {
        if (KEYMAP[i].row == row && KEYMAP[i].col == col) {
            *scancode_out = KEYMAP[i].scancode;
            *extended_out = KEYMAP[i].extended;
            return true;
        }
    }
    return false;
}
