#include <string.h>

#include "core/gb.h"

/*
 * Save state layout:
 *
 *   header | raw `gb` struct | mapper registers | cartridge RAM
 *
 * The `gb` struct is copied verbatim, so the handful of pointers it holds
 * (CPU bus callbacks, cartridge, serial sink) are meaningless in the file:
 * on load they are taken from the live machine, never from the snapshot.
 */

#define STATE_MAGIC 0x53474D44u /* "DMGS" */
#define STATE_VERSION 1u

typedef struct state_header {
    uint32_t magic;
    uint32_t version;
    uint32_t gb_size;     /* sizeof(gb): catches layout changes between builds */
    uint32_t mapper_size;
    uint32_t ram_size;
    uint16_t rom_checksum; /* header bytes 0x14E-0x14F: same game? */
    uint8_t cart_type;
    uint8_t reserved;
} state_header;

static state_header make_header(const gb *g)
{
    state_header h;

    memset(&h, 0, sizeof h);
    h.magic = STATE_MAGIC;
    h.version = STATE_VERSION;
    h.gb_size = (uint32_t)sizeof(gb);
    h.mapper_size = (uint32_t)sizeof g->cart->m;
    h.ram_size = (uint32_t)g->cart->ram_size;
    h.rom_checksum = (uint16_t)(g->cart->rom[0x14E] << 8 | g->cart->rom[0x14F]);
    h.cart_type = g->cart->type;
    return h;
}

size_t gb_state_size(const gb *g)
{
    return sizeof(state_header) + sizeof(gb) + sizeof g->cart->m + g->cart->ram_size;
}

size_t gb_state_save(const gb *g, uint8_t *buf, size_t cap)
{
    const state_header h = make_header(g);
    const size_t size = gb_state_size(g);
    uint8_t *p = buf;

    if (cap < size)
        return 0;
    memcpy(p, &h, sizeof h);
    p += sizeof h;
    memcpy(p, g, sizeof *g);
    p += sizeof *g;
    memcpy(p, &g->cart->m, sizeof g->cart->m);
    p += sizeof g->cart->m;
    if (g->cart->ram_size)
        memcpy(p, g->cart->ram, g->cart->ram_size);
    return size;
}

bool gb_state_load(gb *g, const uint8_t *buf, size_t len)
{
    const state_header expected = make_header(g);
    const sm83_bus bus = g->cpu.bus;
    gb_cart *const cart = g->cart;
    const gb_serial_sink sink = g->serial.sink;
    void *const sink_user = g->serial.sink_user;
    const uint8_t *p = buf;

    /* The header is fully determined by the build and the inserted ROM. */
    if (len != gb_state_size(g) || memcmp(buf, &expected, sizeof expected) != 0)
        return false;
    p += sizeof expected;

    memcpy(g, p, sizeof *g);
    p += sizeof *g;
    g->cpu.bus = bus;
    g->cart = cart;
    g->serial.sink = sink;
    g->serial.sink_user = sink_user;

    memcpy(&cart->m, p, sizeof cart->m);
    p += sizeof cart->m;
    if (cart->ram_size)
        memcpy(cart->ram, p, cart->ram_size);
    cart->save_dirty = true; /* the battery save on disk is now stale */
    return true;
}
