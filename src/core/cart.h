#ifndef DMG_CORE_CART_H
#define DMG_CORE_CART_H

/*
 * Cartridge: ROM image, external RAM and the mapper (MBC) in between.
 *
 * A mapper is a `gb_cart_ops` vtable. Adding MBC3/MBC5 (milestone 2) means
 * adding one file with four functions and one line in gb_cart_init().
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct gb_cart gb_cart;

typedef struct gb_cart_ops {
    const char *name;
    uint8_t (*read_rom)(const gb_cart *c, uint16_t addr);        /* 0x0000-0x7FFF */
    void (*write_rom)(gb_cart *c, uint16_t addr, uint8_t value); /* mapper registers */
    uint8_t (*read_ram)(const gb_cart *c, uint16_t addr);        /* 0xA000-0xBFFF */
    void (*write_ram)(gb_cart *c, uint16_t addr, uint8_t value);
} gb_cart_ops;

struct gb_cart {
    const gb_cart_ops *ops;

    uint8_t *rom;       /* owned, padded with 0xFF to rom_banks * 16 KiB */
    size_t rom_size;
    unsigned rom_banks; /* number of 16 KiB banks */
    uint8_t *ram;       /* owned, NULL when the cartridge has none */
    size_t ram_size;

    char title[17];
    uint8_t type;       /* header byte 0x147 */
    bool has_battery;
    bool header_checksum_ok;

    union {
        struct {
            bool ram_enable;
            uint8_t bank_lo; /* 5 bits */
            uint8_t bank_hi; /* 2 bits */
            bool mode;       /* 0 = simple, 1 = advanced banking */
        } mbc1;
    } m;
};

typedef enum gb_cart_status {
    GB_CART_OK = 0,
    GB_CART_ERR_TOO_SMALL,
    GB_CART_ERR_BAD_HEADER,
    GB_CART_ERR_UNSUPPORTED_MAPPER,
    GB_CART_ERR_NO_MEMORY
} gb_cart_status;

/* Parses the header and copies `data`. On failure nothing needs freeing. */
gb_cart_status gb_cart_init(gb_cart *c, const uint8_t *data, size_t size);
void gb_cart_free(gb_cart *c);
const char *gb_cart_strerror(gb_cart_status status);

/* Mapper implementations. */
extern const gb_cart_ops gb_cart_ops_rom;
extern const gb_cart_ops gb_cart_ops_mbc1;

#endif
