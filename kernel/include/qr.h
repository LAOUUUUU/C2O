/* QR code encoder (model 2, versions 1-40, ECC levels L and M; numeric,
 * alphanumeric and byte segments). Our own code, written from the public
 * descriptions of ISO/IEC 18004 listed in research/panic-qr/RESEARCH.md.
 *
 * Built for the panic path: no heap, no locks, every buffer static or the
 * caller's, small stack frames, deterministic output. Not reentrant: one
 * caller at a time (the panicking CPU, or a test). */
#ifndef C2O_QR_H
#define C2O_QR_H
#include <stddef.h>
#include <stdint.h>

#define QR_MIN_VERSION 1
#define QR_MAX_VERSION 40
#define QR_MAX_SIZE    177                    /* modules per side at version 40 */
#define QR_SIZE(v)     (4 * (v) + 17)

enum qr_ecc { QR_ECC_L = 0, QR_ECC_M = 1 };
enum qr_mode { QR_MODE_NUMERIC = 1, QR_MODE_ALNUM = 2, QR_MODE_BYTE = 4 };

struct qr_segment {
    enum qr_mode mode;
    const char *data;       /* digits, alphanumeric characters or bytes */
    size_t len;             /* characters (bytes for byte mode) */
};

struct qr_code {
    int version;            /* 1-40 */
    int size;               /* modules per side, QR_SIZE(version) */
    enum qr_ecc ecc;
    int mask;               /* 0-7 */
    uint8_t mod[(QR_MAX_SIZE * QR_MAX_SIZE + 7) / 8];   /* row-major bits, 1 = dark */
};

/* Encode at the smallest version in [min_version, max_version] that holds
 * the segments. mask -1 picks the mask with the lowest penalty (lowest
 * number on a tie), 0-7 forces one. 0 on success; -1 if a character is not
 * valid for its mode, an argument is out of range or nothing fits. */
int qr_encode(struct qr_code *q, const struct qr_segment *segs, int nsegs, enum qr_ecc ecc,
              int min_version, int max_version, int mask);

/* 1 if the module at column x, row y is dark (0 outside the symbol). */
int qr_module(const struct qr_code *q, int x, int y);

/* Planning: the data bits a version holds at a level, and the bits the
 * segments need at a version (-1 if one doesn't fit its count field or has
 * a bad character). */
long qr_data_bits(int version, enum qr_ecc ecc);
long qr_segments_bits(const struct qr_segment *segs, int nsegs, int version);

/* For tests: the penalty score (all four rules) of a finished symbol. */
long qr_penalty(const struct qr_code *q);
#endif
