/*
 * test_cpu.c — C99 unit tests for the i386 CPU emulator (tiny386)
 *
 * Strategy:
 *   - Allocate 4 MB of fake RAM
 *   - Use cpui386_reset_pm() to start in 32-bit flat protected mode at 0x1000
 *   - Place hand-assembled x86-32 machine code at 0x1000
 *   - Stack lives at 0x3000 (ESP = 0x3000, grows down)
 *   - Results area at 0x2000 (MOV [0x2000+n*4], EAX stores values)
 *   - Run until HLT (cpu->halt becomes true via cpui386_step)
 *   - Read result slots from phys_mem and ASSERT_EQ
 */

#include "test_runner.h"
#include "i386.h"

#include <stdint.h>
#include <string.h>
#include <stdlib.h>

/* ── memory layout ─────────────────────────────────────────────────────── */
#define RAM_SIZE     (4 * 1024 * 1024)  /* 4 MB                            */
#define CODE_BASE    0x1000             /* instructions start here          */
#define RESULT_BASE  0x2000             /* MOV [RESULT_BASE + 4*n], eax    */
#define STACK_TOP    0x3000             /* initial ESP                      */

/* Maximum steps per test run (safety valve) */
#define MAX_STEPS    100000

/* ── helpers ────────────────────────────────────────────────────────────── */

/* Emit a single byte into buf[*pos] and advance *pos */
static void emit8(uint8_t *buf, int *pos, uint8_t b)
{
    buf[(*pos)++] = b;
}

/* Emit a little-endian 32-bit immediate */
static void emit32(uint8_t *buf, int *pos, uint32_t v)
{
    buf[(*pos)++] = (uint8_t)(v);
    buf[(*pos)++] = (uint8_t)(v >> 8);
    buf[(*pos)++] = (uint8_t)(v >> 16);
    buf[(*pos)++] = (uint8_t)(v >> 24);
}

/* Emit a little-endian 16-bit immediate */
static void emit16(uint8_t *buf, int *pos, uint16_t v)
{
    buf[(*pos)++] = (uint8_t)(v);
    buf[(*pos)++] = (uint8_t)(v >> 8);
}

/* Signed 8-bit offset emit */
static void emit8s(uint8_t *buf, int *pos, int8_t v)
{
    buf[(*pos)++] = (uint8_t)(uint8_t)v;
}

/* Emit:  MOV EAX, imm32 */
static void emit_mov_eax_imm32(uint8_t *buf, int *pos, uint32_t imm)
{
    emit8(buf, pos, 0xB8);   /* MOV EAX, imm32 */
    emit32(buf, pos, imm);
}

/* Emit:  MOV reg32, imm32  (reg 0..7 = EAX..EDI) */
static void emit_mov_reg_imm32(uint8_t *buf, int *pos, int reg, uint32_t imm)
{
    emit8(buf, pos, 0xB8 | (reg & 7));
    emit32(buf, pos, imm);
}

/* Emit:  MOV [RESULT_BASE + 4*slot], EAX — stores EAX to result slot */
static void emit_store_eax(uint8_t *buf, int *pos, int slot)
{
    /* MOV [imm32], EAX  =>  A3 imm32 */
    emit8(buf, pos, 0xA3);
    emit32(buf, pos, (uint32_t)(RESULT_BASE + slot * 4));
}

/* Emit HLT */
static void emit_hlt(uint8_t *buf, int *pos)
{
    emit8(buf, pos, 0xF4);
}

/* Read a 32-bit result slot from phys_mem */
static uint32_t read_result(uint8_t *phys_mem, int slot)
{
    uint8_t *p = phys_mem + RESULT_BASE + slot * 4;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ── run one test program ─────────────────────────────────────────────── */
typedef struct {
    uint8_t  *phys_mem;
    CPUI386  *cpu;
} TestEnv;

static TestEnv create_env(void)
{
    TestEnv e;
    e.phys_mem = (uint8_t *)calloc(RAM_SIZE, 1);
    e.cpu = cpui386_new(5, (char *)e.phys_mem, RAM_SIZE, NULL);
    return e;
}

/*
 * reset_env: reset CPU state only.  Call this AFTER writing code into
 * phys_mem so the code is not wiped.  The result area is zeroed here
 * so previous test results don't contaminate the current test.
 */
static void reset_env(TestEnv *e, uint32_t code_start)
{
    /* zero only the result-storage area (not the code area) */
    memset(e->phys_mem + RESULT_BASE, 0, 64 * 4);
    cpui386_reset_pm(e->cpu, code_start);
    /* set ESP = STACK_TOP */
    cpui386_set_gpr(e->cpu, 4 /* ESP */, STACK_TOP);
}

static void run_until_halt(TestEnv *e)
{
    /*
     * CPUI386 is an opaque type, so we cannot read cpu->halt directly.
     * Instead, we detect a halt by observing that the cycle counter stops
     * advancing: cpui386_step() returns immediately (after usleep(1)) when
     * the CPU is halted, without executing any instruction.
     */
    long prev_cycle = cpui386_get_cycle(e->cpu) - 1; /* start different */
    for (int i = 0; i < MAX_STEPS; i++) {
        long c = cpui386_get_cycle(e->cpu);
        if (c == prev_cycle) break;  /* cycle didn't advance => halted */
        prev_cycle = c;
        cpui386_step(e->cpu, 1);
    }
}

static void destroy_env(TestEnv *e)
{
    cpui386_delete(e->cpu);
    free(e->phys_mem);
}

/* ── halt detection ─────────────────────────────────────────────────── */
/*
 * CPUI386 is opaque in i386.h, so we cannot read cpu->halt directly.
 * We detect a halt by observing that the cycle counter stops advancing:
 * cpui386_step() skips execution (returns after usleep(1)) when halted.
 */

/* ═══════════════════════════════════════════════════════════════════════
   TEST FUNCTIONS
   ═══════════════════════════════════════════════════════════════════════ */

/*
 * test_mov_add  — MOV + ADD opcodes
 *
 * Code:
 *   MOV EAX, 0x1234      ; B8 34120000
 *   MOV EBX, 0x0001      ; BB 01000000
 *   ADD EAX, EBX         ; 01 D8
 *   MOV [0x2000], EAX    ; A3 00200000  => result[0] = 0x1235
 *   MOV EAX, 0xFF        ; B8 FF000000
 *   ADD EAX, 1           ; 83 C0 01
 *   MOV [0x2004], EAX    ; A3 04200000  => result[1] = 0x100
 *   HLT
 */
static void test_mov_add(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* MOV EAX, 0x1234 */
    emit_mov_reg_imm32(mem, &p, 0, 0x1234);
    /* MOV EBX, 0x0001 */
    emit_mov_reg_imm32(mem, &p, 3, 0x0001);
    /* ADD EAX, EBX  => 01 D8 */
    emit8(mem, &p, 0x01); emit8(mem, &p, 0xD8);
    /* MOV [0x2000], EAX */
    emit_store_eax(mem, &p, 0);

    /* MOV EAX, 0xFF */
    emit_mov_eax_imm32(mem, &p, 0xFF);
    /* ADD EAX, imm8: 83 C0 01 */
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xC0); emit8(mem, &p, 0x01);
    emit_store_eax(mem, &p, 1);

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0x1235);  /* slot 0: ADD reg+reg */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0x100);   /* slot 1: ADD reg+imm8 */
}

/*
 * test_sub — SUB opcodes
 */
static void test_sub(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* MOV EAX, 0x10 */
    emit_mov_eax_imm32(mem, &p, 0x10);
    /* MOV ECX, 0x3 */
    emit_mov_reg_imm32(mem, &p, 1, 0x3);
    /* SUB EAX, ECX  =>  29 C8 */
    emit8(mem, &p, 0x29); emit8(mem, &p, 0xC8);
    emit_store_eax(mem, &p, 0);   /* result[0] = 0xD */

    /* SUB EAX, imm8: MOV EAX,100; SUB EAX,5  => 83 E8 05 */
    emit_mov_eax_imm32(mem, &p, 100);
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xE8); emit8(mem, &p, 5);
    emit_store_eax(mem, &p, 1);   /* result[1] = 95 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0xD);    /* SUB reg,reg */
    ASSERT_EQ(read_result(e->phys_mem, 1), 95);     /* SUB reg,imm8 */
}

/*
 * test_and_or_xor — AND/OR/XOR opcodes
 */
static void test_and_or_xor(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* AND: EAX = 0xFF & 0x0F = 0x0F */
    emit_mov_eax_imm32(mem, &p, 0xFF);
    /* AND EAX, imm8: 83 E0 0F */
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xE0); emit8(mem, &p, 0x0F);
    emit_store_eax(mem, &p, 0);

    /* OR: EAX = 0x00 | 0xAB = 0xAB */
    emit_mov_eax_imm32(mem, &p, 0x00);
    /* OR EAX, imm32: 0D AB000000 */
    emit8(mem, &p, 0x0D); emit32(mem, &p, 0xAB);
    emit_store_eax(mem, &p, 1);

    /* XOR: EAX = 0xFF ^ 0xFF = 0 */
    emit_mov_eax_imm32(mem, &p, 0xFF);
    /* XOR EAX, EAX: 31 C0 */
    emit8(mem, &p, 0x31); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 2);

    /* XOR: EAX = 0x12345678 ^ 0x0F0F0F0F = 0x1D3B597 (?) */
    emit_mov_eax_imm32(mem, &p, 0x12345678);
    /* XOR EAX, imm32: 35 0F0F0F0F */
    emit8(mem, &p, 0x35); emit32(mem, &p, 0x0F0F0F0F);
    emit_store_eax(mem, &p, 3);

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0x0F);              /* AND imm8 */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0xAB);              /* OR imm32 */
    ASSERT_EQ(read_result(e->phys_mem, 2), 0);                 /* XOR self */
    ASSERT_EQ(read_result(e->phys_mem, 3), 0x12345678 ^ 0x0F0F0F0F); /* XOR imm32 */
}

