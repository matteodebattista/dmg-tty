#include "core/sm83.h"

#include "core/irq.h"

/*
 * Decoding follows the classic octal layout of the opcode byte:
 *
 *     7 6 | 5 4 3 | 2 1 0
 *      x  |   y   |   z          p = y >> 1, q = y & 1
 *
 * which collapses the 256 + 256 opcodes into a handful of regular groups.
 * M-cycle counts are never stored in a table: they emerge from the bus
 * accesses (rd/wr/idle) each instruction performs, in hardware order.
 */

#define FZ SM83_FLAG_Z
#define FN SM83_FLAG_N
#define FH SM83_FLAG_H
#define FC SM83_FLAG_C

/* ------------------------------------------------------------------ bus */

static inline uint8_t rd(sm83 *cpu, uint16_t addr)
{
    return cpu->bus.read(cpu->bus.ctx, addr);
}

static inline void wr(sm83 *cpu, uint16_t addr, uint8_t value)
{
    cpu->bus.write(cpu->bus.ctx, addr, value);
}

static inline void idle(sm83 *cpu)
{
    cpu->bus.idle(cpu->bus.ctx);
}

static inline uint8_t pending(sm83 *cpu)
{
    return cpu->bus.irq_pending(cpu->bus.ctx) & IRQ_MASK;
}

static uint8_t fetch8(sm83 *cpu)
{
    return rd(cpu, cpu->pc++);
}

static uint16_t fetch16(sm83 *cpu)
{
    uint8_t lo = fetch8(cpu);
    uint8_t hi = fetch8(cpu);
    return (uint16_t)(lo | (hi << 8));
}

/* Callers add the internal M-cycle that precedes a push where needed. */
static void push16(sm83 *cpu, uint16_t value)
{
    wr(cpu, --cpu->sp, (uint8_t)(value >> 8));
    wr(cpu, --cpu->sp, (uint8_t)value);
}

static uint16_t pop16(sm83 *cpu)
{
    uint8_t lo = rd(cpu, cpu->sp++);
    uint8_t hi = rd(cpu, cpu->sp++);
    return (uint16_t)(lo | (hi << 8));
}

/* ------------------------------------------------------------ registers */

static inline uint16_t get_bc(const sm83 *cpu) { return (uint16_t)(cpu->b << 8 | cpu->c); }
static inline uint16_t get_de(const sm83 *cpu) { return (uint16_t)(cpu->d << 8 | cpu->e); }
static inline uint16_t get_hl(const sm83 *cpu) { return (uint16_t)(cpu->h << 8 | cpu->l); }

static inline void set_hl(sm83 *cpu, uint16_t v)
{
    cpu->h = (uint8_t)(v >> 8);
    cpu->l = (uint8_t)v;
}

/* r8 table: B C D E H L (HL) A. Index 6 costs one M-cycle of bus access. */
static uint8_t get_r8(sm83 *cpu, unsigned idx)
{
    switch (idx) {
    case 0: return cpu->b;
    case 1: return cpu->c;
    case 2: return cpu->d;
    case 3: return cpu->e;
    case 4: return cpu->h;
    case 5: return cpu->l;
    case 6: return rd(cpu, get_hl(cpu));
    default: return cpu->a;
    }
}

static void set_r8(sm83 *cpu, unsigned idx, uint8_t v)
{
    switch (idx) {
    case 0: cpu->b = v; break;
    case 1: cpu->c = v; break;
    case 2: cpu->d = v; break;
    case 3: cpu->e = v; break;
    case 4: cpu->h = v; break;
    case 5: cpu->l = v; break;
    case 6: wr(cpu, get_hl(cpu), v); break;
    default: cpu->a = v; break;
    }
}

/* r16 table: BC DE HL SP. */
static uint16_t get_rp(const sm83 *cpu, unsigned idx)
{
    switch (idx) {
    case 0: return get_bc(cpu);
    case 1: return get_de(cpu);
    case 2: return get_hl(cpu);
    default: return cpu->sp;
    }
}

