/* The panic report carried by the panic QR code: format version 1.
 * The exact format is in docs/modules/panic.md (the getc2o.com/panic
 * decoder is built from it; tools/panic-decode.py is the reference
 * decoder). Our own code.
 *
 *   URL      https://getc2o.com/panic#1.<digits>   (data in the fragment)
 *   digits   the zlib stream's bits, 13 at a time, as 4 decimal digits
 *   zlib     RFC 1950 around the record below
 *   record   TLV fields: tag byte, ULEB128 length, value
 *
 * Panic-safe: no heap, no locks, static buffers, one caller at a time. */
#ifndef C2O_PANIC_PAYLOAD_H
#define C2O_PANIC_PAYLOAD_H
#include <stddef.h>
#include <stdint.h>
#include "qr.h"

#define PANIC_FORMAT_VERSION 1
#define PANIC_URL_PREFIX "https://getc2o.com/panic#1."
#define PANIC_MSG_MAX 1024              /* longer messages are cut (flag) */
#define PANIC_LOG_MAX 16384             /* log bytes considered */
#define PANIC_FRAME_WORDS 36            /* x0-x30, sp_el0, elr, spsr, esr, far */

/* Field tags (docs/modules/panic.md). Unknown tags are skipped. */
enum {
    PT_MESSAGE = 1,     /* text */
    PT_FLAGS   = 2,     /* ULEB128, PF_* */
    PT_BUILD   = 3,     /* text: the kernel's git commit (12 hex, "-dirty") */
    PT_CPU     = 4,     /* ULEB128 */
    PT_UPTIME  = 5,     /* ULEB128 milliseconds of counter time */
    PT_THREAD  = 6,     /* text */
    PT_FAULT   = 7,     /* vector byte, then 36 little-endian u64 */
    PT_LOG     = 8,     /* text: the newest whole lines before the panic */
};
enum {
    PF_LOG_CUT  = 1,    /* older log lines exist that aren't in PT_LOG */
    PF_MSG_CUT  = 2,    /* the message was cut to fit */
    PF_NESTED   = 4,    /* reserved: a panic while reporting a panic */
};

struct panic_report {
    const char *msg;
    size_t msg_len;             /* more than PANIC_MSG_MAX is cut (flag 2) */
    int msg_cut;                /* the caller already cut it (flag 2) */
    const char *build;          /* may be 0 */
    const char *thread;         /* may be 0 */
    uint32_t cpu;
    uint64_t uptime_ms;
    int has_fault;
    uint8_t vector;             /* exception kind | source << 2 (vectors.S) */
    uint64_t frame[PANIC_FRAME_WORDS];
    const char *log;            /* oldest first, may be 0 */
    size_t log_len;
    int log_whole;              /* log starts at the first byte ever logged */
};

struct panic_qr_info {
    int version;                /* of the symbol */
    size_t url_len;
    size_t raw_len, zlib_len;   /* the record before and after compression */
    size_t log_bytes;           /* log bytes carried */
    int log_lines;
    unsigned flags;             /* PF_* */
};

/* Build the record, keeping the newest whole log lines that still fit in a
 * symbol of at most max_version (ECC L), and encode it into q. The message,
 * registers and other fields always go in: if they alone need more than
 * max_version, a larger version (up to 40) is used, and only if version 40
 * can't hold them is the message cut. 0 on success, -1 if nothing fits. */
int panic_payload_build(const struct panic_report *r, int max_version, struct qr_code *q,
                        struct panic_qr_info *info);

/* The last URL built (for tests and the serial line), NUL-terminated. */
const char *panic_payload_url(void);
/* The last record before compression (for tests). */
const uint8_t *panic_payload_raw(size_t *len);

/* Draw the symbol as text, two module rows per line with the Unicode half
 * blocks, inside a light quiet zone of 4 modules (5 at the bottom, so the
 * rows pair up). colour: wrap each line in ANSI black-on-white (right on
 * any terminal); 0: no escapes, the light modules drawn as blocks (for a
 * light-on-dark terminal). Each line ends with "\n". */
void panic_qr_render(const struct qr_code *q, int colour, void (*out)(char));
#define PANIC_QR_QUIET 4

/* Bytes <-> digits (13 bits -> 4 digits; the last group shorter). */
size_t panic_digits(const uint8_t *in, size_t n, char *out);
size_t panic_digits_len(size_t n);
#endif