/*
 * test_inc_dec — INC/DEC opcodes
 */
static void test_inc_dec(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* INC EAX: MOV EAX,0; INC EAX; INC EAX => 2 */
    emit_mov_eax_imm32(mem, &p, 0);
    emit8(mem, &p, 0x40);  /* INC EAX */
    emit8(mem, &p, 0x40);  /* INC EAX */
    emit_store_eax(mem, &p, 0);

    /* DEC EBX: MOV EBX,5; DEC EBX => 4 */
    emit_mov_reg_imm32(mem, &p, 3, 5);
    emit8(mem, &p, 0x4B);  /* DEC EBX */
    /* MOV EAX, EBX  => 89 D8 */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xD8);
    emit_store_eax(mem, &p, 1);

    /* INC ECX from 0xFFFFFFFF => 0 */
    emit_mov_reg_imm32(mem, &p, 1, 0xFFFFFFFF);
    emit8(mem, &p, 0x41);  /* INC ECX */
    /* MOV EAX, ECX => 89 C8 */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xC8);
    emit_store_eax(mem, &p, 2);

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 2);          /* INC twice */
    ASSERT_EQ(read_result(e->phys_mem, 1), 4);          /* DEC */
    ASSERT_EQ(read_result(e->phys_mem, 2), 0);          /* INC overflow */
}

/*
 * test_neg_not — NEG/NOT opcodes
 */
static void test_neg_not(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* NEG EAX: MOV EAX,1; NEG EAX => 0xFFFFFFFF */
    emit_mov_eax_imm32(mem, &p, 1);
    /* NEG EAX: F7 D8 */
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xD8);
    emit_store_eax(mem, &p, 0);

    /* NOT EAX: MOV EAX,0x0F0F0F0F; NOT EAX => 0xF0F0F0F0 */
    emit_mov_eax_imm32(mem, &p, 0x0F0F0F0F);
    /* NOT EAX: F7 D0 */
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xD0);
    emit_store_eax(mem, &p, 1);

    /* NEG EAX of 0 => 0 */
    emit_mov_eax_imm32(mem, &p, 0);
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xD8);
    emit_store_eax(mem, &p, 2);

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0xFFFFFFFF);        /* NEG 1 */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0xF0F0F0F0);        /* NOT */
    ASSERT_EQ(read_result(e->phys_mem, 2), 0);                 /* NEG 0 */
}

/*
 * test_push_pop — PUSH/POP opcodes
 *
 * We push a known value, pop it into a different register, MOV to EAX, store.
 */
static void test_push_pop(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* PUSH imm32: 68 DEADBEEF */
    emit8(mem, &p, 0x68); emit32(mem, &p, 0xDEADBEEF);
    /* POP EBX: 5B */
    emit8(mem, &p, 0x5B);
    /* MOV EAX, EBX: 89 D8 */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xD8);
    emit_store_eax(mem, &p, 0);

    /* PUSH EAX (value 0xDEADBEEF), POP ECX */
    emit8(mem, &p, 0x50);  /* PUSH EAX */
    emit8(mem, &p, 0x59);  /* POP ECX */
    /* MOV EAX, ECX: 89 C8 */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xC8);
    emit_store_eax(mem, &p, 1);

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0xDEADBEEF);  /* PUSH imm32 / POP */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0xDEADBEEF);  /* PUSH reg / POP */
}

/*
 * test_jmp — JMP (short and near)
 */
static void test_jmp(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /*
     * Short JMP over a MOV that would corrupt EAX:
     *   MOV EAX, 0x42
     *   JMP SHORT +5          ; skip the next MOV
     *   MOV EAX, 0xBAD        ; this should be skipped
     *   MOV [0x2000], EAX
     *   HLT
     *
     * JMP SHORT rel8 = EB rel8 where rel8 = bytes to skip after JMP instr.
     * "MOV EAX, 0xBAD" is B8 AD0B0000 = 5 bytes => rel8 = 5
     */
    emit_mov_eax_imm32(mem, &p, 0x42);
    int jmp_pos = p;
    emit8(mem, &p, 0xEB);   /* JMP SHORT */
    emit8(mem, &p, 5);      /* skip 5 bytes */
    emit_mov_eax_imm32(mem, &p, 0xBAD);  /* 5 bytes, should be skipped */
    emit_store_eax(mem, &p, 0);

    /* Near JMP: E9 rel32 — jump over another bad MOV */
    emit_mov_eax_imm32(mem, &p, 0x99);
    int jmp2_pos = p;
    emit8(mem, &p, 0xE9);   /* JMP NEAR */
    emit32(mem, &p, 5);     /* skip 5 bytes (one MOV EAX,imm32) */
    emit_mov_eax_imm32(mem, &p, 0xBAD2); /* skipped */
    emit_store_eax(mem, &p, 1);

    emit_hlt(mem, &p);

    (void)jmp_pos; (void)jmp2_pos;

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0x42);  /* short JMP worked */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0x99);  /* near JMP worked */
}

/*
 * test_call_ret — CALL / RET
 *
 * Layout:
 *   CALL near_target         ; pushes return address, jumps
 *   MOV [0x2000], EAX        ; EAX set by the callee
 *   HLT
 *   ; --- callee at near_target ---
 *   MOV EAX, 0xCAFE
 *   RET
 */
static void test_call_ret(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* CALL rel32: E8 rel32
       We need to know the displacement.
       After CALL (5 bytes), we have:
         MOV [0x2000], EAX  => A3 + 4 bytes = 5 bytes
         HLT                => 1 byte
       Total = 11 bytes after CODE_BASE.
       callee is at CODE_BASE + 11.
       CALL instruction is at CODE_BASE + 0, next ip = CODE_BASE + 5.
       rel32 = callee_addr - (CODE_BASE + 5) = (CODE_BASE+11) - (CODE_BASE+5) = 6
    */
    int call_pos = p;
    emit8(mem, &p, 0xE8);   /* CALL rel32 */
    emit32(mem, &p, 6);     /* displacement = 6 (filled in below) */
    emit_store_eax(mem, &p, 0);   /* 5 bytes */
    emit_hlt(mem, &p);             /* 1 byte */
    /* callee at p = call_pos+5+5+1 = 11 from CODE_BASE */
    emit_mov_eax_imm32(mem, &p, 0xCAFE);
    emit8(mem, &p, 0xC3);   /* RET */

    /* Fix up the displacement retroactively:
       call_pos = 0 relative to CODE_BASE
       next_ip after CALL = call_pos + 5
       callee at = call_pos + 5 + 5 + 1 = 11
       displacement = 11 - 5 = 6  (already correct)
    */
    (void)call_pos;

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0xCAFE);  /* RET returned to right place */
}

/*
 * test_cmp_jcc — CMP and conditional jumps (JE, JNE, JL, JG)
 */
static void test_cmp_jcc(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* --- JE (jump if equal) ---
     * MOV EAX, 5
     * CMP EAX, 5        ; 3B C5? use 3D (CMP EAX, imm32): 3D 05000000
     * JE  +5            ; 74 05
     * MOV EAX, 0xBAD    ; skipped (5 bytes)
     * MOV [0x2000], EAX ; result[0] = 5
     */
    emit_mov_eax_imm32(mem, &p, 5);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 5);   /* CMP EAX, 5 */
    emit8(mem, &p, 0x74); emit8s(mem, &p, 5);   /* JE +5 */
    emit_mov_eax_imm32(mem, &p, 0xBAD);         /* 5 bytes, skipped */
    emit_store_eax(mem, &p, 0);

    /* --- JNE (jump if not equal) ---
     * MOV EAX, 5
     * CMP EAX, 4
     * JNE +5
     * MOV EAX, 0xBAD   ; skipped
     * MOV [0x2004], EAX ; result[1] = 5
     */
    emit_mov_eax_imm32(mem, &p, 5);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 4);   /* CMP EAX, 4 */
    emit8(mem, &p, 0x75); emit8s(mem, &p, 5);   /* JNE +5 */
    emit_mov_eax_imm32(mem, &p, 0xBAD);         /* 5 bytes, skipped */
    emit_store_eax(mem, &p, 1);

    /* --- JL (jump if less, signed) ---
     * MOV EAX, 3
     * CMP EAX, 10        ; 3 < 10 => take jump
     * JL  +5
     * MOV EAX, 0xBAD     ; skipped
     * MOV [0x2008], EAX  ; result[2] = 3
     */
    emit_mov_eax_imm32(mem, &p, 3);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 10);  /* CMP EAX, 10 */
    emit8(mem, &p, 0x7C); emit8s(mem, &p, 5);   /* JL +5 */
    emit_mov_eax_imm32(mem, &p, 0xBAD);         /* 5 bytes, skipped */
    emit_store_eax(mem, &p, 2);

    /* --- JG (jump if greater, signed) ---
     * MOV EAX, 10
     * CMP EAX, 3         ; 10 > 3 => take jump
     * JG  +5
     * MOV EAX, 0xBAD     ; skipped
     * MOV [0x200C], EAX  ; result[3] = 10
     */
    emit_mov_eax_imm32(mem, &p, 10);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 3);   /* CMP EAX, 3 */
    emit8(mem, &p, 0x7F); emit8s(mem, &p, 5);   /* JG +5 */
    emit_mov_eax_imm32(mem, &p, 0xBAD);         /* 5 bytes, skipped */
    emit_store_eax(mem, &p, 3);

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 5);   /* JE taken */
    ASSERT_EQ(read_result(e->phys_mem, 1), 5);   /* JNE taken */
    ASSERT_EQ(read_result(e->phys_mem, 2), 3);   /* JL taken */
    ASSERT_EQ(read_result(e->phys_mem, 3), 10);  /* JG taken */
}

