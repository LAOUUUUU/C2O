/* QEMU's firmware configuration device (fw_cfg) over MMIO with DMA, and the
 * ramfb display configured through it (G1). Written from QEMU's
 * docs/specs/fw_cfg.rst (QEMU 11.1, read 2026-12-01); the ramfb file's
 * layout (be64 address, be32 fourcc, flags, width, height, stride) was
 * found in an earlier research pass (research/desktop/EXTERNAL-gpu-display.md)
 * and confirmed by our own screendumps. Our own code. */
#ifndef C2O_DRIVERS_FWCFG_H
#define C2O_DRIVERS_FWCFG_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* MMIO layout: data (64-bit) at 0, selector (16-bit, big-endian) at 8,
 * DMA address (64-bit, big-endian) at 16. */
#define FWCFG_DATA 0x00
#define FWCFG_SELECTOR 0x08
#define FWCFG_DMA 0x10
#define FWCFG_DMA_SIGNATURE 0x51454d5520434647ull   /* "QEMU CFG" */

#define FWCFG_KEY_SIGNATURE 0x0000
#define FWCFG_KEY_ID 0x0001         /* le32: bit 0 traditional, bit 1 DMA */
#define FWCFG_KEY_FILE_DIR 0x0019
#define FWCFG_FILE_FIRST 0x0020
#define FWCFG_ID_DMA (1u << 1)

/* FWCfgDmaAccess.control */
#define FWCFG_DMA_ERROR (1u << 0)
#define FWCFG_DMA_READ (1u << 1)
#define FWCFG_DMA_SKIP (1u << 2)
#define FWCFG_DMA_SELECT (1u << 3)
#define FWCFG_DMA_WRITE (1u << 4)

#define FWCFG_DIR_ENTRY 64
#define FWCFG_NAME_MAX 56

/* ---- Pure parts (fwcfg_dir.cpp, ramfb_cfg.cpp; host-tested) ---- */
/* One directory entry (64 bytes, after the be32 count): its key and size
 * if its name equals name. 1 = match, 0 = another file, -1 = a bad entry
 * (key below FWCFG_FILE_FIRST or no NUL in the 56 name bytes). */
int fwcfg_dir_entry(const uint8_t ent[FWCFG_DIR_ENTRY], const char *name, uint16_t *key, uint32_t *size);
/* A whole directory as read (count + entries) in len bytes: 0 and the key
 * and size of name, or -1. Never reads past len or past count entries. */
int fwcfg_dir_find(const uint8_t *dir, size_t len, const char *name, uint16_t *key, uint32_t *size);
/* The 16-byte DMA access structure, big-endian. */
void fwcfg_dma_encode(uint8_t out[16], uint32_t control, uint32_t length, uint64_t addr);
uint32_t fwcfg_be32(const uint8_t *p);

#define RAMFB_FILE "etc/ramfb"
#define RAMFB_CFG_SIZE 28
#define RAMFB_FOURCC_XRGB8888 0x34325258u   /* 'X' 'R' '2' '4' */
/* The etc/ramfb contents for a frame at addr: 0, or -1 if the mode is out
 * of range (side 16-4096, stride a multiple of 4 and >= width * 4, the
 * frame not wrapping past 2^64). */
int ramfb_cfg_encode(uint8_t out[RAMFB_CFG_SIZE], uint64_t addr, uint32_t w, uint32_t h, uint32_t stride);

/* ---- The device (fwcfg.cpp, kernel only) ---- */
struct fdt;
int fwcfg_init(const struct fdt *f);           /* 0 if a DMA-capable fw_cfg is there */
int fwcfg_find(const char *name, uint16_t *key, uint32_t *size);
/* Write len (at most 64) bytes to item key from offset 0 by DMA: 0 or -1. */
int fwcfg_write(uint16_t key, const void *data, uint32_t len);
/* Read len bytes of item key from offset 0 into a kernel buffer: 0 or -1. */
int fwcfg_read(uint16_t key, void *data, uint32_t len);

#ifdef __cplusplus
}
#endif
#endif