static void set_rp(sm83 *cpu, unsigned idx, uint16_t v)
{
    switch (idx) {
    case 0: cpu->b = (uint8_t)(v >> 8); cpu->c = (uint8_t)v; break;
    case 1: cpu->d = (uint8_t)(v >> 8); cpu->e = (uint8_t)v; break;
    case 2: set_hl(cpu, v); break;
    default: cpu->sp = v; break;
    }
}

/* Condition table: NZ Z NC C. */
static bool cond(const sm83 *cpu, unsigned idx)
{
    switch (idx) {
    case 0: return !(cpu->f & FZ);
    case 1: return (cpu->f & FZ) != 0;
    case 2: return !(cpu->f & FC);
    default: return (cpu->f & FC) != 0;
    }
}

static inline void set_flags(sm83 *cpu, bool z, bool n, bool h, bool c)
{
    cpu->f = (uint8_t)((z ? FZ : 0) | (n ? FN : 0) | (h ? FH : 0) | (c ? FC : 0));
}

/* ------------------------------------------------------------------ ALU */

/*
 * 8-bit ALU, operation table: ADD ADC SUB SBC AND XOR OR CP.
 *
 * CRITICAL (half-carry): H is the carry/borrow between bit 3 and bit 4, and
 * for ADC/SBC the incoming carry takes part in it. Computing H from
 * (a & 0xF) and (v & 0xF) alone and forgetting `cy` is the classic bug that
 * only shows up in DAA-heavy code (scores, BCD counters).
 */
static void alu(sm83 *cpu, unsigned op, uint8_t v)
{
    const unsigned a = cpu->a;
    unsigned cy, r;

    switch (op) {
    case 0: /* ADD */
    case 1: /* ADC */
        cy = (op == 1 && (cpu->f & FC)) ? 1 : 0;
        r = a + v + cy;
        set_flags(cpu, (r & 0xFF) == 0, false, (a & 0xF) + (v & 0xF) + cy > 0xF, r > 0xFF);
        cpu->a = (uint8_t)r;
        break;
    case 2: /* SUB */
    case 3: /* SBC */
    case 7: /* CP: SUB that discards the result */
        cy = (op == 3 && (cpu->f & FC)) ? 1 : 0;
        r = a - v - cy;
        set_flags(cpu, (r & 0xFF) == 0, true, (a & 0xF) < (v & 0xF) + cy, a < v + cy);
        if (op != 7)
            cpu->a = (uint8_t)r;
        break;
    case 4: /* AND: H is always set */
        cpu->a &= v;
        set_flags(cpu, cpu->a == 0, false, true, false);
        break;
    case 5: /* XOR */
        cpu->a ^= v;
        set_flags(cpu, cpu->a == 0, false, false, false);
        break;
    default: /* OR */
        cpu->a |= v;
        set_flags(cpu, cpu->a == 0, false, false, false);
        break;
    }
}

/* INC/DEC r8 leave the carry flag untouched. */
static uint8_t inc8(sm83 *cpu, uint8_t v)
{
    uint8_t r = (uint8_t)(v + 1);
    cpu->f = (uint8_t)((cpu->f & FC) | (r == 0 ? FZ : 0) | ((v & 0xF) == 0xF ? FH : 0));
    return r;
}

static uint8_t dec8(sm83 *cpu, uint8_t v)
{
    uint8_t r = (uint8_t)(v - 1);
    cpu->f = (uint8_t)((cpu->f & FC) | FN | (r == 0 ? FZ : 0) | ((v & 0xF) == 0 ? FH : 0));
    return r;
}

/* ADD HL,rr: Z preserved, H is the carry out of bit 11, C out of bit 15. */
static void add_hl(sm83 *cpu, uint16_t v)
{
    const unsigned hl = get_hl(cpu);
    const unsigned r = hl + v;
    cpu->f = (uint8_t)((cpu->f & FZ) | ((hl & 0xFFF) + (v & 0xFFF) > 0xFFF ? FH : 0) |
                       (r > 0xFFFF ? FC : 0));
    set_hl(cpu, (uint16_t)r);
    idle(cpu);
}