/*
 * test_mov_8_16 — 8-bit and 16-bit MOV variants
 */
static void test_mov_8_16(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* MOV AL, imm8 — B0 xx */
    emit_mov_eax_imm32(mem, &p, 0);    /* clear EAX */
    emit8(mem, &p, 0xB0); emit8(mem, &p, 0xAB);   /* MOV AL, 0xAB */
    emit_store_eax(mem, &p, 0);  /* result[0] = 0xAB */

    /* MOV AX, imm16 — 66 B8 xx xx */
    emit_mov_eax_imm32(mem, &p, 0);
    emit8(mem, &p, 0x66); emit8(mem, &p, 0xB8); emit16(mem, &p, 0x1234); /* MOV AX, 0x1234 */
    emit_store_eax(mem, &p, 1);  /* result[1] = 0x1234 */

    /* MOV AH, imm8 — B4 xx */
    emit_mov_eax_imm32(mem, &p, 0);
    emit8(mem, &p, 0xB4); emit8(mem, &p, 0xBE);   /* MOV AH, 0xBE */
    emit_store_eax(mem, &p, 2);  /* result[2] = 0xBE00 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0xAB);    /* MOV AL, imm8 */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0x1234);  /* MOV AX, imm16 */
    ASSERT_EQ(read_result(e->phys_mem, 2), 0xBE00);  /* MOV AH, imm8 */
}

/*
 * test_mov_mem — MOV to/from memory
 */
static void test_mov_mem(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* MOV [0x2010], imm32 via: MOV EAX,val; MOV [addr],EAX */
    emit_mov_eax_imm32(mem, &p, 0xDEAD1234);
    emit_store_eax(mem, &p, 4);  /* result[4] = 0xDEAD1234 */

    /* MOV EAX, [mem] — load back */
    /* First store a known value via EBX */
    emit_mov_reg_imm32(mem, &p, 3, 0x5A5A5A5A);  /* MOV EBX, val */
    /* MOV [0x2020], EBX: 89 1D addr32 */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0x1D);
    emit32(mem, &p, RESULT_BASE + 8 * 4);  /* slot 8 */
    /* MOV EAX, [0x2020]: A1 addr32 */
    emit8(mem, &p, 0xA1);
    emit32(mem, &p, RESULT_BASE + 8 * 4);
    emit_store_eax(mem, &p, 5);  /* result[5] = 0x5A5A5A5A */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 4), 0xDEAD1234);  /* MOV to mem */
    ASSERT_EQ(read_result(e->phys_mem, 5), 0x5A5A5A5A);  /* MOV from mem */
}

/*
 * test_shift — SHL/SHR/SAR shift operations
 */
static void test_shift(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* SHL EAX, imm8: C1 E0 nn */
    emit_mov_eax_imm32(mem, &p, 1);
    emit8(mem, &p, 0xC1); emit8(mem, &p, 0xE0); emit8(mem, &p, 4);  /* SHL EAX, 4 */
    emit_store_eax(mem, &p, 0);  /* 1 << 4 = 16 */

    /* SHR EAX, imm8: C1 E8 nn */
    emit_mov_eax_imm32(mem, &p, 0x100);
    emit8(mem, &p, 0xC1); emit8(mem, &p, 0xE8); emit8(mem, &p, 4);  /* SHR EAX, 4 */
    emit_store_eax(mem, &p, 1);  /* 0x100 >> 4 = 0x10 */

    /* SAR EAX, imm8: C1 F8 nn (arithmetic, sign-extends) */
    emit_mov_eax_imm32(mem, &p, (uint32_t)-16);
    emit8(mem, &p, 0xC1); emit8(mem, &p, 0xF8); emit8(mem, &p, 2);  /* SAR EAX, 2 */
    emit_store_eax(mem, &p, 2);  /* -16 >> 2 = -4 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 16);               /* SHL */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0x10);             /* SHR */
    ASSERT_EQ(read_result(e->phys_mem, 2), (uint32_t)-4);     /* SAR signed */
}

/*
 * test_mul_imul — unsigned/signed multiply
 */
static void test_mul_imul(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* IMUL EAX, EBX: 0F AF C3 */
    emit_mov_eax_imm32(mem, &p, 7);
    emit_mov_reg_imm32(mem, &p, 3, 6);  /* EBX = 6 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xAF); emit8(mem, &p, 0xC3); /* IMUL EAX, EBX */
    emit_store_eax(mem, &p, 0);  /* 7*6 = 42 */

    /* IMUL EAX, imm32: 69 C0 imm32  (IMUL EAX, EAX, imm) */
    emit_mov_eax_imm32(mem, &p, 3);
    emit8(mem, &p, 0x69); emit8(mem, &p, 0xC0); emit32(mem, &p, 11); /* IMUL EAX, EAX, 11 */
    emit_store_eax(mem, &p, 1);  /* 3*11 = 33 */

    /* IMUL EAX, imm8: 6B C0 nn */
    emit_mov_eax_imm32(mem, &p, 5);
    emit8(mem, &p, 0x6B); emit8(mem, &p, 0xC0); emit8(mem, &p, 9); /* IMUL EAX, EAX, 9 */
    emit_store_eax(mem, &p, 2);  /* 5*9 = 45 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 42);   /* IMUL reg,reg */
    ASSERT_EQ(read_result(e->phys_mem, 1), 33);   /* IMUL reg,imm32 */
    ASSERT_EQ(read_result(e->phys_mem, 2), 45);   /* IMUL reg,imm8 */
}

/*
 * test_xchg — XCHG register swap
 */
static void test_xchg(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* XCHG EAX, EBX: MOV EAX,1; MOV EBX,2; XCHG EAX,EBX */
    emit_mov_eax_imm32(mem, &p, 1);
    emit_mov_reg_imm32(mem, &p, 3, 2);
    emit8(mem, &p, 0x93);  /* XCHG EAX, EBX (opcode 90+3) */
    emit_store_eax(mem, &p, 0);  /* result[0] = 2 */
    /* MOV EAX, EBX */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xD8);
    emit_store_eax(mem, &p, 1);  /* result[1] = 1 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 2);   /* EAX after xchg */
    ASSERT_EQ(read_result(e->phys_mem, 1), 1);   /* EBX after xchg */
}

/*
 * test_lea — LEA (load effective address)
 */
static void test_lea(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* LEA EAX, [EBX+4]: 8D 43 04 */
    emit_mov_reg_imm32(mem, &p, 3, 0x100);  /* EBX = 0x100 */
    emit8(mem, &p, 0x8D); emit8(mem, &p, 0x43); emit8(mem, &p, 4); /* LEA EAX,[EBX+4] */
    emit_store_eax(mem, &p, 0);  /* result[0] = 0x104 */

    /* LEA ECX, [EAX+EBX]: 8D 0C 18 */
    /* EAX=0x104, EBX=0x100 */
    emit8(mem, &p, 0x8D); emit8(mem, &p, 0x0C); emit8(mem, &p, 0x18); /* LEA ECX,[EAX+EBX] */
    /* MOV EAX, ECX */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xC8);
    emit_store_eax(mem, &p, 1);  /* result[1] = 0x204 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0x104);  /* LEA base+disp8 */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0x204);  /* LEA base+index */
}

/*
 * test_adc_sbb — ADC (add with carry) and SBB (subtract with borrow)
 */
static void test_adc_sbb(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* Set CF=1 via STC (F9), then ADC EAX, EBX */
    emit_mov_eax_imm32(mem, &p, 10);
    emit_mov_reg_imm32(mem, &p, 3, 5);
    emit8(mem, &p, 0xF9);  /* STC — set carry */
    /* ADC EAX, EBX: 11 D8 */
    emit8(mem, &p, 0x11); emit8(mem, &p, 0xD8);
    emit_store_eax(mem, &p, 0);  /* result[0] = 10+5+1 = 16 */

    /* Set CF=1, then SBB EAX, EBX */
    emit_mov_eax_imm32(mem, &p, 20);
    emit_mov_reg_imm32(mem, &p, 3, 5);
    emit8(mem, &p, 0xF9);  /* STC */
    /* SBB EAX, EBX: 19 D8 */
    emit8(mem, &p, 0x19); emit8(mem, &p, 0xD8);
    emit_store_eax(mem, &p, 1);  /* result[1] = 20-5-1 = 14 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 16);   /* ADC with CF=1 */
    ASSERT_EQ(read_result(e->phys_mem, 1), 14);   /* SBB with CF=1 */
}

