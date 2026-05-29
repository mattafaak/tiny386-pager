/*
 * test_keyboard.c — Unit tests for the TCA8418 keymap scancode table (tiny386)
 *
 * Strategy:
 *   - Include keymap.h directly (header-only, no separate .c needed)
 *   - Call keymap_lookup(row, col, &sc, &ext) for every known physical key
 *   - Assert return value, scancode, and extended flag match XT Set-1 spec
 *   - Test negative case: unoccupied positions must return false
 *   - Test extended flag: arrow keys must set extended=true
 *   - Test non-extended flag: alpha keys must set extended=false
 *
 * Physical layout recap (from keymap.h):
 *   Row 0: Q(0,0) W(0,1) E(0,2) R(0,3) T(0,4) Y(0,5) U(0,6) I(0,7) O(0,8) P(0,9)
 *   Row 1: A(1,0) S(1,1) D(1,2) F(1,3) G(1,4) H(1,5) J(1,6) K(1,7) L(1,8) BS(1,9)
 *   Row 2: LSHFT(2,0) Z(2,1) X(2,2) C(2,3) V(2,4) B(2,5) N(2,6) M(2,7) .(2,8) ENTER(2,9)
 *   Row 3: FN(3,0) SYM(3,1) LALT(3,2) SPACE(3,3) LCTRL(3,4) ,(3,5)
 *          UP(3,6) DOWN(3,7) LEFT(3,8) RIGHT(3,9)
 *   Row 4: CALL(4,0) BACK(4,1) MENU(4,2)
 */

#include "test_runner.h"
#include "keymap.h"

#include <stdint.h>
#include <stdbool.h>

/* ── helper: check one key, returns 1 if lookup returned true else 0 ── */
static int check_key(uint8_t row, uint8_t col,
                     uint8_t expected_sc, bool expected_ext)
{
    uint8_t sc  = 0xFF;
    bool    ext = false;
    int     found = (int)keymap_lookup(row, col, &sc, &ext);
    ASSERT_EQ(found, 1);
    ASSERT_EQ((int)sc,  (int)expected_sc);
    ASSERT_EQ((int)ext, (int)expected_ext);
    return found;
}

/* ══════════════════════════════════════════════════════════════════════
   TEST FUNCTIONS
   ══════════════════════════════════════════════════════════════════════ */

/*
 * test_row0_qwertyuiop — Row 0: ten alpha keys Q-P
 *
 * XT Set-1: Q=0x10 W=0x11 E=0x12 R=0x13 T=0x14
 *            Y=0x15 U=0x16 I=0x17 O=0x18 P=0x19
 */
static void test_row0_qwertyuiop(void)
{
    check_key(0, 0, 0x10, false);  /* Q */
    check_key(0, 1, 0x11, false);  /* W */
    check_key(0, 2, 0x12, false);  /* E */
    check_key(0, 3, 0x13, false);  /* R */
    check_key(0, 4, 0x14, false);  /* T */
    check_key(0, 5, 0x15, false);  /* Y */
    check_key(0, 6, 0x16, false);  /* U */
    check_key(0, 7, 0x17, false);  /* I */
    check_key(0, 8, 0x18, false);  /* O */
    check_key(0, 9, 0x19, false);  /* P */
}

/*
 * test_row1_asdfghjkl_bs — Row 1: nine alpha keys A-L + Backspace
 *
 * XT Set-1: A=0x1E S=0x1F D=0x20 F=0x21 G=0x22 H=0x23
 *            J=0x24 K=0x25 L=0x26  Backspace=0x0E
 */
static void test_row1_asdfghjkl_bs(void)
{
    check_key(1, 0, 0x1E, false);  /* A */
    check_key(1, 1, 0x1F, false);  /* S */
    check_key(1, 2, 0x20, false);  /* D */
    check_key(1, 3, 0x21, false);  /* F */
    check_key(1, 4, 0x22, false);  /* G */
    check_key(1, 5, 0x23, false);  /* H */
    check_key(1, 6, 0x24, false);  /* J */
    check_key(1, 7, 0x25, false);  /* K */
    check_key(1, 8, 0x26, false);  /* L */
    check_key(1, 9, 0x0E, false);  /* Backspace */
}