/*
 * SP + signed 8-bit offset (ADD SP,e8 and LD HL,SP+e8).
 *
 * CRITICAL: although the offset is sign-extended for the result, H and C are
 * computed as for an UNSIGNED 8-bit add on the low byte of SP (carry out of
 * bit 3 and bit 7). Z and N are always cleared.
 */
static uint16_t add_sp_rel(sm83 *cpu, uint8_t e)
{
    const unsigned sp = cpu->sp;
    set_flags(cpu, false, false, (sp & 0xF) + (e & 0xF) > 0xF, (sp & 0xFF) + e > 0xFF);
    return (uint16_t)(sp + (int8_t)e);
}

/*
 * DAA: fix A after a BCD add/sub. It relies on N (what the last operation
 * was) and H/C (what it carried). After a subtraction only the flags decide
 * the correction, never the value of A. H is always cleared; C is sticky.
 */
static void daa(sm83 *cpu)
{
    unsigned a = cpu->a;
    bool carry = (cpu->f & FC) != 0;

    if (cpu->f & FN) {
        if (cpu->f & FH)
            a -= 0x06;
        if (carry)
            a -= 0x60;
    } else {
        if ((cpu->f & FH) || (a & 0xF) > 0x09)
            a += 0x06;
        if (carry || cpu->a > 0x99) {
            a += 0x60;
            carry = true;
        }
    }
    cpu->a = (uint8_t)a;
    cpu->f = (uint8_t)((cpu->f & FN) | (cpu->a == 0 ? FZ : 0) | (carry ? FC : 0));
}

/* Rotate/shift table shared by the CB page: RLC RRC RL RR SLA SRA SWAP SRL. */
static uint8_t rot(sm83 *cpu, unsigned op, uint8_t v)
{
    const unsigned old_c = (cpu->f & FC) ? 1 : 0;
    unsigned c, r;

    switch (op) {
    case 0: c = v >> 7; r = (unsigned)(v << 1) | c; break;
    case 1: c = v & 1; r = (unsigned)(v >> 1) | (c << 7); break;
    case 2: c = v >> 7; r = (unsigned)(v << 1) | old_c; break;
    case 3: c = v & 1; r = (unsigned)(v >> 1) | (old_c << 7); break;
    case 4: c = v >> 7; r = (unsigned)(v << 1); break;
    case 5: c = v & 1; r = (unsigned)(v >> 1) | (v & 0x80u); break;
    case 6: c = 0; r = (unsigned)(v << 4) | (unsigned)(v >> 4); break;
    default: c = v & 1; r = v >> 1; break;
    }
    r &= 0xFF;
    set_flags(cpu, r == 0, false, false, c != 0);
    return (uint8_t)r;
}

/*
 * CB-prefixed page. Fully regular: x selects rot/BIT/RES/SET, y the
 * operation or bit number, z the operand.
 *
 * CRITICAL (timing): with z == 6 the operand is (HL). get_r8/set_r8 perform
 * the bus accesses, so rot/RES/SET (HL) take 4 M-cycles (read + write back)
 * while BIT n,(HL) takes only 3 because it never writes.
 */
static void exec_cb(sm83 *cpu)
{
    const uint8_t op = fetch8(cpu);
    const unsigned x = op >> 6, y = (op >> 3) & 7, z = op & 7;
    const uint8_t v = get_r8(cpu, z);

    switch (x) {
    case 0:
        set_r8(cpu, z, rot(cpu, y, v));
        break;
    case 1: /* BIT: C preserved, H set, Z = complement of the tested bit */
        cpu->f = (uint8_t)((cpu->f & FC) | FH | ((v >> y) & 1 ? 0 : FZ));
        break;
    case 2:
        set_r8(cpu, z, (uint8_t)(v & ~(1u << y)));
        break;
    default:
        set_r8(cpu, z, (uint8_t)(v | (1u << y)));
        break;
    }
}

/* ----------------------------------------------------------- control flow */

static void jr(sm83 *cpu, bool taken)
{
    const int8_t e = (int8_t)fetch8(cpu);
    if (taken) {
        idle(cpu);
        cpu->pc = (uint16_t)(cpu->pc + e);
    }
}