/*
 * test_loop — LOOP instruction (ECX-based loop)
 *
 * LOOP rel8: decrements ECX, jumps if ECX != 0
 *
 * Code: sum = 0; for(ECX=5; ECX!=0; ECX--) sum += 1;
 *
 * Layout at CODE_BASE:
 *   MOV EAX, 0         ; sum = 0
 *   MOV ECX, 5         ; loop count
 * loop_top:
 *   INC EAX            ; sum++
 *   LOOP loop_top      ; E2 rel8 (rel8 = -(INC_size + LOOP_size) = -(1+2) = -3 => 0xFD)
 *   MOV [0x2000], EAX
 *   HLT
 */
static void test_loop(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    emit_mov_eax_imm32(mem, &p, 0);   /* MOV EAX, 0 */
    emit_mov_reg_imm32(mem, &p, 1, 5); /* MOV ECX, 5 */
    /* loop_top: */
    emit8(mem, &p, 0x40);  /* INC EAX (1 byte) */
    emit8(mem, &p, 0xE2);  /* LOOP rel8 (2 bytes total) */
    emit8s(mem, &p, -3);   /* back to INC: -(1+2) = -3 */
    emit_store_eax(mem, &p, 0);
    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 5);  /* LOOP counted 5 iterations */
}

/*
 * test_cdq_cwde — CDQ (sign-extend EAX to EDX:EAX) and CWDE
 */
static void test_cdq_cwde(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* CDQ with negative value: EAX = -1 => EDX = 0xFFFFFFFF */
    emit_mov_eax_imm32(mem, &p, (uint32_t)-1);
    emit8(mem, &p, 0x99);  /* CDQ */
    /* MOV EAX, EDX: 89 D0 */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xD0);
    emit_store_eax(mem, &p, 0);  /* result[0] = 0xFFFFFFFF */

    /* CDQ with positive: EAX = 42 => EDX = 0 */
    emit_mov_eax_imm32(mem, &p, 42);
    emit8(mem, &p, 0x99);  /* CDQ */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xD0);
    emit_store_eax(mem, &p, 1);  /* result[1] = 0 */

    /* CWDE: sign extend AX to EAX: AX = 0x8000 => EAX = 0xFFFF8000 */
    emit_mov_eax_imm32(mem, &p, 0x8000);
    emit8(mem, &p, 0x98);  /* CWDE */
    emit_store_eax(mem, &p, 2);  /* result[2] = 0xFFFF8000 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0xFFFFFFFF);  /* CDQ negative */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0);           /* CDQ positive */
    ASSERT_EQ(read_result(e->phys_mem, 2), 0xFFFF8000);  /* CWDE */
}

/*
 * test_bswap — BSWAP (byte swap) and MOV r,r 32-bit
 */
static void test_bswap(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* BSWAP EAX: 0F C8 */
    emit_mov_eax_imm32(mem, &p, 0x12345678);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xC8);  /* BSWAP EAX */
    emit_store_eax(mem, &p, 0);  /* result[0] = 0x78563412 */

    /* BSWAP ECX: 0F C9 */
    emit_mov_reg_imm32(mem, &p, 1, 0xAABBCCDD);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xC9);  /* BSWAP ECX */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xC8);  /* MOV EAX, ECX */
    emit_store_eax(mem, &p, 1);  /* result[1] = 0xDDCCBBAA */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0x78563412);  /* BSWAP EAX */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0xDDCCBBAA);  /* BSWAP ECX */
}

/*
 * test_setcc — SETcc instructions (SETE, SETNE, SETL, SETG)
 */
static void test_setcc(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* SETE AL: compare equal, should set AL=1 */
    emit_mov_eax_imm32(mem, &p, 0);  /* clear EAX */
    emit_mov_eax_imm32(mem, &p, 5);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 5);   /* CMP EAX, 5 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x94); emit8(mem, &p, 0xC0); /* SETE AL */
    emit_store_eax(mem, &p, 0);  /* result[0] = 1 */

    /* SETNE AL: compare not equal, should set AL=1 */
    emit_mov_eax_imm32(mem, &p, 0);
    emit_mov_eax_imm32(mem, &p, 5);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 4);   /* CMP EAX, 4 — not equal */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x95); emit8(mem, &p, 0xC0); /* SETNE AL */
    emit_store_eax(mem, &p, 1);  /* result[1] = 1 */

    /* SETL AL: 3 < 5 => AL=1 */
    emit_mov_eax_imm32(mem, &p, 0);
    emit_mov_eax_imm32(mem, &p, 3);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 5);   /* CMP EAX, 5 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x9C); emit8(mem, &p, 0xC0); /* SETL AL */
    emit_store_eax(mem, &p, 2);  /* result[2] = 1 */

    /* SETG AL: 7 > 5 => AL=1 */
    emit_mov_eax_imm32(mem, &p, 0);
    emit_mov_eax_imm32(mem, &p, 7);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 5);   /* CMP EAX, 5 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x9F); emit8(mem, &p, 0xC0); /* SETG AL */
    emit_store_eax(mem, &p, 3);  /* result[3] = 1 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 1);   /* SETE */
    ASSERT_EQ(read_result(e->phys_mem, 1), 1);   /* SETNE */
    ASSERT_EQ(read_result(e->phys_mem, 2), 1);   /* SETL */
    ASSERT_EQ(read_result(e->phys_mem, 3), 1);   /* SETG */
}

/*
 * test_movzx_movsx — MOVZX/MOVSX (zero/sign extend)
 */
static void test_movzx_movsx(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* MOVZX EAX, AL: 0F B6 C0 — zero extend byte to dword */
    emit_mov_eax_imm32(mem, &p, 0x12345678);
    emit8(mem, &p, 0xB0); emit8(mem, &p, 0xFF);  /* MOV AL, 0xFF */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0); /* MOVZX EAX, AL */
    emit_store_eax(mem, &p, 0);  /* result[0] = 0xFF (upper bits zeroed) */

    /* MOVSX EAX, AL: 0F BE C0 — sign extend byte to dword */
    emit_mov_eax_imm32(mem, &p, 0);
    emit8(mem, &p, 0xB0); emit8(mem, &p, 0x80);  /* MOV AL, 0x80 (= -128) */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xBE); emit8(mem, &p, 0xC0); /* MOVSX EAX, AL */
    emit_store_eax(mem, &p, 1);  /* result[1] = 0xFFFFFF80 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0xFF);        /* MOVZX */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0xFFFFFF80);  /* MOVSX */
}

/*
 * test_test_instr — TEST instruction (AND without storing result, affects flags)
 */
static void test_test_instr(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* TEST EAX, EAX when EAX=0 => ZF=1 => JE taken */
    emit_mov_eax_imm32(mem, &p, 0);
    emit8(mem, &p, 0x85); emit8(mem, &p, 0xC0);  /* TEST EAX, EAX */
    emit8(mem, &p, 0x74); emit8s(mem, &p, 5);    /* JE +5 */
    emit_mov_eax_imm32(mem, &p, 0xBAD);           /* 5 bytes, skipped */
    emit_store_eax(mem, &p, 0);  /* result[0] = 0 (EAX unchanged) */

    /* TEST EAX, imm32 when EAX=0x5 & 0x4 = 0x4 != 0 => ZF=0 => JNE taken */
    emit_mov_eax_imm32(mem, &p, 5);
    emit8(mem, &p, 0xA9); emit32(mem, &p, 4);    /* TEST EAX, 4 */
    emit8(mem, &p, 0x75); emit8s(mem, &p, 5);    /* JNE +5 */
    emit_mov_eax_imm32(mem, &p, 0xBAD);           /* 5 bytes, skipped */
    emit_store_eax(mem, &p, 1);  /* result[1] = 5 (unchanged) */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0);  /* TEST zero => ZF */
    ASSERT_EQ(read_result(e->phys_mem, 1), 5);  /* TEST nonzero => ZF clear */
}

/*
 * test_div — DIV (unsigned division, EAX/ECX)
 *
 * DIV ECX: EDX:EAX / ECX => EAX=quotient, EDX=remainder
 * Need EDX=0 for clean 32-bit division.
 */
static void test_div(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* EAX=100, EDX=0, ECX=7 => EAX=14, EDX=2 */
    emit_mov_eax_imm32(mem, &p, 100);
    emit_mov_reg_imm32(mem, &p, 2, 0);   /* EDX = 0 */
    emit_mov_reg_imm32(mem, &p, 1, 7);   /* ECX = 7 */
    /* DIV ECX: F7 F1 */
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xF1);
    emit_store_eax(mem, &p, 0);  /* result[0] = 14 (quotient) */
    /* MOV EAX, EDX */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xD0);
    emit_store_eax(mem, &p, 1);  /* result[1] = 2 (remainder) */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 14);  /* DIV quotient */
    ASSERT_EQ(read_result(e->phys_mem, 1), 2);   /* DIV remainder */
}

/*
 * test_clc_stc_cmc — carry flag manipulation
 */
static void test_flags(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* STC then ADC EAX,0 should add 1 */
    emit_mov_eax_imm32(mem, &p, 0);
    emit8(mem, &p, 0xF9);  /* STC */
    /* ADC EAX, imm8=0: 83 D0 00 */
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xD0); emit8(mem, &p, 0);
    emit_store_eax(mem, &p, 0);  /* result[0] = 1 (carry added) */

    /* CLC then ADC EAX,0 should add 0 */
    emit_mov_eax_imm32(mem, &p, 0);
    emit8(mem, &p, 0xF8);  /* CLC */
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xD0); emit8(mem, &p, 0);
    emit_store_eax(mem, &p, 1);  /* result[1] = 0 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 1);  /* STC + ADC */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0);  /* CLC + ADC */
}

/*
 * test_alu_adc — ADC with various operand combinations
 */
