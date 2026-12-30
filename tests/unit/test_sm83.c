/*
 * CPU unit tests against a flat 64 KiB bus that counts M-cycles.
 * The CPU is tested in isolation: no gb, no timer, no cartridge.
 */

#include <string.h>

#include "core/sm83.h"
#include "test.h"

#define Z SM83_FLAG_Z
#define N SM83_FLAG_N
#define H SM83_FLAG_H
#define C SM83_FLAG_C

typedef struct machine {
    sm83 cpu;
    uint8_t mem[0x10000]; /* IF at 0xFF0F, IE at 0xFFFF as on the real thing */
    unsigned mcycles;
} machine;

static machine m;

static uint8_t bus_read(void *ctx, uint16_t addr)
{
    machine *mc = ctx;
    mc->mcycles++;
    return mc->mem[addr];
}

static void bus_write(void *ctx, uint16_t addr, uint8_t value)
{
    machine *mc = ctx;
    mc->mcycles++;
    mc->mem[addr] = value;
}

static void bus_idle(void *ctx)
{
    ((machine *)ctx)->mcycles++;
}

static uint8_t bus_irq_pending(void *ctx)
{
    const machine *mc = ctx;
    return mc->mem[0xFFFF] & mc->mem[0xFF0F] & 0x1F;
}

static void bus_irq_ack(void *ctx, unsigned bit)
{
    ((machine *)ctx)->mem[0xFF0F] &= (uint8_t)~(1u << bit);
}

/* Fresh machine with `code` at 0xC000, PC there, SP at 0xDFF0, flags clear. */
static void load(const uint8_t *code, size_t len)
{
    memset(&m, 0, sizeof m);
    m.cpu.bus.ctx = &m;
    m.cpu.bus.read = bus_read;
    m.cpu.bus.write = bus_write;
    m.cpu.bus.idle = bus_idle;
    m.cpu.bus.irq_pending = bus_irq_pending;
    m.cpu.bus.irq_ack = bus_irq_ack;
    /* memset already zeroed every register: no sm83_reset() boot values. */
    m.cpu.pc = 0xC000;
    m.cpu.sp = 0xDFF0;
    memcpy(&m.mem[0xC000], code, len);
}

#define LOAD(...)                                                            \
    do {                                                                     \
        const uint8_t code_[] = { __VA_ARGS__ };                             \
        load(code_, sizeof code_);                                           \
    } while (0)

/* Runs one step and returns the M-cycles it took. */
static unsigned step(void)
{
    const unsigned before = m.mcycles;
    sm83_step(&m.cpu);
    return m.mcycles - before;
}

static void test_add_adc_half_carry(void)
{
    LOAD(0xC6, 0x01); /* ADD A,1 */
    m.cpu.a = 0x0F;
    step();
    CHECK_EQ(m.cpu.a, 0x10);
    CHECK_EQ(m.cpu.f, H);

    LOAD(0xC6, 0x01);
    m.cpu.a = 0xFF;
    step();
    CHECK_EQ(m.cpu.a, 0x00);
    CHECK_EQ(m.cpu.f, Z | H | C);

    /* The carry-in alone must be able to produce the half carry. */
    LOAD(0xCE, 0x00); /* ADC A,0 */
    m.cpu.a = 0x0F;
    m.cpu.f = C;
    step();
    CHECK_EQ(m.cpu.a, 0x10);
    CHECK_EQ(m.cpu.f, H);

    LOAD(0xCE, 0xFF); /* 0x00 + 0xFF + 1 */
    m.cpu.a = 0x00;
    m.cpu.f = C;
    step();
    CHECK_EQ(m.cpu.a, 0x00);
    CHECK_EQ(m.cpu.f, Z | H | C);
}

static void test_sub_sbc_cp(void)
{
    LOAD(0xD6, 0x01); /* SUB 1 */
    m.cpu.a = 0x10;
    step();
    CHECK_EQ(m.cpu.a, 0x0F);
    CHECK_EQ(m.cpu.f, N | H);

    LOAD(0xDE, 0x0F); /* SBC A,0x0F with carry: 0x10 - 0x0F - 1 */
    m.cpu.a = 0x10;
    m.cpu.f = C;
    step();
    CHECK_EQ(m.cpu.a, 0x00);
    CHECK_EQ(m.cpu.f, Z | N | H);

    LOAD(0xDE, 0x00); /* 0x00 - 0x00 - 1: borrow comes only from the carry */
    m.cpu.a = 0x00;
    m.cpu.f = C;
    step();
    CHECK_EQ(m.cpu.a, 0xFF);
    CHECK_EQ(m.cpu.f, N | H | C);

    LOAD(0xFE, 0x42); /* CP: flags only */
    m.cpu.a = 0x42;
    step();
    CHECK_EQ(m.cpu.a, 0x42);
    CHECK_EQ(m.cpu.f, Z | N);
}