static void call(sm83 *cpu, bool taken)
{
    const uint16_t addr = fetch16(cpu);
    if (taken) {
        idle(cpu);
        push16(cpu, cpu->pc);
        cpu->pc = addr;
    }
}

static void ret(sm83 *cpu)
{
    cpu->pc = pop16(cpu);
    idle(cpu);
}

/*
 * HALT.
 *
 * CRITICAL (HALT bug): if HALT runs with IME=0 while an interrupt is already
 * pending (IE & IF != 0), the CPU does not halt and fails to increment PC on
 * the next fetch, so the byte after HALT is executed twice.
 * Special case `EI; HALT` with a pending interrupt: IME rises right after
 * HALT, the interrupt is taken, and the pushed return address is HALT itself.
 */
static void halt(sm83 *cpu)
{
    if (!cpu->ime && pending(cpu)) {
        if (cpu->ime_scheduled)
            cpu->pc--;
        else
            cpu->halt_bug = true;
    } else {
        cpu->halted = true;
    }
}

/* -------------------------------------------------------------- decoding */

static void exec_x0(sm83 *cpu, unsigned y, unsigned z, unsigned p, unsigned q)
{
    switch (z) {
    case 0:
        switch (y) {
        case 0: /* NOP */
            break;
        case 1: { /* LD (a16),SP */
            const uint16_t addr = fetch16(cpu);
            wr(cpu, addr, (uint8_t)cpu->sp);
            wr(cpu, (uint16_t)(addr + 1), (uint8_t)(cpu->sp >> 8));
            break;
        }
        case 2: /* STOP: 2-byte opcode, the second byte is skipped */
            /*
             * Simplification: we enter a low-power state left on a joypad
             * interrupt request. The oscillator is not actually halted (the
             * rest of the machine keeps ticking), DIV is reset via bus.stop.
             */
            cpu->pc++;
            cpu->stopped = true;
            if (cpu->bus.stop)
                cpu->bus.stop(cpu->bus.ctx);
            break;
        case 3: /* JR e8 */
            jr(cpu, true);
            break;
        default: /* JR cc,e8 */
            jr(cpu, cond(cpu, y - 4));
            break;
        }
        break;
    case 1:
        if (q == 0)
            set_rp(cpu, p, fetch16(cpu)); /* LD rr,d16 */
        else
            add_hl(cpu, get_rp(cpu, p)); /* ADD HL,rr */
        break;
    case 2: { /* LD (BC|DE|HL+|HL-),A and the reverse */
        const uint16_t addr = p == 0 ? get_bc(cpu) : p == 1 ? get_de(cpu) : get_hl(cpu);
        if (q == 0)
            wr(cpu, addr, cpu->a);
        else
            cpu->a = rd(cpu, addr);
        if (p == 2)
            set_hl(cpu, (uint16_t)(addr + 1));
        else if (p == 3)
            set_hl(cpu, (uint16_t)(addr - 1));
        break;
    }
    case 3: /* INC rr / DEC rr: no flags, one internal M-cycle */
        set_rp(cpu, p, (uint16_t)(get_rp(cpu, p) + (q ? -1 : 1)));
        idle(cpu);
        break;
    case 4:
        set_r8(cpu, y, inc8(cpu, get_r8(cpu, y)));
        break;
    case 5:
        set_r8(cpu, y, dec8(cpu, get_r8(cpu, y)));
        break;
    case 6: /* LD r,d8 */
        set_r8(cpu, y, fetch8(cpu));
        break;
    default:
        switch (y) {
        case 0: case 1: case 2: case 3:
            /* RLCA RRCA RLA RRA: like the CB versions but Z is always 0. */
            cpu->a = rot(cpu, y, cpu->a);
            cpu->f &= (uint8_t)~FZ;
            break;
        case 4:
            daa(cpu);
            break;
        case 5: /* CPL */
            cpu->a = (uint8_t)~cpu->a;
            cpu->f |= FN | FH;
            break;
        case 6: /* SCF */
            cpu->f = (uint8_t)((cpu->f & FZ) | FC);
            break;
        default: /* CCF */
            cpu->f = (uint8_t)((cpu->f & (FZ | FC)) ^ FC);
            break;
        }
        break;
    }
}

