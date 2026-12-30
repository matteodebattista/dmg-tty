#ifndef DMG_CORE_CART_H
#define DMG_CORE_CART_H

/*
 * Cartridge: ROM image, external RAM and the mapper (MBC) in between.
 *
 * A mapper is a `gb_cart_ops` vtable: one file per mapper plus one line in
 * gb_cart_init().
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
    /* Optional (may be NULL): on-cartridge hardware that needs the clock. */
    void (*tick)(gb_cart *c, unsigned tcycles);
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
    bool save_dirty;    /* battery-backed data changed since the last export */

    union {
        struct {
            bool ram_enable;
            uint8_t bank_lo; /* 5 bits */
            uint8_t bank_hi; /* 2 bits */
            bool mode;       /* 0 = simple, 1 = advanced banking */
        } mbc1;
        struct {
            bool ram_enable; /* also gates the RTC registers */
            uint8_t rom_bank; /* 7 bits */
            uint8_t select;   /* 0x00-0x03 RAM bank, 0x08-0x0C RTC register */
            uint8_t latch_prev;
            bool has_rtc;
            uint8_t rtc[5];     /* live S, M, H, DL, DH */
            uint8_t latched[5]; /* snapshot taken by the 0 -> 1 latch write */
            uint32_t subsecond; /* T-cycles into the current second */
        } mbc3;
        struct {
            bool ram_enable;
            uint16_t rom_bank; /* 9 bits, bank 0 is selectable */
            uint8_t ram_bank;  /* 4 bits */
        } mbc5;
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

/*
 * Battery save data ("<rom>.sav"): the cartridge RAM, followed on MBC3+RTC
 * cartridges by the 48-byte clock block used by VBA/BGB/mGBA-style saves
 * (5 live + 5 latched registers as 32-bit little-endian words, then a
 * 64-bit Unix timestamp), so files are interchangeable with those emulators.
 *
 * `unix_time` is the current wall-clock time, supplied by the caller: the
 * core never reads the host clock. On import, the RTC is advanced by the
 * time elapsed since the save was written.
 */
size_t gb_cart_save_size(const gb_cart *c); /* 0 when there is nothing to save */
size_t gb_cart_save_export(gb_cart *c, uint8_t *buf, size_t cap, uint64_t unix_time);
bool gb_cart_save_import(gb_cart *c, const uint8_t *buf, size_t len, uint64_t unix_time);

/* Mapper implementations. */
extern const gb_cart_ops gb_cart_ops_rom;
extern const gb_cart_ops gb_cart_ops_mbc1;
extern const gb_cart_ops gb_cart_ops_mbc3;
extern const gb_cart_ops gb_cart_ops_mbc5;

#endif