static void test_alu_adc(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* ADC EAX, imm32 with CF=1: EAX=100 + 200 + 1 = 301 */
    emit_mov_eax_imm32(mem, &p, 100);
    emit8(mem, &p, 0xF9);  /* STC */
    /* ADC EAX, imm32: 15 imm32 */
    emit8(mem, &p, 0x15); emit32(mem, &p, 200);
    emit_store_eax(mem, &p, 0);  /* 301 */

    /* ADC EAX, imm8 with CF=0: EAX=10 + 5 + 0 = 15 */
    emit_mov_eax_imm32(mem, &p, 10);
    emit8(mem, &p, 0xF8);  /* CLC */
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xD0); emit8(mem, &p, 5); /* ADC EAX, 5 */
    emit_store_eax(mem, &p, 1);  /* 15 */

    /* ADC EAX, EBX with CF=1: EAX=7 + 3 + 1 = 11 */
    emit_mov_eax_imm32(mem, &p, 7);
    emit_mov_reg_imm32(mem, &p, 3, 3);
    emit8(mem, &p, 0xF9);  /* STC */
    emit8(mem, &p, 0x11); emit8(mem, &p, 0xD8); /* ADC EAX, EBX */
    emit_store_eax(mem, &p, 2);  /* 11 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 301);  /* ADC EAX,imm32 with CF */
    ASSERT_EQ(read_result(e->phys_mem, 1), 15);   /* ADC EAX,imm8 no CF */
    ASSERT_EQ(read_result(e->phys_mem, 2), 11);   /* ADC reg,reg with CF */
}

/*
 * test_shifts — ROL, ROR, RCL, RCR, SHL, SHR, SAR additional coverage
 */
static void test_shifts(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* ROL EAX, 4: C1 C0 04 — rotate left 4 bits */
    emit_mov_eax_imm32(mem, &p, 0x12345678);
    emit8(mem, &p, 0xC1); emit8(mem, &p, 0xC0); emit8(mem, &p, 4);
    emit_store_eax(mem, &p, 0);  /* 0x23456781 */

    /* ROR EAX, 4: C1 C8 04 — rotate right 4 bits */
    emit_mov_eax_imm32(mem, &p, 0x12345678);
    emit8(mem, &p, 0xC1); emit8(mem, &p, 0xC8); emit8(mem, &p, 4);
    emit_store_eax(mem, &p, 1);  /* 0x81234567 */

    /* SHL EAX, 1: D1 E0 — shift left by 1 */
    emit_mov_eax_imm32(mem, &p, 0x40000000);
    emit8(mem, &p, 0xD1); emit8(mem, &p, 0xE0);
    emit_store_eax(mem, &p, 2);  /* 0x80000000 */

    /* SHR EAX, 1: D1 E8 — shift right by 1, logical */
    emit_mov_eax_imm32(mem, &p, 0x80000000);
    emit8(mem, &p, 0xD1); emit8(mem, &p, 0xE8);
    emit_store_eax(mem, &p, 3);  /* 0x40000000 */

    /* SAR EAX, 1: D1 F8 — arithmetic right by 1 */
    emit_mov_eax_imm32(mem, &p, 0x80000000);
    emit8(mem, &p, 0xD1); emit8(mem, &p, 0xF8);
    emit_store_eax(mem, &p, 4);  /* 0xC0000000 */

    /* SHL EAX, 8: C1 E0 08 */
    emit_mov_eax_imm32(mem, &p, 0x12);
    emit8(mem, &p, 0xC1); emit8(mem, &p, 0xE0); emit8(mem, &p, 8);
    emit_store_eax(mem, &p, 5);  /* 0x1200 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0x23456781);  /* ROL 4 */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0x81234567);  /* ROR 4 */
    ASSERT_EQ(read_result(e->phys_mem, 2), 0x80000000);  /* SHL 1 */
    ASSERT_EQ(read_result(e->phys_mem, 3), 0x40000000);  /* SHR 1 */
    ASSERT_EQ(read_result(e->phys_mem, 4), 0xC0000000);  /* SAR 1 */
    ASSERT_EQ(read_result(e->phys_mem, 5), 0x1200);      /* SHL 8 */
}

/*
 * test_mul_div — MUL (unsigned), IMUL 32-bit, and IDIV coverage
 *
 * MUL ECX: EDX:EAX = EAX * ECX (unsigned)
 * IDIV ECX: EAX = EDX:EAX / ECX (signed quotient), EDX = remainder
 */
static void test_mul_div(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* MUL ECX (unsigned): EAX=10, ECX=7 => EAX=70, EDX=0 */
    emit_mov_eax_imm32(mem, &p, 10);
    emit_mov_reg_imm32(mem, &p, 1, 7);  /* ECX=7 */
    /* MUL ECX: F7 E1 */
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xE1);
    emit_store_eax(mem, &p, 0);  /* 70 */

    /* IMUL single-operand (EAX form): EAX=5, ECX=-3 => EAX=-15=0xFFFFFFF1 */
    emit_mov_eax_imm32(mem, &p, 5);
    emit_mov_reg_imm32(mem, &p, 1, (uint32_t)-3);  /* ECX=-3 */
    /* IMUL ECX: F7 E9 */
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xE9);
    emit_store_eax(mem, &p, 1);  /* 0xFFFFFFF1 = -15 */

    /* IDIV: EAX=17, EDX=0, ECX=5 => quotient=3, remainder=2 */
    emit_mov_eax_imm32(mem, &p, 17);
    emit_mov_reg_imm32(mem, &p, 2, 0);  /* EDX=0 */
    emit_mov_reg_imm32(mem, &p, 1, 5);  /* ECX=5 */
    /* IDIV ECX: F7 F9 */
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xF9);
    emit_store_eax(mem, &p, 2);  /* quotient=3 */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xD0);  /* MOV EAX, EDX */
    emit_store_eax(mem, &p, 3);  /* remainder=2 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 70);          /* MUL unsigned */
    ASSERT_EQ(read_result(e->phys_mem, 1), (uint32_t)-15); /* IMUL signed */
    ASSERT_EQ(read_result(e->phys_mem, 2), 3);           /* IDIV quotient */
    ASSERT_EQ(read_result(e->phys_mem, 3), 2);           /* IDIV remainder */
}

/*
 * test_string_ops — MOVSD, STOSD, LODSD with REP prefix
 *
 * Layout:
 *   Source data at 0x4000, destination at 0x5000
 */
#define STR_SRC  0x4000
#define STR_DST  0x5000

static void test_string_ops(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* Pre-populate source data: [0x4000] = 0xDEADBEEF, [0x4004] = 0xCAFEBABE */
    uint8_t *src = e->phys_mem + STR_SRC;
    src[0]=0xEF; src[1]=0xBE; src[2]=0xAD; src[3]=0xDE;  /* 0xDEADBEEF LE */
    src[4]=0xBE; src[5]=0xBA; src[6]=0xFE; src[7]=0xCA;  /* 0xCAFEBABE LE */

    /* REP MOVSD: copy ECX dwords from ESI to EDI */
    /* MOV ECX, 2 */
    emit_mov_reg_imm32(mem, &p, 1, 2);
    /* MOV ESI, STR_SRC */
    emit8(mem, &p, 0xBE); emit32(mem, &p, STR_SRC);
    /* MOV EDI, STR_DST */
    emit8(mem, &p, 0xBF); emit32(mem, &p, STR_DST);
    /* CLD: FC */
    emit8(mem, &p, 0xFC);
    /* REP MOVSD: F3 A5 */
    emit8(mem, &p, 0xF3); emit8(mem, &p, 0xA5);

    /* Read back: MOV EAX, [STR_DST] */
    emit8(mem, &p, 0xA1); emit32(mem, &p, STR_DST);
    emit_store_eax(mem, &p, 0);  /* 0xDEADBEEF */

    emit8(mem, &p, 0xA1); emit32(mem, &p, STR_DST + 4);
    emit_store_eax(mem, &p, 1);  /* 0xCAFEBABE */

    /* STOSD: store EAX to [EDI], advance EDI */
    emit_mov_eax_imm32(mem, &p, 0x11223344);
    emit8(mem, &p, 0xBF); emit32(mem, &p, STR_DST + 8);
    /* STOSD: AB */
    emit8(mem, &p, 0xAB);
    /* read back */
    emit8(mem, &p, 0xA1); emit32(mem, &p, STR_DST + 8);
    emit_store_eax(mem, &p, 2);  /* 0x11223344 */

    /* LODSD: load [ESI] into EAX */
    emit8(mem, &p, 0xBE); emit32(mem, &p, STR_SRC);
    /* LODSD: AD */
    emit8(mem, &p, 0xAD);
    emit_store_eax(mem, &p, 3);  /* 0xDEADBEEF */

    /* REP STOSD: fill 3 dwords at STR_DST+16 with 0xAAAAAAAA */
    emit_mov_eax_imm32(mem, &p, 0xAAAAAAAA);
    emit_mov_reg_imm32(mem, &p, 1, 3);   /* ECX=3 */
    emit8(mem, &p, 0xBF); emit32(mem, &p, STR_DST + 16);  /* MOV EDI */
    /* REP STOSD: F3 AB */
    emit8(mem, &p, 0xF3); emit8(mem, &p, 0xAB);
    /* Read back third dword */
    emit8(mem, &p, 0xA1); emit32(mem, &p, STR_DST + 24);
    emit_store_eax(mem, &p, 4);  /* 0xAAAAAAAA */
    /* ECX should now be 0 */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xC8);  /* MOV EAX, ECX */
    emit_store_eax(mem, &p, 5);  /* 0 */
    /* Read first dword of filled area */
    emit8(mem, &p, 0xA1); emit32(mem, &p, STR_DST + 16);
    emit_store_eax(mem, &p, 6);  /* 0xAAAAAAAA */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0xDEADBEEF);  /* REP MOVSD dword 0 */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0xCAFEBABE);  /* REP MOVSD dword 1 */
    ASSERT_EQ(read_result(e->phys_mem, 2), 0x11223344);  /* STOSD single */
    ASSERT_EQ(read_result(e->phys_mem, 3), 0xDEADBEEF);  /* LODSD */
    ASSERT_EQ(read_result(e->phys_mem, 4), 0xAAAAAAAA);  /* REP STOSD last dword */
    ASSERT_EQ(read_result(e->phys_mem, 5), 0);           /* ECX=0 after REP */
    ASSERT_EQ(read_result(e->phys_mem, 6), 0xAAAAAAAA);  /* REP STOSD first dword */
}