/*
 * test_row2_shift_zxcvbnm_enter — Row 2: LShift, seven alpha keys Z-M,
 *                                         Period, Enter
 *
 * XT Set-1: LShift=0x2A Z=0x2C X=0x2D C=0x2E V=0x2F
 *            B=0x30 N=0x31 M=0x32  Period=0x34  Enter=0x1C
 */
static void test_row2_shift_zxcvbnm_enter(void)
{
    check_key(2, 0, 0x2A, false);  /* Left Shift */
    check_key(2, 1, 0x2C, false);  /* Z */
    check_key(2, 2, 0x2D, false);  /* X */
    check_key(2, 3, 0x2E, false);  /* C */
    check_key(2, 4, 0x2F, false);  /* V */
    check_key(2, 5, 0x30, false);  /* B */
    check_key(2, 6, 0x31, false);  /* N */
    check_key(2, 7, 0x32, false);  /* M */
    check_key(2, 8, 0x34, false);  /* Period */
    check_key(2, 9, 0x1C, false);  /* Enter */
}

/*
 * test_row3_modifiers_space_arrows — Row 3: modifier keys, Space, arrow keys
 *
 * FN→LCtrl=0x1D(non-ext), SYM→RAlt=0x38(ext), LAlt=0x38(non-ext),
 * Space=0x39, LCtrl=0x1D, Comma=0x33,
 * Up=0x48(ext), Down=0x50(ext), Left=0x4B(ext), Right=0x4D(ext)
 */
static void test_row3_modifiers_space_arrows(void)
{
    check_key(3, 0, 0x1D, false);  /* Fn → Left Ctrl */
    check_key(3, 1, 0x38, true);   /* Sym → Right Alt / AltGr (extended) */
    check_key(3, 2, 0x38, false);  /* Left Alt */
    check_key(3, 3, 0x39, false);  /* Space */
    check_key(3, 4, 0x1D, false);  /* Left Ctrl */
    check_key(3, 5, 0x33, false);  /* Comma */
    check_key(3, 6, 0x48, true);   /* Up Arrow (extended) */
    check_key(3, 7, 0x50, true);   /* Down Arrow (extended) */
    check_key(3, 8, 0x4B, true);   /* Left Arrow (extended) */
    check_key(3, 9, 0x4D, true);   /* Right Arrow (extended) */
}

/*
 * test_row4_call_back_menu — Row 4: pager-specific function keys
 *
 * CALL→F5=0x3F, BACK→Esc=0x01, MENU→F10=0x44
 */
static void test_row4_call_back_menu(void)
{
    check_key(4, 0, 0x3F, false);  /* Call → F5 */
    check_key(4, 1, 0x01, false);  /* Back → Esc */
    check_key(4, 2, 0x44, false);  /* Menu → F10 */
}

/*
 * test_lookup_returns_false_for_missing_keys — Positions that are not
 * wired on the physical board must return false.
 *
 * Verified absent positions: row 4 cols 3-9, and entirely out-of-range rows.
 */
static void test_lookup_returns_false_for_missing_keys(void)
{
    uint8_t sc  = 0xAA;
    bool    ext = true;

    /* Row 4, col 3-9 are explicitly unoccupied (comment in keymap.h) */
    ASSERT_EQ((int)keymap_lookup(4, 3, &sc, &ext), 0);
    ASSERT_EQ((int)keymap_lookup(4, 4, &sc, &ext), 0);
    ASSERT_EQ((int)keymap_lookup(4, 5, &sc, &ext), 0);
    ASSERT_EQ((int)keymap_lookup(4, 6, &sc, &ext), 0);
    ASSERT_EQ((int)keymap_lookup(4, 7, &sc, &ext), 0);
    ASSERT_EQ((int)keymap_lookup(4, 8, &sc, &ext), 0);
    ASSERT_EQ((int)keymap_lookup(4, 9, &sc, &ext), 0);

    /* Entirely out-of-range row numbers */
    ASSERT_EQ((int)keymap_lookup(5, 0, &sc, &ext), 0);
    ASSERT_EQ((int)keymap_lookup(7, 9, &sc, &ext), 0);

    /* Outputs must be left unchanged when lookup fails */
    ASSERT_EQ((int)sc,  (int)0xAA);
    ASSERT_EQ((int)ext, (int)true);
}