static void exec_x3(sm83 *cpu, unsigned y, unsigned z, unsigned p, unsigned q)
{
    switch (z) {
    case 0:
        switch (y) {
        case 0: case 1: case 2: case 3: /* RET cc: 2 M-cycles, 5 if taken */
            idle(cpu);
            if (cond(cpu, y))
                ret(cpu);
            break;
        case 4: /* LDH (a8),A */
            wr(cpu, (uint16_t)(0xFF00 | fetch8(cpu)), cpu->a);
            break;
        case 5: /* ADD SP,e8 */
            cpu->sp = add_sp_rel(cpu, fetch8(cpu));
            idle(cpu);
            idle(cpu);
            break;
        case 6: /* LDH A,(a8) */
            cpu->a = rd(cpu, (uint16_t)(0xFF00 | fetch8(cpu)));
            break;
        default: /* LD HL,SP+e8 */
            set_hl(cpu, add_sp_rel(cpu, fetch8(cpu)));
            idle(cpu);
            break;
        }
        break;
    case 1:
        if (q == 0) { /* POP BC|DE|HL|AF */
            const uint16_t v = pop16(cpu);
            if (p == 3) {
                cpu->a = (uint8_t)(v >> 8);
                cpu->f = (uint8_t)(v & 0xF0); /* low nibble of F is hardwired to 0 */
            } else {
                set_rp(cpu, p, v);
            }
        } else {
            switch (p) {
            case 0:
                ret(cpu);
                break;
            case 1: /* RETI: unlike EI, IME is enabled immediately */
                ret(cpu);
                cpu->ime = true;
                break;
            case 2: /* JP HL */
                cpu->pc = get_hl(cpu);
                break;
            default: /* LD SP,HL */
                cpu->sp = get_hl(cpu);
                idle(cpu);
                break;
            }
        }
        break;
    case 2:
        switch (y) {
        case 0: case 1: case 2: case 3: { /* JP cc,a16 */
            const uint16_t addr = fetch16(cpu);
            if (cond(cpu, y)) {
                idle(cpu);
                cpu->pc = addr;
            }
            break;
        }
        case 4: /* LD (FF00+C),A */
            wr(cpu, (uint16_t)(0xFF00 | cpu->c), cpu->a);
            break;
        case 5: /* LD (a16),A */
            wr(cpu, fetch16(cpu), cpu->a);
            break;
        case 6: /* LD A,(FF00+C) */
            cpu->a = rd(cpu, (uint16_t)(0xFF00 | cpu->c));
            break;
        default: /* LD A,(a16) */
            cpu->a = rd(cpu, fetch16(cpu));
            break;
        }
        break;
    case 3:
        switch (y) {
        case 0: { /* JP a16 */
            const uint16_t addr = fetch16(cpu);
            idle(cpu);
            cpu->pc = addr;
            break;
        }
        case 1:
            exec_cb(cpu);
            break;
        case 6: /* DI: immediate, also cancels a pending EI */
            cpu->ime = false;
            cpu->ime_scheduled = false;
            break;
        case 7: /* EI: delayed by one instruction, see sm83_step */
            cpu->ime_scheduled = true;
            break;
        default: /* 0xD3 0xDB 0xE3 0xEB */
            cpu->locked = true;
            break;
        }
        break;
    case 4:
        if (y < 4)
            call(cpu, cond(cpu, y)); /* CALL cc,a16 */
        else
            cpu->locked = true; /* 0xE4 0xEC 0xF4 0xFC */
        break;
    case 5:
        if (q == 0) { /* PUSH BC|DE|HL|AF */
            idle(cpu);
            push16(cpu, p == 3 ? (uint16_t)(cpu->a << 8 | cpu->f) : get_rp(cpu, p));
        } else if (p == 0) {
            call(cpu, true);
        } else {
            cpu->locked = true; /* 0xDD 0xED 0xFD */
        }
        break;
    case 6: /* ALU A,d8 */
        alu(cpu, y, fetch8(cpu));
        break;
    default: /* RST */
        idle(cpu);
        push16(cpu, cpu->pc);
        cpu->pc = (uint16_t)(y * 8);
        break;
    }
}