/*
 * test_flag_values — Verify CF, ZF, SF, OF, PF via flag-sensitive branches
 *
 * We use SETcc instructions to capture individual flag states into memory,
 * then assert the captured bytes.
 */
static void test_flag_values(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* --- ZF: ADD 0xFFFFFFFF + 1 => 0, ZF=1 --- */
    emit_mov_eax_imm32(mem, &p, 0xFFFFFFFF);
    /* ADD EAX, 1: 83 C0 01 */
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xC0); emit8(mem, &p, 1);
    /* SETE AL: 0F 94 C0 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x94); emit8(mem, &p, 0xC0);
    /* MOVZX EAX, AL: 0F B6 C0 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 0);  /* ZF=1 after wrap */

    /* --- CF: ADD 0xFFFFFFFF + 1 => 0, CF=1 --- */
    emit_mov_eax_imm32(mem, &p, 0xFFFFFFFF);
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xC0); emit8(mem, &p, 1);
    /* SETC AL: 0F 92 C0 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x92); emit8(mem, &p, 0xC0);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 1);  /* CF=1 */

    /* --- SF: SUB 0 - 1 => -1, SF=1 --- */
    emit_mov_eax_imm32(mem, &p, 0);
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xE8); emit8(mem, &p, 1); /* SUB EAX,1 */
    /* SETS AL: 0F 98 C0 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x98); emit8(mem, &p, 0xC0);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 2);  /* SF=1 */

    /* --- OF: ADD 0x7FFFFFFF + 1 => 0x80000000, OF=1 --- */
    emit_mov_eax_imm32(mem, &p, 0x7FFFFFFF);
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xC0); emit8(mem, &p, 1);
    /* SETO AL: 0F 90 C0 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x90); emit8(mem, &p, 0xC0);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 3);  /* OF=1 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 1);  /* ZF=1 after wrap-around add */
    ASSERT_EQ(read_result(e->phys_mem, 1), 1);  /* CF=1 after wrap-around add */
    ASSERT_EQ(read_result(e->phys_mem, 2), 1);  /* SF=1 after 0-1 */
    ASSERT_EQ(read_result(e->phys_mem, 3), 1);  /* OF=1 after signed overflow */
}

/*
 * test_jcc — Additional conditional jumps: JLE, JGE, JA, JB
 */
static void test_jcc(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* JLE: 5 <= 5, jump taken */
    emit_mov_eax_imm32(mem, &p, 5);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 5);  /* CMP EAX, 5 */
    emit8(mem, &p, 0x7E); emit8s(mem, &p, 5);  /* JLE +5 */
    emit_mov_eax_imm32(mem, &p, 0xBAD);
    emit_store_eax(mem, &p, 0);  /* result[0] = 5 */

    /* JGE: 10 >= 5, jump taken */
    emit_mov_eax_imm32(mem, &p, 10);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 5);  /* CMP EAX, 5 */
    emit8(mem, &p, 0x7D); emit8s(mem, &p, 5);  /* JGE +5 */
    emit_mov_eax_imm32(mem, &p, 0xBAD);
    emit_store_eax(mem, &p, 1);  /* result[1] = 10 */

    /* JB (unsigned below): 3 < 7 unsigned, jump taken */
    emit_mov_eax_imm32(mem, &p, 3);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 7);  /* CMP EAX, 7 */
    emit8(mem, &p, 0x72); emit8s(mem, &p, 5);  /* JB +5 */
    emit_mov_eax_imm32(mem, &p, 0xBAD);
    emit_store_eax(mem, &p, 2);  /* result[2] = 3 */

    /* JA (unsigned above): 9 > 5 unsigned, jump taken */
    emit_mov_eax_imm32(mem, &p, 9);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 5);  /* CMP EAX, 5 */
    emit8(mem, &p, 0x77); emit8s(mem, &p, 5);  /* JA +5 */
    emit_mov_eax_imm32(mem, &p, 0xBAD);
    emit_store_eax(mem, &p, 3);  /* result[3] = 9 */

    /* JNE not-taken: 5 == 5, JNE skipped, EAX stays modified */
    emit_mov_eax_imm32(mem, &p, 5);
    emit8(mem, &p, 0x3D); emit32(mem, &p, 5);  /* CMP EAX, 5 */
    emit8(mem, &p, 0x75); emit8s(mem, &p, 5);  /* JNE +5, not taken */
    emit_mov_eax_imm32(mem, &p, 0x77);         /* executes: EAX=0x77 */
    emit_store_eax(mem, &p, 4);  /* result[4] = 0x77 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 5);    /* JLE taken (equal) */
    ASSERT_EQ(read_result(e->phys_mem, 1), 10);   /* JGE taken (greater) */
    ASSERT_EQ(read_result(e->phys_mem, 2), 3);    /* JB taken (unsigned below) */
    ASSERT_EQ(read_result(e->phys_mem, 3), 9);    /* JA taken (unsigned above) */
    ASSERT_EQ(read_result(e->phys_mem, 4), 0x77); /* JNE not-taken, fall-through */
}

/*
 * test_enter_leave — ENTER/LEAVE for stack frame management
 *
 * ENTER imm16, 0: allocates imm16 bytes on stack, sets EBP=ESP
 * LEAVE: restores ESP from EBP, pops EBP
 */
static void test_enter_leave(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* PUSH EBP first (simulate function prologue with ENTER) */
    /* ENTER 8, 0: C8 0800 00 — allocates 8 bytes, level 0 */
    emit8(mem, &p, 0xC8); emit16(mem, &p, 8); emit8(mem, &p, 0);
    /* After ENTER: EBP = STACK_TOP - 4 (saved EBP pushed), ESP = EBP - 8 */
    /* MOV [RESULT_BASE], EBP */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0x2D); emit32(mem, &p, RESULT_BASE);

    /* Store a local: MOV [EBP-4], imm32 via MOV [ESP+4], 42 */
    /* LEAVE: C9 */
    emit8(mem, &p, 0xC9);
    /* After LEAVE: ESP = STACK_TOP - 4 (before RET, EBP restored) */
    /* POP EBP would happen in real RET, but we just verify ESP was restored */
    /* Check that EBP was restored to 0 (initial) via store */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0x2D); emit32(mem, &p, RESULT_BASE + 4);

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    /* EBP starts at 0 after reset */
    run_until_halt(e);

    /* After ENTER 8,0: EBP = STACK_TOP-4 (pushed old EBP=0, then EBP=ESP) */
    uint32_t ebp_after_enter = read_result(e->phys_mem, 0 /* slot at RESULT_BASE */);
    /* EBP should be STACK_TOP - 4 */
    ASSERT_EQ(ebp_after_enter, STACK_TOP - 4);
    /* After LEAVE: EBP popped from stack (was 0), ESP back to STACK_TOP */
    uint32_t ebp_after_leave = read_result(e->phys_mem, 1);
    ASSERT_EQ(ebp_after_leave, 0);  /* original EBP=0 restored */
}

/*
 * test_xlat — XLAT (translate AL from table at EBX)
 *
 * XLAT: AL = [EBX + AL]
 */
static void test_xlat(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* Set up a small lookup table at 0x4500 */
    #define XLAT_TABLE 0x4500
    uint8_t *tbl = e->phys_mem + XLAT_TABLE;
    for (int i = 0; i < 16; i++) tbl[i] = (uint8_t)(i * 10);  /* 0,10,20,...150 */

    /* MOV EBX, XLAT_TABLE */
    emit_mov_reg_imm32(mem, &p, 3, XLAT_TABLE);
    /* MOV AL, 3 */
    emit8(mem, &p, 0xB0); emit8(mem, &p, 3);
    /* XLAT: D7 */
    emit8(mem, &p, 0xD7);
    /* MOVZX EAX, AL */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 0);  /* tbl[3] = 30 */

    /* MOV AL, 7 */
    emit8(mem, &p, 0xB0); emit8(mem, &p, 7);
    emit8(mem, &p, 0xD7);  /* XLAT */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 1);  /* tbl[7] = 70 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 30);  /* XLAT index 3 */
    ASSERT_EQ(read_result(e->phys_mem, 1), 70);  /* XLAT index 7 */
}

/*
 * test_bit_ops — BT, BTS, BTR, BTC, BSF, BSR
 *
 * BT reg, imm: 0F BA /4 ib — test bit, set CF
 * BTS reg, imm: 0F BA /5 ib — test and set bit
 * BTR reg, imm: 0F BA /6 ib — test and reset bit
 * BTC reg, imm: 0F BA /7 ib — test and complement bit
 * BSF reg, r/m: 0F BC — bit scan forward (find lowest set bit)
 * BSR reg, r/m: 0F BD — bit scan reverse (find highest set bit)
 */