/*
 * test_extended_flag_arrows — Arrow keys must have extended=true.
 *
 * These keys require an 0xE0 prefix byte before the scancode on the wire.
 */
static void test_extended_flag_arrows(void)
{
    uint8_t sc;
    bool ext;

    /* Up Arrow: row 3, col 6 — extended, scancode 0x48 */
    ASSERT_EQ((int)keymap_lookup(3, 6, &sc, &ext), 1);
    ASSERT_EQ((int)ext, (int)true);
    ASSERT_EQ((int)sc,  (int)0x48);

    /* Down Arrow: row 3, col 7 — extended, scancode 0x50 */
    ASSERT_EQ((int)keymap_lookup(3, 7, &sc, &ext), 1);
    ASSERT_EQ((int)ext, (int)true);
    ASSERT_EQ((int)sc,  (int)0x50);

    /* Left Arrow: row 3, col 8 — extended, scancode 0x4B */
    ASSERT_EQ((int)keymap_lookup(3, 8, &sc, &ext), 1);
    ASSERT_EQ((int)ext, (int)true);
    ASSERT_EQ((int)sc,  (int)0x4B);

    /* Right Arrow: row 3, col 9 — extended, scancode 0x4D */
    ASSERT_EQ((int)keymap_lookup(3, 9, &sc, &ext), 1);
    ASSERT_EQ((int)ext, (int)true);
    ASSERT_EQ((int)sc,  (int)0x4D);
}

/*
 * test_nonextended_alpha — Alpha keys must have extended=false.
 *
 * Spot-check A(1,0), Q(0,0), Z(2,1), Space(3,3).
 */
static void test_nonextended_alpha(void)
{
    uint8_t sc;
    bool ext;

    /* A: row 1, col 0 — non-extended, scancode 0x1E */
    ASSERT_EQ((int)keymap_lookup(1, 0, &sc, &ext), 1);
    ASSERT_EQ((int)ext, (int)false);
    ASSERT_EQ((int)sc,  (int)0x1E);

    /* Q: row 0, col 0 — non-extended, scancode 0x10 */
    ASSERT_EQ((int)keymap_lookup(0, 0, &sc, &ext), 1);
    ASSERT_EQ((int)ext, (int)false);
    ASSERT_EQ((int)sc,  (int)0x10);

    /* Z: row 2, col 1 — non-extended, scancode 0x2C */
    ASSERT_EQ((int)keymap_lookup(2, 1, &sc, &ext), 1);
    ASSERT_EQ((int)ext, (int)false);
    ASSERT_EQ((int)sc,  (int)0x2C);

    /* Space: row 3, col 3 — non-extended, scancode 0x39 */
    ASSERT_EQ((int)keymap_lookup(3, 3, &sc, &ext), 1);
    ASSERT_EQ((int)ext, (int)false);
    ASSERT_EQ((int)sc,  (int)0x39);
}

/*
 * test_keymap_size — KEYMAP_SIZE must equal the expected number of entries (43).
 */
static void test_keymap_size(void)
{
    ASSERT_EQ(KEYMAP_SIZE, 43);
}

/*
 * test_break_codes — break code (make | 0x80) must not collide with
 *                    any make code in the table (sanity / range check).
 *
 * All XT Set-1 make codes are < 0x80, so (sc | 0x80) differs from sc.
 */
static void test_break_codes(void)
{
    for (int i = 0; i < KEYMAP_SIZE; i++) {
        uint8_t sc = KEYMAP[i].scancode;
        /* make code must be < 0x80 so the break bit is meaningful */
        ASSERT_NE((int)(sc & 0x80), (int)0x80);
        /* break code = sc | 0x80 must differ from make code */
        ASSERT_NE((int)(sc | 0x80), (int)sc);
    }
}

/* ══════════════════════════════════════════════════════════════════════
   main
   ══════════════════════════════════════════════════════════════════════ */

int main(void)
{
    test_row0_qwertyuiop();
    test_row1_asdfghjkl_bs();
    test_row2_shift_zxcvbnm_enter();
    test_row3_modifiers_space_arrows();
    test_row4_call_back_menu();
    test_lookup_returns_false_for_missing_keys();
    test_extended_flag_arrows();
    test_nonextended_alpha();
    test_keymap_size();
    test_break_codes();

    TEST_SUMMARY();
}