static void test_inc_dec(void)
{
    LOAD(0x04); /* INC B keeps C */
    m.cpu.b = 0xFF;
    m.cpu.f = C;
    step();
    CHECK_EQ(m.cpu.b, 0x00);
    CHECK_EQ(m.cpu.f, Z | H | C);

    LOAD(0x05); /* DEC B */
    m.cpu.b = 0x10;
    step();
    CHECK_EQ(m.cpu.b, 0x0F);
    CHECK_EQ(m.cpu.f, N | H);

    LOAD(0x34); /* INC (HL): read + write = 3 M-cycles */
    m.cpu.h = 0xD0; m.cpu.l = 0x00;
    m.mem[0xD000] = 0x0F;
    CHECK_EQ(step(), 3);
    CHECK_EQ(m.mem[0xD000], 0x10);
    CHECK_EQ(m.cpu.f, H);
}

static void test_daa(void)
{
    LOAD(0xC6, 0x38, 0x27); /* ADD A,0x38 ; DAA -> 45 + 38 = 83 */
    m.cpu.a = 0x45;
    step(); step();
    CHECK_EQ(m.cpu.a, 0x83);
    CHECK_EQ(m.cpu.f, 0);

    LOAD(0xD6, 0x38, 0x27); /* SUB 0x38 ; DAA -> 45 - 38 = 07 */
    m.cpu.a = 0x45;
    step(); step();
    CHECK_EQ(m.cpu.a, 0x07);
    CHECK_EQ(m.cpu.f, N);

    LOAD(0xC6, 0x01, 0x27); /* 99 + 01 = (1)00 */
    m.cpu.a = 0x99;
    step(); step();
    CHECK_EQ(m.cpu.a, 0x00);
    CHECK_EQ(m.cpu.f, Z | C);
}

static void test_16bit_arithmetic(void)
{
    LOAD(0x09); /* ADD HL,BC: Z preserved, H from bit 11 */
    m.cpu.h = 0x0F; m.cpu.l = 0xFF;
    m.cpu.b = 0x00; m.cpu.c = 0x01;
    m.cpu.f = Z;
    CHECK_EQ(step(), 2);
    CHECK_EQ(m.cpu.h << 8 | m.cpu.l, 0x1000);
    CHECK_EQ(m.cpu.f, Z | H);

    LOAD(0xE8, 0xFF); /* ADD SP,-1 from 0x0001: flags from unsigned low byte */
    m.cpu.sp = 0x0001;
    m.cpu.f = Z | N;
    CHECK_EQ(step(), 4);
    CHECK_EQ(m.cpu.sp, 0x0000);
    CHECK_EQ(m.cpu.f, H | C);

    LOAD(0xE8, 0xFF); /* ADD SP,-1 from 0x0000: no carries at all */
    m.cpu.sp = 0x0000;
    step();
    CHECK_EQ(m.cpu.sp, 0xFFFF);
    CHECK_EQ(m.cpu.f, 0);

    LOAD(0xF8, 0x08); /* LD HL,SP+8 */
    m.cpu.sp = 0xFFF8;
    CHECK_EQ(step(), 3);
    CHECK_EQ(m.cpu.h << 8 | m.cpu.l, 0x0000);
    CHECK_EQ(m.cpu.sp, 0xFFF8);
    CHECK_EQ(m.cpu.f, H | C);
}

static void test_stack(void)
{
    LOAD(0xF1); /* POP AF: low nibble of F does not exist */
    m.mem[0xDFF0] = 0xFF;
    m.mem[0xDFF1] = 0x12;
    CHECK_EQ(step(), 3);
    CHECK_EQ(m.cpu.a, 0x12);
    CHECK_EQ(m.cpu.f, 0xF0);
    CHECK_EQ(m.cpu.sp, 0xDFF2);

    LOAD(0xC5); /* PUSH BC */
    m.cpu.b = 0x12; m.cpu.c = 0x34;
    CHECK_EQ(step(), 4);
    CHECK_EQ(m.cpu.sp, 0xDFEE);
    CHECK_EQ(m.mem[0xDFEF], 0x12);
    CHECK_EQ(m.mem[0xDFEE], 0x34);

    LOAD(0x08, 0x00, 0xD0); /* LD (0xD000),SP */
    CHECK_EQ(step(), 5);
    CHECK_EQ(m.mem[0xD000], 0xF0);
    CHECK_EQ(m.mem[0xD001], 0xDF);
}