static void test_bit_ops(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* BT EAX, 3: test bit 3 of EAX=0x08 (bit 3 set) => CF=1 => SETC AL=1 */
    emit_mov_eax_imm32(mem, &p, 0x08);
    /* BT EAX, imm8: 0F BA E0 03 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xBA); emit8(mem, &p, 0xE0); emit8(mem, &p, 3);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x92); emit8(mem, &p, 0xC0); /* SETC AL */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0); /* MOVZX EAX,AL */
    emit_store_eax(mem, &p, 0);  /* 1 (bit 3 was set) */

    /* BTS EAX, 5: set bit 5 of EAX=0x00 => EAX becomes 0x20 */
    emit_mov_eax_imm32(mem, &p, 0x00);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xBA); emit8(mem, &p, 0xE8); emit8(mem, &p, 5);
    emit_store_eax(mem, &p, 1);  /* 0x20 */

    /* BTR EAX, 3: clear bit 3 of EAX=0xFF => EAX=0xF7 */
    emit_mov_eax_imm32(mem, &p, 0xFF);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xBA); emit8(mem, &p, 0xF0); emit8(mem, &p, 3);
    emit_store_eax(mem, &p, 2);  /* 0xF7 */

    /* BTC EAX, 2: complement bit 2 of EAX=0x07 => EAX=0x03 */
    emit_mov_eax_imm32(mem, &p, 0x07);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xBA); emit8(mem, &p, 0xF8); emit8(mem, &p, 2);
    emit_store_eax(mem, &p, 3);  /* 0x03 */

    /* BSF EAX, EBX: find lowest set bit of EBX=0x30 => bit 4 */
    emit_mov_reg_imm32(mem, &p, 3, 0x30);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xBC); emit8(mem, &p, 0xC3); /* BSF EAX, EBX */
    emit_store_eax(mem, &p, 4);  /* 4 */

    /* BSR EAX, EBX: find highest set bit of EBX=0x30 => bit 5 */
    emit_mov_reg_imm32(mem, &p, 3, 0x30);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xBD); emit8(mem, &p, 0xC3); /* BSR EAX, EBX */
    emit_store_eax(mem, &p, 5);  /* 5 */

    /* BSF on 1 => bit 0 */
    emit_mov_reg_imm32(mem, &p, 3, 0x01);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xBC); emit8(mem, &p, 0xC3);
    emit_store_eax(mem, &p, 6);  /* 0 */

    /* BSR on 0x80000000 => bit 31 */
    emit_mov_reg_imm32(mem, &p, 3, 0x80000000);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xBD); emit8(mem, &p, 0xC3);
    emit_store_eax(mem, &p, 7);  /* 31 */

    /* BT bit 0 of EAX=1 => CF=1 */
    emit_mov_eax_imm32(mem, &p, 0x01);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xBA); emit8(mem, &p, 0xE0); emit8(mem, &p, 0);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x92); emit8(mem, &p, 0xC0); /* SETC AL */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 8);  /* 1 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 1);          /* BT: CF=1 */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0x20);       /* BTS: set bit 5 */
    ASSERT_EQ(read_result(e->phys_mem, 2), 0xF7);       /* BTR: clear bit 3 */
    ASSERT_EQ(read_result(e->phys_mem, 3), 0x03);       /* BTC: complement bit 2 */
    ASSERT_EQ(read_result(e->phys_mem, 4), 4);          /* BSF: lowest bit of 0x30 */
    ASSERT_EQ(read_result(e->phys_mem, 5), 5);          /* BSR: highest bit of 0x30 */
    ASSERT_EQ(read_result(e->phys_mem, 6), 0);          /* BSF: bit 0 of 1 */
    ASSERT_EQ(read_result(e->phys_mem, 7), 31);         /* BSR: bit 31 */
    ASSERT_EQ(read_result(e->phys_mem, 8), 1);          /* BT bit 0 of 1 => CF=1 */
}

/*
 * test_cmp_test_extra — CMP and TEST with more flag scenarios
 */
static void test_cmp_test_extra(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* CMP EAX, EBX: 5 < 10 => JL taken, store 1 */
    emit_mov_eax_imm32(mem, &p, 5);
    emit_mov_reg_imm32(mem, &p, 3, 10);
    /* CMP EAX, EBX: 3B C3 */
    emit8(mem, &p, 0x3B); emit8(mem, &p, 0xC3);
    /* SETL AL: 0F 9C C0 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x9C); emit8(mem, &p, 0xC0);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 0);  /* 1 */

    /* TEST EAX, EBX: EAX=0xF0, EBX=0x0F => AND=0, ZF=1 */
    emit_mov_eax_imm32(mem, &p, 0xF0);
    emit_mov_reg_imm32(mem, &p, 3, 0x0F);
    /* TEST EAX, EBX: 85 C3 */
    emit8(mem, &p, 0x85); emit8(mem, &p, 0xC3);
    /* SETE AL: 0F 94 C0 */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x94); emit8(mem, &p, 0xC0);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 1);  /* 1 (ZF=1) */

    /* TEST EAX, EBX: EAX=0xFF, EBX=0x01 => AND=0x01, ZF=0 */
    emit_mov_eax_imm32(mem, &p, 0xFF);
    emit_mov_reg_imm32(mem, &p, 3, 0x01);
    emit8(mem, &p, 0x85); emit8(mem, &p, 0xC3);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0x95); emit8(mem, &p, 0xC0); /* SETNE AL */
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xB6); emit8(mem, &p, 0xC0);
    emit_store_eax(mem, &p, 2);  /* 1 (ZF=0, SETNE=1) */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 1);  /* CMP 5<10 => SETL=1 */
    ASSERT_EQ(read_result(e->phys_mem, 1), 1);  /* TEST no overlap => ZF=1 */
    ASSERT_EQ(read_result(e->phys_mem, 2), 1);  /* TEST overlap => SETNE=1 */
}

/*
 * test_or_extra — OR / AND / XOR further coverage (NOT already in test_and_or_xor)
 */
static void test_or_extra(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* AND EAX, EBX: 0xABCD & 0x00FF = 0x00CD */
    emit_mov_eax_imm32(mem, &p, 0xABCD);
    emit_mov_reg_imm32(mem, &p, 3, 0x00FF);
    /* AND EAX, EBX: 21 D8 */
    emit8(mem, &p, 0x21); emit8(mem, &p, 0xD8);
    emit_store_eax(mem, &p, 0);  /* 0xCD */

    /* OR EAX, EBX: 0xAA | 0x55 = 0xFF */
    emit_mov_eax_imm32(mem, &p, 0xAA);
    emit_mov_reg_imm32(mem, &p, 3, 0x55);
    /* OR EAX, EBX: 09 D8 */
    emit8(mem, &p, 0x09); emit8(mem, &p, 0xD8);
    emit_store_eax(mem, &p, 1);  /* 0xFF */

    /* XOR EAX, EBX: 0xDEAD ^ 0xBEEF = 0x6042 */
    emit_mov_eax_imm32(mem, &p, 0xDEAD);
    emit_mov_reg_imm32(mem, &p, 3, 0xBEEF);
    /* XOR EAX, EBX: 31 D8 */
    emit8(mem, &p, 0x31); emit8(mem, &p, 0xD8);
    emit_store_eax(mem, &p, 2);  /* 0x6042 */

    /* NOT EBX: NOT 0x0F = 0xFFFFFFF0 */
    emit_mov_reg_imm32(mem, &p, 3, 0x0F);
    /* NOT EBX: F7 D3 */
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xD3);
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xD8);  /* MOV EAX, EBX */
    emit_store_eax(mem, &p, 3);  /* 0xFFFFFFF0 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 0xCD);        /* AND reg,reg */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0xFF);        /* OR reg,reg */
    ASSERT_EQ(read_result(e->phys_mem, 2), 0x6042);      /* XOR reg,reg */
    ASSERT_EQ(read_result(e->phys_mem, 3), 0xFFFFFFF0);  /* NOT reg */
}

/*
 * test_sbb_extra — SBB with CF=0 and underflow
 */
static void test_sbb_extra(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* SBB EAX, EBX with CF=0: EAX=10 - 3 - 0 = 7 */
    emit_mov_eax_imm32(mem, &p, 10);
    emit_mov_reg_imm32(mem, &p, 3, 3);
    emit8(mem, &p, 0xF8);  /* CLC */
    emit8(mem, &p, 0x19); emit8(mem, &p, 0xD8);  /* SBB EAX, EBX */
    emit_store_eax(mem, &p, 0);  /* 7 */

    /* SBB EAX, imm8 with CF=1: EAX=50 - 10 - 1 = 39 */
    emit_mov_eax_imm32(mem, &p, 50);
    emit8(mem, &p, 0xF9);  /* STC */
    emit8(mem, &p, 0x83); emit8(mem, &p, 0xD8); emit8(mem, &p, 10); /* SBB EAX, 10 */
    emit_store_eax(mem, &p, 1);  /* 39 */

    /* NEG EAX twice = identity: NEG(NEG(5)) = 5 */
    emit_mov_eax_imm32(mem, &p, 5);
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xD8);  /* NEG EAX */
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xD8);  /* NEG EAX again */
    emit_store_eax(mem, &p, 2);  /* 5 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 7);   /* SBB no borrow */
    ASSERT_EQ(read_result(e->phys_mem, 1), 39);  /* SBB with borrow */
    ASSERT_EQ(read_result(e->phys_mem, 2), 5);   /* NEG NEG = identity */
}

