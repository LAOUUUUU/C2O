/* c2o-crt0: the startup object for our ARM64 Windows test programs, linked
 * with /nodefaultlib (no Microsoft libraries): mainCRTStartup calls main and
 * ends the process with its value through ntdll's RtlExitUserProcess. The TLS directory lives in tls.c, so
 * DLLs can have TLS without pulling in this entry. Our own code, written
 * from Microsoft's "PE Format" page and our own probes of lld-link's
 * output (research/windows-track/EXTERNAL-toolchain-probe.md). */
#include <stdint.h>

/* From ntdll (tools/win/def/ntdll.def): end the process the orderly way,
 * DLLs detached first (what a CRT's exit does). */
__declspec(dllimport) __attribute__((noreturn)) void __stdcall RtlExitUserProcess(unsigned status);

int main(void);

void mainCRTStartup(void) {
    RtlExitUserProcess((unsigned)main());
}
