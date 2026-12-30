#include "core/serial.h"

#include "core/irq.h"

/* Internal clock is 8192 Hz: 512 T-cycles per bit, 8 bits per transfer. */
#define SERIAL_TRANSFER_TCYCLES (8u * 512u)

void gb_serial_reset(gb_serial *s)
{
    s->sb = 0x00;
    s->sc = 0x00;
    s->remaining = 0;
}

uint8_t gb_serial_tick(gb_serial *s, unsigned tcycles)
{
    if (s->remaining == 0)
        return 0;
    if (s->remaining > tcycles) {
        s->remaining -= tcycles;
        return 0;
    }
    /* Transfer complete: with nothing connected, 1s are shifted in. */
    s->remaining = 0;
    s->sb = 0xFF;
    s->sc &= 0x7F;
    return IRQ_SERIAL;
}

uint8_t gb_serial_read(const gb_serial *s, uint16_t addr)
{
    return addr == 0xFF01 ? s->sb : (uint8_t)(s->sc | 0x7E);
}

void gb_serial_write(gb_serial *s, uint16_t addr, uint8_t value)
{
    if (addr == 0xFF01) {
        s->sb = value;
        return;
    }
    s->sc = value & 0x81;
    if ((value & 0x81) == 0x81) {
        /*
         * Start with the internal clock. The byte is reported at the START
         * of the transfer: test ROMs do not always wait for completion
         * before loading the next character into SB.
         */
        s->remaining = SERIAL_TRANSFER_TCYCLES;
        if (s->sink)
            s->sink(s->sink_user, s->sb);
    } else {
        /* External clock never arrives without a partner. */
        s->remaining = 0;
    }
}