static void execute(sm83 *cpu, uint8_t op)
{
    const unsigned x = op >> 6, y = (op >> 3) & 7, z = op & 7;

    switch (x) {
    case 0:
        exec_x0(cpu, y, z, y >> 1, y & 1);
        break;
    case 1:
        if (op == 0x76)
            halt(cpu);
        else
            set_r8(cpu, y, get_r8(cpu, z)); /* LD r,r' */
        break;
    case 2:
        alu(cpu, y, get_r8(cpu, z));
        break;
    default:
        exec_x3(cpu, y, z, y >> 1, y & 1);
        break;
    }
}

/* ------------------------------------------------------------ interrupts */

/*
 * Interrupt dispatch: 5 M-cycles (2 internal, push PC high, push PC low,
 * jump). Priority is the lowest set bit of IE & IF.
 *
 * CRITICAL: the vector is chosen AFTER the high byte of PC is pushed. If
 * that push lands on IE (SP = 0x0000) and disables the interrupt, another
 * pending one is taken instead, or PC becomes 0x0000 if none is left
 * (the dispatch is "cancelled" but IME stays cleared).
 */
static void service_interrupt(sm83 *cpu)
{
    uint8_t irqs;

    cpu->ime = false;
    cpu->ime_scheduled = false;
    idle(cpu);
    idle(cpu);
    wr(cpu, --cpu->sp, (uint8_t)(cpu->pc >> 8));
    irqs = pending(cpu);
    wr(cpu, --cpu->sp, (uint8_t)cpu->pc);

    if (irqs) {
        unsigned bit = 0;
        while (!(irqs & (1u << bit)))
            bit++;
        cpu->bus.irq_ack(cpu->bus.ctx, bit);
        cpu->pc = (uint16_t)(0x40 + 8 * bit);
    } else {
        cpu->pc = 0x0000;
    }
    idle(cpu);
}

void sm83_reset(sm83 *cpu)
{
    /* DMG (not DMG0/MGB) register values at the end of the boot ROM. */
    cpu->a = 0x01; cpu->f = 0xB0;
    cpu->b = 0x00; cpu->c = 0x13;
    cpu->d = 0x00; cpu->e = 0xD8;
    cpu->h = 0x01; cpu->l = 0x4D;
    cpu->sp = 0xFFFE;
    cpu->pc = 0x0100;
    cpu->ime = cpu->ime_scheduled = false;
    cpu->halted = cpu->halt_bug = cpu->stopped = cpu->locked = false;
}

void sm83_step(sm83 *cpu)
{
    bool enable_ime;
    uint8_t op;

    if (cpu->locked) {
        idle(cpu);
        return;
    }
    if (cpu->stopped) {
        if (!(pending(cpu) & IRQ_JOYPAD)) {
            idle(cpu);
            return;
        }
        cpu->stopped = false;
    }
    if (cpu->halted) {
        /* HALT ends as soon as IE & IF != 0, regardless of IME. */
        if (!pending(cpu)) {
            idle(cpu);
            return;
        }
        cpu->halted = false;
    }

    /* Interrupts are sampled at instruction boundaries only. */
    if (cpu->ime && pending(cpu)) {
        service_interrupt(cpu);
        return;
    }

    /*
     * CRITICAL (EI delay): EI only schedules IME. It becomes effective after
     * the instruction FOLLOWING EI has run, so `EI; RET` or `EI; DI` cannot
     * be interrupted in between. We latch the request before executing: an
     * EI executed right now must not enable IME at the end of this step.
     */
    enable_ime = cpu->ime_scheduled;

    op = rd(cpu, cpu->pc);
    if (cpu->halt_bug)
        cpu->halt_bug = false;
    else
        cpu->pc++;
    execute(cpu, op);

    if (enable_ime && cpu->ime_scheduled) { /* still set unless DI ran */
        cpu->ime = true;
        cpu->ime_scheduled = false;
    }
}
