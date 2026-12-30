#ifndef DMG_CORE_IRQ_H
#define DMG_CORE_IRQ_H

/*
 * Interrupt request bits, as laid out in IF (0xFF0F) and IE (0xFFFF).
 * Bit number == priority (bit 0 is served first) and vector = 0x40 + 8 * bit.
 */
enum {
    IRQ_VBLANK = 0x01,
    IRQ_STAT   = 0x02,
    IRQ_TIMER  = 0x04,
    IRQ_SERIAL = 0x08,
    IRQ_JOYPAD = 0x10,
    IRQ_MASK   = 0x1F
};

#endif