static void test_cb(void)
{
    LOAD(0xCB, 0x11); /* RL C */
    m.cpu.c = 0x80;
    CHECK_EQ(step(), 2);
    CHECK_EQ(m.cpu.c, 0x00);
    CHECK_EQ(m.cpu.f, Z | C);

    LOAD(0x17); /* RLA: same rotation but Z is never set */
    m.cpu.a = 0x80;
    CHECK_EQ(step(), 1);
    CHECK_EQ(m.cpu.a, 0x00);
    CHECK_EQ(m.cpu.f, C);

    LOAD(0xCB, 0x2F); /* SRA A keeps the sign bit */
    m.cpu.a = 0x81;
    step();
    CHECK_EQ(m.cpu.a, 0xC0);
    CHECK_EQ(m.cpu.f, C);

    LOAD(0xCB, 0x37); /* SWAP A */
    m.cpu.a = 0xF1;
    m.cpu.f = C;
    step();
    CHECK_EQ(m.cpu.a, 0x1F);
    CHECK_EQ(m.cpu.f, 0);

    LOAD(0xCB, 0x7E); /* BIT 7,(HL): 3 M-cycles, no write, C preserved */
    m.cpu.h = 0xD0;
    m.cpu.f = C;
    CHECK_EQ(step(), 3);
    CHECK_EQ(m.cpu.f, Z | H | C);

    LOAD(0xCB, 0xFE); /* SET 7,(HL): 4 M-cycles */
    m.cpu.h = 0xD0;
    CHECK_EQ(step(), 4);
    CHECK_EQ(m.mem[0xD000], 0x80);

    LOAD(0xCB, 0x86); /* RES 0,(HL) */
    m.cpu.h = 0xD0;
    m.mem[0xD000] = 0xFF;
    CHECK_EQ(step(), 4);
    CHECK_EQ(m.mem[0xD000], 0xFE);
}

static void test_control_flow_timing(void)
{
    LOAD(0x00);
    CHECK_EQ(step(), 1);

    LOAD(0x36, 0x55); /* LD (HL),d8 */
    m.cpu.h = 0xD0;
    CHECK_EQ(step(), 3);

    LOAD(0x18, 0xFE); /* JR -2 */
    CHECK_EQ(step(), 3);
    CHECK_EQ(m.cpu.pc, 0xC000);

    LOAD(0x20, 0x10); /* JR NZ taken / not taken */
    CHECK_EQ(step(), 3);
    CHECK_EQ(m.cpu.pc, 0xC012);
    LOAD(0x20, 0x10);
    m.cpu.f = Z;
    CHECK_EQ(step(), 2);
    CHECK_EQ(m.cpu.pc, 0xC002);

    LOAD(0xC3, 0x34, 0x12); /* JP */
    CHECK_EQ(step(), 4);
    CHECK_EQ(m.cpu.pc, 0x1234);
    LOAD(0xCA, 0x34, 0x12); /* JP Z not taken */
    CHECK_EQ(step(), 3);
    LOAD(0xE9); /* JP HL */
    CHECK_EQ(step(), 1);

    LOAD(0xCD, 0x00, 0xD0); /* CALL then RET */
    m.mem[0xD000] = 0xC9;
    CHECK_EQ(step(), 6);
    CHECK_EQ(m.cpu.pc, 0xD000);
    CHECK_EQ(m.mem[0xDFEF], 0xC0);
    CHECK_EQ(m.mem[0xDFEE], 0x03);
    CHECK_EQ(step(), 4);
    CHECK_EQ(m.cpu.pc, 0xC003);

    LOAD(0xC4, 0x00, 0xD0); /* CALL NZ taken / CALL Z not taken */
    CHECK_EQ(step(), 6);
    LOAD(0xCC, 0x00, 0xD0);
    CHECK_EQ(step(), 3);

    LOAD(0xC0); /* RET NZ taken / RET Z not taken */
    CHECK_EQ(step(), 5);
    LOAD(0xC8);
    CHECK_EQ(step(), 2);

    LOAD(0xEF); /* RST 28h */
    CHECK_EQ(step(), 4);
    CHECK_EQ(m.cpu.pc, 0x0028);

    LOAD(0x03); /* INC BC */
    CHECK_EQ(step(), 2);
    LOAD(0xF9); /* LD SP,HL */
    CHECK_EQ(step(), 2);
    LOAD(0xF0, 0x80); /* LDH A,(a8) */
    CHECK_EQ(step(), 3);
    LOAD(0xFA, 0x00, 0xD0); /* LD A,(a16) */
    CHECK_EQ(step(), 4);
}

