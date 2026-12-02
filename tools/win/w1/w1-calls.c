/* W1: the call table's answers beyond the happy path (each NTSTATUS from
 * [MS-ERREF]), and what the kernel put in the process parameters: the
 * image path and the command line, printed back in ASCII so the boot case
 * can compare them. Our own code. */
#include "w1lib.h"
#include "ntcall.h"

__declspec(dllimport) long NtClose(uint64_t handle);
__declspec(dllimport) long C2oAbiVersion(void);

static int bad;
/* NTSTATUS is a 32-bit LONG (long is 32 bits on Windows): compare it unsigned. */
#define ST(x) ((uint64_t)(uint32_t)(x))

static void expect(const char *what, uint64_t got, uint64_t want) {
    if (got == want) return;
    w1_print("win: calls FAIL: ");
    w1_print(what);
    w1_print(" gave ");
    w1_hex(got);
    w1_print("\n");
    bad = 1;
}

/* A UNICODE_STRING as ASCII ('?' for anything else). */
static void print_ustr(const struct nt_unicode_string *u) {
    const uint16_t *s = (const uint16_t *)(uintptr_t)u->buffer;
    char buf[64];
    uint32_t n = 0;
    for (uint32_t i = 0; i < u->length / 2u; i++) {
        buf[n++] = s[i] >= 0x20 && s[i] < 0x7f ? (char)s[i] : '?';
        if (n == sizeof buf) { w1_write(buf, n); n = 0; }
    }
    w1_write(buf, n);
}

int main(void) {
    struct nt_process_parameters *pp = (struct nt_process_parameters *)(uintptr_t)w1_peb()->process_parameters;
    struct w1_iosb io;

    expect("C2oAbiVersion", ST(C2oAbiVersion()), NT_ABI_VERSION);
    expect("standard handles", pp->standard_input + pp->standard_output + pp->standard_error,
           NT_HANDLE_STDIN + NT_HANDLE_STDOUT + NT_HANDLE_STDERR);

    /* Writes: the I/O status block gets the status and the byte count. */
    io.status = io.information = 0xffff;
    expect("write stderr", ST(NtWriteFile(pp->standard_error, 0, 0, 0, &io, "", 0, 0, 0)), NT_STATUS_SUCCESS);
    expect("write stderr iosb", io.status + io.information, 0);
    io.status = io.information = 0xffff;
    expect("write 3 bytes", ST(NtWriteFile(pp->standard_output, 0, 0, 0, &io, "\r\n\n", 3, 0, 0)),
           NT_STATUS_SUCCESS);
    expect("write 3 bytes iosb", io.information, 3);
    expect("write bad handle", ST(NtWriteFile(0x1234, 0, 0, 0, &io, "x", 1, 0, 0)), NT_STATUS_INVALID_HANDLE);
    io.status = 0;
    expect("write bad buffer", ST(NtWriteFile(pp->standard_output, 0, 0, 0, &io, (void *)0x10, 4, 0, 0)),
           NT_STATUS_ACCESS_VIOLATION);
    expect("write bad buffer iosb", io.status, NT_STATUS_ACCESS_VIOLATION);
    expect("write bad iosb", ST(NtWriteFile(pp->standard_output, 0, 0, 0, (void *)0x10, "", 0, 0, 0)),
           NT_STATUS_ACCESS_VIOLATION);
    /* More than one native write moves (64 KiB): all of it, one call. */
    static char crs[66000];
    for (unsigned i = 0; i < sizeof crs; i++) crs[i] = '\r';
    io.information = 0;
    expect("write 66000", ST(NtWriteFile(pp->standard_output, 0, 0, 0, &io, crs, sizeof crs, 0, 0)), NT_STATUS_SUCCESS);
    expect("write 66000 iosb", io.information, sizeof crs);
    /* A bad status block is found before anything is written: this line
     * must never reach the console (the boot case checks). */
    static const char leak[] = "win: calls FAIL: written despite a bad iosb\n";
    expect("write bad iosb first", ST(NtWriteFile(pp->standard_output, 0, 0, 0, (void *)0x10, leak, sizeof leak - 1, 0, 0)),
           NT_STATUS_ACCESS_VIOLATION);
    expect("write no iosb", ST(NtWriteFile(pp->standard_output, 0, 0, 0, 0, "", 0, 0, 0)), NT_STATUS_SUCCESS);

    expect("close console", ST(NtClose(NT_HANDLE_STDOUT)), NT_STATUS_SUCCESS);
    expect("close bad handle", ST(NtClose(0x1234)), NT_STATUS_INVALID_HANDLE);
    expect("terminate other", ST(NtTerminateProcess(0x1234, 9)), NT_STATUS_INVALID_HANDLE);

    w1_print("win: image [");
    print_ustr(&pp->image_path_name);
    w1_print("]\nwin: cmdline [");
    print_ustr(&pp->command_line);
    w1_print("]\n");
    if (!bad) w1_print("win: calls ok\n");
    /* main's return value is the exit status: the shell must see 42 (the
     * low byte of 0x12A). */
    return bad ? 1 : 0x12A;
}