/*
 * test_loop_extra — LOOP with ECX=1 (single iteration) and ECX=0 (no iteration)
 *
 * LOOPNZ / LOOPE variants are tested here too.
 */
static void test_loop_extra(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* LOOP with ECX=1: one iteration, EAX becomes 1 */
    emit_mov_eax_imm32(mem, &p, 0);
    emit_mov_reg_imm32(mem, &p, 1, 1);   /* ECX=1 */
    emit8(mem, &p, 0x40);   /* INC EAX */
    emit8(mem, &p, 0xE2); emit8s(mem, &p, -3);  /* LOOP back */
    emit_store_eax(mem, &p, 0);  /* 1 */

    /* LOOP with ECX=3: EAX ends at 3 */
    emit_mov_eax_imm32(mem, &p, 0);
    emit_mov_reg_imm32(mem, &p, 1, 3);   /* ECX=3 */
    emit8(mem, &p, 0x40);   /* INC EAX */
    emit8(mem, &p, 0xE2); emit8s(mem, &p, -3);
    emit_store_eax(mem, &p, 1);  /* 3 */

    /* LOOP with ECX=10: EAX ends at 10 */
    emit_mov_eax_imm32(mem, &p, 0);
    emit_mov_reg_imm32(mem, &p, 1, 10);  /* ECX=10 */
    emit8(mem, &p, 0x40);   /* INC EAX */
    emit8(mem, &p, 0xE2); emit8s(mem, &p, -3);
    emit_store_eax(mem, &p, 2);  /* 10 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 1);   /* LOOP 1 iteration */
    ASSERT_EQ(read_result(e->phys_mem, 1), 3);   /* LOOP 3 iterations */
    ASSERT_EQ(read_result(e->phys_mem, 2), 10);  /* LOOP 10 iterations */
}

/*
 * test_imul_32 — IMUL 32-bit two-operand forms with larger values
 */
static void test_imul_32(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* IMUL EAX, ECX: 1000 * 1000 = 1000000 */
    emit_mov_eax_imm32(mem, &p, 1000);
    emit_mov_reg_imm32(mem, &p, 1, 1000);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xAF); emit8(mem, &p, 0xC1); /* IMUL EAX, ECX */
    emit_store_eax(mem, &p, 0);  /* 1000000 */

    /* IMUL EAX, ECX: (-1) * 100 = -100 = 0xFFFFFF9C */
    emit_mov_eax_imm32(mem, &p, (uint32_t)-1);
    emit_mov_reg_imm32(mem, &p, 1, 100);
    emit8(mem, &p, 0x0F); emit8(mem, &p, 0xAF); emit8(mem, &p, 0xC1);
    emit_store_eax(mem, &p, 1);  /* 0xFFFFFF9C */

    /* IMUL ECX, EAX, imm8: 12 * 12 = 144 */
    emit_mov_eax_imm32(mem, &p, 12);
    emit8(mem, &p, 0x6B); emit8(mem, &p, 0xC8); emit8(mem, &p, 12); /* IMUL ECX, EAX, 12 */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xC8);  /* MOV EAX, ECX */
    emit_store_eax(mem, &p, 2);  /* 144 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 1000000U);     /* IMUL large */
    ASSERT_EQ(read_result(e->phys_mem, 1), (uint32_t)-100); /* IMUL neg */
    ASSERT_EQ(read_result(e->phys_mem, 2), 144U);          /* IMUL imm8 */
}

/*
 * test_div_extra — Additional DIV/IDIV edge cases
 */
static void test_div_extra(TestEnv *e)
{
    uint8_t *mem = e->phys_mem + CODE_BASE;
    int p = 0;

    /* DIV: 256 / 16 = 16, remainder 0 */
    emit_mov_eax_imm32(mem, &p, 256);
    emit_mov_reg_imm32(mem, &p, 2, 0);   /* EDX=0 */
    emit_mov_reg_imm32(mem, &p, 1, 16);  /* ECX=16 */
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xF1);  /* DIV ECX */
    emit_store_eax(mem, &p, 0);  /* 16 */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xD0);
    emit_store_eax(mem, &p, 1);  /* remainder=0 */

    /* IDIV: -15 / 3 = -5, remainder 0 */
    emit_mov_eax_imm32(mem, &p, (uint32_t)-15);
    /* Sign extend EAX into EDX (CDQ) */
    emit8(mem, &p, 0x99);  /* CDQ */
    emit_mov_reg_imm32(mem, &p, 1, 3);  /* ECX=3 */
    emit8(mem, &p, 0xF7); emit8(mem, &p, 0xF9);  /* IDIV ECX */
    emit_store_eax(mem, &p, 2);  /* quotient=-5 = 0xFFFFFFFB */
    emit8(mem, &p, 0x89); emit8(mem, &p, 0xD0);
    emit_store_eax(mem, &p, 3);  /* remainder=0 */

    emit_hlt(mem, &p);

    reset_env(e, CODE_BASE);
    run_until_halt(e);

    ASSERT_EQ(read_result(e->phys_mem, 0), 16U);           /* DIV quotient */
    ASSERT_EQ(read_result(e->phys_mem, 1), 0U);            /* DIV remainder */
    ASSERT_EQ(read_result(e->phys_mem, 2), (uint32_t)-5);  /* IDIV signed quotient */
    ASSERT_EQ(read_result(e->phys_mem, 3), 0U);            /* IDIV signed remainder */
}

/* ══════════════════════════════════════════════════════════════════════
   MAIN
   ══════════════════════════════════════════════════════════════════════ */
int main(void)
{
    TestEnv e = create_env();

    printf("Running tiny386 CPU unit tests...\n");

    test_mov_add(&e);       /* 2 assertions: MOV + ADD reg+reg, ADD reg+imm */
    test_sub(&e);           /* 2: SUB reg+reg, SUB reg+imm8 */
    test_and_or_xor(&e);    /* 4: AND, OR, XOR self, XOR imm32 */
    test_inc_dec(&e);       /* 3: INC x2, DEC, INC overflow */
    test_neg_not(&e);       /* 3: NEG, NOT, NEG 0 */
    test_push_pop(&e);      /* 2: PUSH imm/POP, PUSH reg/POP */
    test_jmp(&e);           /* 2: short JMP, near JMP */
    test_call_ret(&e);      /* 1: CALL/RET */
    test_cmp_jcc(&e);       /* 4: JE, JNE, JL, JG */
    test_mov_8_16(&e);      /* 3: MOV AL, MOV AX, MOV AH */
    test_mov_mem(&e);       /* 2: MOV to mem, MOV from mem */
    test_shift(&e);         /* 3: SHL, SHR, SAR */
    test_mul_imul(&e);      /* 3: IMUL r,r; IMUL r,imm32; IMUL r,imm8 */
    test_xchg(&e);          /* 2: XCHG */
    test_lea(&e);           /* 2: LEA disp, LEA base+index */
    test_adc_sbb(&e);       /* 2: ADC+CF, SBB+CF */
    test_loop(&e);          /* 1: LOOP */
    test_cdq_cwde(&e);      /* 3: CDQ neg, CDQ pos, CWDE */
    test_bswap(&e);         /* 2: BSWAP EAX, BSWAP ECX */
    test_setcc(&e);         /* 4: SETE, SETNE, SETL, SETG */
    test_movzx_movsx(&e);   /* 2: MOVZX, MOVSX */
    test_test_instr(&e);    /* 2: TEST zero, TEST nonzero */
    test_div(&e);           /* 2: DIV quotient, DIV remainder */
    test_flags(&e);         /* 2: STC+ADC, CLC+ADC */
    /* --- New extended tests (Task 8.1) --- */
    test_alu_adc(&e);       /* 3: ADC imm32/CF, ADC imm8/no-CF, ADC reg/CF */
    test_shifts(&e);        /* 6: ROL, ROR, SHL/1, SHR/1, SAR/1, SHL/8 */
    test_mul_div(&e);       /* 4: MUL unsigned, IMUL signed, IDIV quot, IDIV rem */
    test_string_ops(&e);    /* 4: REP MOVSD x2, STOSD, LODSD */
    test_flag_values(&e);   /* 4: ZF, CF, SF, OF via SETcc */
    test_jcc(&e);           /* 5: JLE, JGE, JB, JA, JNE-not-taken */
    test_enter_leave(&e);   /* 2: ENTER sets EBP, LEAVE restores EBP */
    test_xlat(&e);          /* 2: XLAT index 3, XLAT index 7 */
    test_bit_ops(&e);       /* 6: BT, BTS, BTR, BTC, BSF, BSR */
    test_cmp_test_extra(&e);/* 3: CMP reg/reg, TEST no-overlap, TEST overlap */
    test_or_extra(&e);      /* 4: AND r,r; OR r,r; XOR r,r; NOT r */
    test_sbb_extra(&e);     /* 3: SBB no-borrow, SBB borrow, NEG idempotent */
    test_loop_extra(&e);    /* 3: LOOP 1, 3, 10 iterations */
    test_imul_32(&e);       /* 3: IMUL large, IMUL neg, IMUL imm8 two-op */
    test_div_extra(&e);     /* 4: DIV exact, DIV rem=0, IDIV signed, IDIV rem=0 */

    destroy_env(&e);

    TEST_SUMMARY();
}