static void test_interrupt_dispatch(void)
{
    LOAD(0x00);
    m.cpu.ime = true;
    m.mem[0xFFFF] = 0x1F;
    m.mem[0xFF0F] = 0x14; /* timer + joypad: timer has priority */
    CHECK_EQ(step(), 5);
    CHECK_EQ(m.cpu.pc, 0x0050);
    CHECK(!m.cpu.ime);
    CHECK_EQ(m.mem[0xFF0F], 0x10); /* only the served request is acknowledged */
    CHECK_EQ(m.mem[0xDFEF], 0xC0);
    CHECK_EQ(m.mem[0xDFEE], 0x00);

    LOAD(0x00); /* requested but not enabled in IE: nothing happens */
    m.cpu.ime = true;
    m.mem[0xFF0F] = 0x01;
    CHECK_EQ(step(), 1);
    CHECK_EQ(m.cpu.pc, 0xC001);

    /* Pushing PC high onto IE cancels the dispatch: PC = 0x0000. */
    LOAD(0x00);
    m.cpu.pc = 0x0200; /* high byte 0x02 does not enable the timer bit */
    m.cpu.sp = 0x0000;
    m.cpu.ime = true;
    m.mem[0xFFFF] = 0x04;
    m.mem[0xFF0F] = 0x04;
    CHECK_EQ(step(), 5);
    CHECK_EQ(m.cpu.pc, 0x0000);
    CHECK_EQ(m.mem[0xFF0F], 0x04);
}

static void test_ei_di_reti(void)
{
    LOAD(0xFB, 0x00, 0x00); /* EI ; NOP ; NOP */
    m.mem[0xFFFF] = 0x01;
    m.mem[0xFF0F] = 0x01;
    step();
    CHECK(!m.cpu.ime); /* not yet */
    step();            /* the instruction after EI always runs */
    CHECK_EQ(m.cpu.pc, 0xC002);
    CHECK(m.cpu.ime);
    CHECK_EQ(step(), 5);
    CHECK_EQ(m.cpu.pc, 0x0040);
    CHECK_EQ(m.mem[0xDFEE], 0x02);

    LOAD(0xFB, 0xF3, 0x00); /* EI ; DI never opens a window */
    m.mem[0xFFFF] = 0x01;
    m.mem[0xFF0F] = 0x01;
    step(); step(); step();
    CHECK(!m.cpu.ime);
    CHECK_EQ(m.cpu.pc, 0xC003);

    LOAD(0xD9, 0x00); /* RETI enables IME with no delay */
    m.mem[0xDFF0] = 0x01;
    m.mem[0xDFF1] = 0xC0;
    m.mem[0xFFFF] = 0x01;
    m.mem[0xFF0F] = 0x01;
    CHECK_EQ(step(), 4);
    CHECK(m.cpu.ime);
    step();
    CHECK_EQ(m.cpu.pc, 0x0040);
}

static void test_halt(void)
{
    LOAD(0x76, 0x3C); /* HALT ; INC A -- wakes with IME=0, no dispatch */
    m.mem[0xFFFF] = 0x04;
    step();
    CHECK(m.cpu.halted);
    CHECK_EQ(step(), 1);
    CHECK(m.cpu.halted);
    m.mem[0xFF0F] = 0x04;
    step();
    CHECK(!m.cpu.halted);
    CHECK_EQ(m.cpu.a, 0x01);
    CHECK_EQ(m.mem[0xFF0F], 0x04);

    LOAD(0x76, 0x3C); /* HALT bug: INC A is executed twice */
    m.mem[0xFFFF] = 0x04;
    m.mem[0xFF0F] = 0x04;
    step();
    CHECK(!m.cpu.halted);
    step();
    CHECK_EQ(m.cpu.pc, 0xC001);
    step();
    CHECK_EQ(m.cpu.pc, 0xC002);
    CHECK_EQ(m.cpu.a, 0x02);

    LOAD(0xFB, 0x76, 0x00); /* EI ; HALT with a pending IRQ returns to HALT */
    m.mem[0xFFFF] = 0x04;
    m.mem[0xFF0F] = 0x04;
    step(); step(); step();
    CHECK_EQ(m.cpu.pc, 0x0050);
    CHECK_EQ(m.mem[0xDFEE], 0x01);
}

static void test_illegal_opcode_locks(void)
{
    LOAD(0xD3, 0x3C);
    step();
    CHECK(m.cpu.locked);
    CHECK_EQ(step(), 1);
    CHECK_EQ(m.cpu.a, 0x00);
}

int main(void)
{
    RUN(test_add_adc_half_carry);
    RUN(test_sub_sbc_cp);
    RUN(test_inc_dec);
    RUN(test_daa);
    RUN(test_16bit_arithmetic);
    RUN(test_stack);
    RUN(test_cb);
    RUN(test_control_flow_timing);
    RUN(test_interrupt_dispatch);
    RUN(test_ei_di_reti);
    RUN(test_halt);
    RUN(test_illegal_opcode_locks);
    return TEST_SUMMARY();
}
