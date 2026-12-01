# EXTERNAL research: users, authentication, elevation, audit, permissions

Gathered 2026-12-01 by a research agent. Scope: external standards, official docs, and security guidance only. No OS source code was read (clean-room rule).

Confidence markers: a bullet with no marker was read from the cited page. Items marked **unconfirmed** were not verified from a primary source in this pass (search snippets, secondary sites, or nothing found). Items marked "(search snippet)" come from search-result text, not a fetched page.

---

## 1. Password hashing guidance

- OWASP Password Storage Cheat Sheet, Argon2id (preferred): minimum m = 19,456 KiB (19 MiB), t = 2, p = 1.
  - Alternatives, all p = 1: m = 47,104 KiB (46 MiB), t = 1; m = 12,288 KiB (12 MiB), t = 3; m = 9,216 KiB (9 MiB), t = 4; m = 7,168 KiB (7 MiB), t = 5.
  - The 46 MiB and 19 MiB settings should not be used with Argon2i.
  - Source: https://cheatsheetseries.owasp.org/cheatsheets/Password_Storage_Cheat_Sheet.html
- OWASP scrypt (when Argon2id unavailable): N = 2^17 (128 MiB), r = 8, p = 1. Alternatives: N = 2^16 p = 2; N = 2^15 p = 3; N = 2^14 p = 5; N = 2^13 p = 10 (r = 8 each). Source: same page.
- OWASP bcrypt (legacy only): work factor at least 10; 72-byte input limit. Source: same page.
- OWASP PBKDF2 (FIPS-140 needed): HMAC-SHA256 600,000 iterations; HMAC-SHA512 220,000; HMAC-SHA1 1,400,000 (legacy only). Source: same page.
- OWASP pepper guidance: a secret shared across users, stored apart from the hash database (vault or HSM). Pre-hash or HMAC-after-hash variants. OWASP says a pepper adds only defence in depth. Source: same page.
- RFC 9106 (Argon2), published September 2021, IRTF stream, Informational (not a standard). Its two recommended Argon2id options, with 128-bit salt and 256-bit tag:
  - First recommended: m = 2^21 KiB (2 GiB), t = 1, p = 4.
  - Second recommended (for memory-limited environments): m = 2^16 KiB (64 MiB), t = 3, p = 4.
  - Source: https://www.rfc-editor.org/rfc/rfc9106.html
- NIST SP 800-63B-4 (memorized secrets, Revision 4):
  - Publication date: final dated July 2025 per the CSRC record (final entry 07/31/25) (search snippet). Legacy SP 800-63B withdrawn/superseded effective 1 August 2025 (search snippet). Confirm on the DOI page: https://doi.org/10.6028/NIST.SP.800-63B-4
  - Single-factor passwords: at least 15 characters. Multi-factor-only passwords: at least 8 characters.
  - Verifiers should allow at least 64 characters. Accept printable ASCII, space and Unicode; Unicode counts code points, NFC normalisation applied.
  - Composition rules (mix of character types) are prohibited. Periodic forced changes are prohibited; change is required when a password is evidently compromised.
  - Blocklist of common, expected or compromised passwords, compared on the whole password (not substrings). Rejected users are told why.
  - Rate limit: no more than 100 consecutive failed attempts per authenticator, then disabled. Agencies may set lower. Success resets the count.
  - Storage: salted with a unique salt of at least 32 bits; a suitable password hashing scheme; cost as high as practical and raised over time; store salt, hash and scheme/cost reference. Extra keyed step with a secret held apart (HSM, TEE or TPM). The page does not name this a "pepper" and does not address memory-hard functions.
  - Source: https://pages.nist.gov/800-63-4/sp800-63b.html
  - Password managers and autofill must be allowed; copy-paste should be allowed (search snippet from NIST FAQ: https://pages.nist.gov/800-63-4-Implementation-Resources/faqs/).
- yescrypt as a Unix default (search snippets; not fetched from distro release notes):
  - Fedora change proposal made yescrypt the default for new shadow passwords; old sha512crypt hashes keep working. Source: https://fedoraproject.org/wiki/Changes/yescrypt_as_default_hashing_method_for_shadow
  - Arch moved to yescrypt with shadow 4.14.0; PAM honours ENCRYPT_METHOD in /etc/login.defs. Source: https://archlinux.org/news/changes-to-default-password-hashing-algorithm-and-umask-settings/
  - yescrypt project README lists Debian 11+, Fedora 35+, Ubuntu 22.04+ as defaults. Source: https://github.com/openwall/yescrypt
  - Hashes start with the prefix $y$. **Unconfirmed:** current Debian and Ubuntu default in their own release notes.
- Time budget per login hash and RAM: the sources above give parameters but no latency target. Common guidance (0.5 to 1 s per hash) is **unconfirmed** in this pass. For LUKS2 see section 6.

## 2. Elevation tools

- sudo timestamp (sudoers Defaults), manual at https://www.sudo.ws/docs/man/sudoers.man/ :
  - timestamp_timeout default: 5 minutes ("a short period of time (5 minutes unless overridden by the timestamp_timeout option)").
  - timestamp_type: four values, global, ppid, tty, kernel. Default is tty ("The default value is tty."). tty = one record per terminal; global = one record for all of a user's sessions; ppid = one record per parent process ID; kernel = stored in the kernel on the terminal device, OpenBSD only.
  - passwd_tries default: 3.
  - The old tty_tickets option is superseded by timestamp_type (search of the same manual).
- sudo CVEs (lessons only):
  - CVE-2021-3156 (Baron Samedit): heap-based buffer overflow from an off-by-one in argument unescaping (sudoedit -s with a trailing backslash); any local user could become root. Fixed in sudo 1.9.5p2 and 1.8.32; affected 1.7.7 to 1.7.10p9, 1.8.2 to 1.8.31p2, 1.9.0 to 1.9.5p1 (search snippet, sudo advisory: https://sudo.ws/alerts/unescape_overflow.html; Qualys write-up: https://blog.qualys.com/vulnerabilities-research/2021/01/26/cve-2021-3156-heap-based-buffer-overflow-in-sudo-baron-samedit). Lesson: argument parsing and escaping of attacker-controlled input is a privilege boundary.
  - CVE-2025-32463: local privilege escalation via the -R/--chroot option. sudo loaded /etc/nsswitch.conf from a user-controlled root directory. Affected 1.9.14 to 1.9.17; fixed in 1.9.17p1. Did not need any sudoers rule; default config vulnerable. Lesson: never trust a user-supplied root or path when loading config or libraries. Source: https://access.redhat.com/security/cve/cve-2025-32463 (search snippet); CISA KEV listing (search snippet).
- doas (OpenBSD, https://man.openbsd.org/doas):
  - The man page does **not** document a persist timeout. The -L flag clears "persisted authentications from previous invocations". Lifetime of persisted auth is **unconfirmed** from this page.
  - The page footer says OpenBSD-current, December 22, 2022; doas first appeared in OpenBSD 5.8. Logging behaviour not on the page: **unconfirmed**.
- run0 (systemd, https://www.freedesktop.org/software/systemd/man/latest/run0.html):
  - Not setuid. Runs the command in a new transient service forked by the service manager, so it inherits no credentials from the caller.
  - Authentication goes through polkit with the systemd-run0 PAM stack. Command gets its own pseudo-TTY; if stdio is not a TTY, descriptors pass through.
  - Target user defaults to root unless --area= or --empower (then the invoking user). -k / -K revoke polkit authorisations; -v creates one; -n disables prompts.
  - Options are annotated "Added in version 256" (earliest). The page header reads systemd 262. Exact version that introduced run0: **unconfirmed**.
- macOS sudo with Touch ID (pam_tid):
  - Method: copy /etc/pam.d/sudo_local.template to /etc/pam.d/sudo_local and uncomment the pam_tid.so line. Sudo_local survives OS updates; older guides edited /etc/pam.d/sudo directly (search snippets, blogs and Apple Community posts; primary Apple page not retrieved: developer.apple.com page returned 404).
  - Known issue reported for macOS 26.5: pam_tid.so in sudo_local did not trigger a biometric prompt (Apple Community; unverified).
  - Source for the file-based method: https://9to5mac.com/2025/03/07/stop-typing-your-sudo-password-use-touch-id-instead/ (search snippet). **Unconfirmed** against Apple's own documentation.
- Windows UAC (Microsoft Learn, https://learn.microsoft.com/en-us/windows/security/application-security/application-control/user-account-control/how-it-works):
  - Admins get two tokens; apps run with the standard token unless the user approves.
  - Consent prompt: default for administrators in Admin Approval Mode (approve with Yes).
  - Credential prompt: default for standard users (enter admin credentials). Admins can be set to credential prompt by policy.
  - Prompts are shown on the secure desktop by default. Malware can imitate the desktop; with consent prompt it gains no elevation even if the user clicks Yes on a fake; with credential prompt, a fake may harvest the password.
  - Prompt colour is set by publisher: gray for Windows or verified publisher; yellow for unsigned.
- Windows built-in Administrator account: disabled by default on current Windows client and supported Server versions; Microsoft advises leaving it disabled (Appendix H and Local accounts pages, search snippets: https://learn.microsoft.com/en-us/windows/security/identity-protection/access-control/local-accounts and https://learn.microsoft.com/en-us/windows-server/identity/ad-ds/plan/security-best-practices/appendix-h--securing-local-administrator-accounts-and-groups).
- sudo-rs: a memory-safe Rust reimplementation of sudo and su. Licence: dual, Apache-2.0 OR MIT, at the user's option (crate metadata 0.2.13 and COPYRIGHT file: https://docs.rs/crate/sudo-rs/0.2.13/source/COPYRIGHT). Project FAQ: https://trifectatech.org/blog/frequently-asked-question-about-sudo-rs/ . Note: the project's FAQ says it incorporates documentation and Rust translations of code from sudo. For C2O this matters for licence and clean-room review; we have not reviewed it and do not recommend reading it.

## 3. Audit logs

- Append-only attribute, Linux chattr 'a' (https://man.archlinux.org/man/chattr.1; the man7 URL returned 404):
  - Only the superuser or a process with CAP_LINUX_IMMUTABLE can set or clear it.
  - The file can only be opened in append mode for writing; other write opens are refused.
  - Existing file descriptors are not affected.
  - Whether truncate, delete or rename are refused: not stated on the page (**unconfirmed**).
- BSD append-only flags (https://man.freebsd.org/cgi/man.cgi?query=chflags&sektion=1):
  - SF_APPEND ("sappnd"): system flag, set by super-user only.
  - UF_APPEND ("uappnd"): user flag, set by owner or super-user.
  - Some flag changes depend on kernel securelevel (see security(7)). What exactly each flag forbids and who may clear each: **unconfirmed** on this page.
- Forward-secure sealing (systemd journald FSS):
  - The journald.service page does not describe FSS (https://www.freedesktop.org/software/systemd/man/latest/systemd-journald.service.html). The journalctl page was not read; flag names (--setup-keys, --verify) are **unconfirmed**.
  - Marson and Poettering's paper: not located in this pass (**unconfirmed** title/venue). The 2013 ePrint on seekable sequential key generators (https://eprint.iacr.org/2013/397) is the related ESORICS 2013 work (search snippet).
  - Security analysis of journald sealing (Dörre and Ottenhues, 2023; https://ia.cr/2023/867, search snippet) reports a flaw that allows forging past log entries without the validator noticing. Treat FSS as not proven; **unconfirmed** details.
- Linux auditd: man page at https://leancrew.com/all-this/man/man8/auditd.html is a mirror; primary kernel/audit docs not fetched. **Unconfirmed** here.
- macOS BSM audit (OpenBSM) (search snippets; https://keith.github.io/xcode-man-pages/auditd.8.html):
  - Deprecated since macOS 11; disabled by default since macOS 14; the man page says it WILL BE REMOVED in a future version of macOS. No removal version stated (**unconfirmed**).
  - Apple points developers to Endpoint Security (EndpointSecurity(7)) and unified logging. eslogger writes JSON events to unified logging (Ventura and later).
- Windows Security event log, event 4624 (https://learn.microsoft.com/en-us/previous-versions/windows/it-pro/windows-10/security/threat-protection/auditing/event-4624; archived page):
  - Fields include: Subject (who asked), New Logon account, Logon ID (for correlation), Logon Type, Process Name and PID, Workstation Name, Source Network Address, Authentication Package, Elevated Token (Yes/No), Impersonation Level.
  - Logon types: 0 System, 2 Interactive, 3 Network, 4 Batch, 5 Service, 7 Unlock, 8 NetworkCleartext, 9 NewCredentials, 10 RemoteInteractive, 11 CachedInteractive, 13 CachedUnlock.
- Hash chain / tamper-evident design: standard practice, no source read in this pass. **Unconfirmed** citation. Recommend deciding per fact with a fetched source before design.
- What to log for an elevation (derived from the 4624 field set and sudo's log content; design recommendation, not an external standard): who (uid and account), target and command, cwd, tty, time (monotonic plus wall clock), parent process, auth method and result, and session/logon ID for correlation. Sources for sudo's own log fields: **unconfirmed** in this pass.

## 4. Login

- Rate limit and delay (NIST 800-63B-4): at most 100 consecutive failures per authenticator before disable. See section 1.
- pam_faildelay (https://man7.org/linux/man-pages/man8/pam_faildelay.8.html; search snippet):
  - Sets a delay after a failed login, per application. Value in microseconds, default FAIL_DELAY from /etc/login.defs. Example: delay=10000000 (10 seconds).
- pam_faillock (https://man7.org/linux/man-pages/man8/pam_faillock.8.html; search snippet):
  - Locks an account after a number of consecutive failures within a window (example in man page: 4 failures, 15 minute window). Root can be locked too.
  - faillock.conf deny=0 means the lock stays until manually reset. nodelay option turns off the enforced delay (faillock.conf(5)).
  - Interaction between pam_faildelay and pam_faillock: **unconfirmed**.
- pam_fail_delay(3): delay applies after all auth modules run and before control returns; the rationale says a random delay reduces attack effectiveness (search snippet, https://www.man7.org/linux/man-pages/man3/pam_fail_delay.3.html).
- Lockout versus delay: this pass did not fetch NIST's wording beyond the 100-attempt cap. Trade-off (lockout enables denial-of-service against a user; delay does not) is general knowledge, **unconfirmed** as a cited claim.
- systemd-logind (https://www.freedesktop.org/software/systemd/man/latest/systemd-logind.service.html):
  - Manages users, sessions and seats; per-user slice under user.slice; a scope per concurrent session; per-user service manager.
  - Polkit checks for shutdown and sleep; inhibitors; multi-seat; session switching; spawns gettys on console activation; registers sessions via pam_systemd.
  - Concepts of users, sessions and seats are defined in sd-login(3) (not fetched).
- Windows secure attention sequence (search snippets from Microsoft Learn, https://learn.microsoft.com/windows/win32/secauthn/initializing-winlogon):
  - Winlogon registers Ctrl+Alt+Del as the secure attention sequence at start; it is the first process, so no other app hooks the key sequence.
  - Winlogon switches to its own secure desktop on SAS and hands the event to the authentication module (historically GINA, now credential providers).
  - Policy "Interactive logon: Do not require CTRL+ALT+DEL" controls whether SAS is required. A Wikipedia claim that UAC moves to the default desktop conflicts with Microsoft's UAC page; prefer Microsoft.
- Linux SAK (secure attention key) and getty/login details: **unconfirmed** in this pass.
- Graphical greeter separation (GDM, LightDM, Windows LogonUI): **unconfirmed** in this pass. Design rationale (greeter unprivileged, talks to privileged daemon) not verified against a source.

## 5. App permission models

- macOS TCC (search snippets: Apple Platform Security guide https://support.apple.com/guide/security/secddd1d86a6 and Eclectic Light articles):
  - macOS 10.15+ requires per-app user consent before reading Documents, Downloads, Desktop, iCloud Drive and network volumes. Other protected items include removable volumes and Time Machine backups.
  - Per-folder control lives under Files & Folders (per user). Full Disk Access is system-wide, covering everything.
  - Known report (unverified user account, Apple Discussions, https://discussions.apple.com/thread/256294444): macOS Tahoe 26.4 blocking Terminal and iTerm2 from ~/Documents even with access granted; linked to a com.apple.macl file attribute. Treat as unconfirmed.
  - Security note: granting Full Disk Access, or Automation control of Finder, can bypass folder restrictions (SentinelOne research, https://www.sentinelone.com/labs/bypassing-macos-tcc-user-privacy-protections-by-accident-and-design/).
  - Camera, microphone and screen recording: the TCC services list was **not** fetched; treat as **unconfirmed** from this pass.
- App Sandbox (Apple, https://developer.apple.com/documentation/security/app-sandbox): the page body was not retrieved (title only). What the sandbox denies by default and the user-selected file entitlement: **unconfirmed** from a primary source.
- Android runtime permissions (https://developer.android.com/training/permissions/requesting):
  - Dangerous permissions must be requested at run time on Android 6.0 (API 23) and higher. Normal permissions are granted at install.
  - Ask in context. Always let the user cancel an educational flow. Degrade gracefully when denied; do not block the UI.
  - Android 11 (API 30): one-time permission ("Only this time") for location, microphone, camera. Revoking it kills the process.
  - Android 12 (API 31): privacy indicators show mic and camera use.
  - Android 13 (API 33): revokeSelfPermissionOnKill and revokeSelfPermissionsOnKill remove access to permissions no longer needed.
  - Apps targeting Android 11+ that go unused for a few months have sensitive runtime permissions reset automatically (app hibernation).
  - Deny twice means permanent denial (USER_FIXED flag); the system stops showing the dialog.
- Flatpak portals (xdg-desktop-portal): the fetched page was a redirect notice (https://flatpak.github.io/xdg-desktop-portal/). The file-chooser grants access only to the chosen file: **unconfirmed** from a fetched page.
- Windows packaged apps: camera and microphone are DeviceCapability entries in the package manifest (https://learn.microsoft.com/en-us/windows/uwp/packaging/app-capability-declarations; older UWP-era pages in search results). Capabilities mainly govern AppContainer apps; medium-integrity full-trust apps do not run in AppContainer (search snippet). Microsoft recommends declaring privacy-sensitive capabilities anyway because the OS uses app identity for privacy toggles. Current Windows 11 consent flow: **unconfirmed**.
- Lesson for C2O (design recommendation): grant access by user intent (file picker or powerbox style) rather than standing prompts. Android and Apple both support this model; the Flatpak portal approach is the same idea (not yet verified from a fetched page).

## 6. Disk encryption (later milestone)

- LUKS2 PBKDF (cryptsetup; primary man page not retrieved; search snippets only):
  - Argon2id is the LUKS2 default PBKDF in current cryptsetup builds per a merge request that switched the default from argon2i; benchmark minimum memory 64 MiB (search snippet, https://gitlab.com/cryptsetup/cryptsetup/-/merge_requests/173). Exact current default memory and time: **unconfirmed**.
  - A Red Hat bug log shows an Argon2id entry with time_ms 2000, max_memory_kb 1048576 (1 GiB), parallel_threads 4 (search snippet, https://bugzilla.redhat.com/show_bug.cgi?id=2133768). Treat as **unconfirmed** default.
  - Cryptsetup benchmark: PBKDF uses all allocated memory, which can cause OOM during unlock; --pbkdf-memory sets KiB (search snippet, cryptsetup-benchmark(8) mirrors).
  - Memory ceiling of about 1 GiB is for portability (32-bit builds), per a dm-crypt mailing-list thread (search snippet, https://lore.kernel.org/all/20211004002818.GC25408@tansi.org/T/).
- Adiantum (search snippets; https://source.android.com/security/encryption/adiantum?hl=en and https://security.googleblog.com/2019/02/introducing-adiantum-encryption-for.html):
  - Length-preserving wide-block mode for CPUs without AES instructions. Built from XChaCha12 stream cipher, hash passes, and one AES-256 call on a 16-byte block.
  - Android docs: for devices on Android 9+ whose CPUs lack AES instructions. Google advises against it on hardware with ARMv8 Cryptography Extensions or AES-NI, where AES-XTS is faster.
  - Paper figure on Cortex-A7: about 10.6 cycles per byte for 4096-byte sectors, over five times faster than AES-256-XTS (search snippet); a kernel patch says about four times. Sources differ; treat as **unconfirmed** exact figure.
- AES-XTS: standard disk cipher for CPUs with AES instructions; **unconfirmed** citation in this pass.
- APFS per-file keys (FileVault), TPM and Secure Enclave key sealing: **unconfirmed** in this pass (no source fetched).
- ARMv8 Crypto Extensions (AES, PMULL, SHA2) inside an HVF guest: **unconfirmed**. Search gave QEMU HVF code path only (target/arm/hvf/hvf.c); no statement about exposed feature bits. Check by running `-cpu host` in a guest and reading ID registers or /proc/cpuinfo flags.
- QEMU vmapple machine: its AES engine is an emulated device, separate from CPU AES instructions (search snippet, https://www.qemu.org/docs/master/system/arm/vmapple.html).

## 7. User account basics

- UID conventions (https://systemd.io/UIDS-GIDS/ and search snippets):
  - UID 0 is root. System users are below 1000 (system UID max 999 in systemd's default build). Human users start at 1000 and run through 65533; a further block from 65536 upward.
  - systemd's boundary is fixed at build time unless compiled with -Dcompat-mutable-uid-boundaries=true; upstream discourages downstreams from moving it.
  - useradd and adduser honour /etc/login.defs (UID_MIN default 1000, GID_MIN default 1000); adduser usually allocates 1000 to 60000.
- macOS: the first account created during setup is an administrator (Privacy Guides, https://www.privacyguides.org/en/os/macos-overview/ and search snippets). Human accounts start at 501 (**unconfirmed** in this pass; from general knowledge only).
- macOS root: disabled by default. CIS and DISA STIG macOS 26 require root login disabled and admins not to log in directly as root (secondary sources; https://www.tenable.com/audits/items/DISA_STIG_Apple_macOS_26_Tahoe_v1r2.audit:ae786aab9f079ec24b0d541c79dcae7b). Apple primary page not retrieved. A 2017 High Sierra bug let root be enabled with a blank password; Apple patched it (Computerworld, search snippet).
- Windows built-in Administrator: disabled by default in clean installs and upgrades of supported Windows versions (see section 2). Microsoft advises keeping it disabled.
- First-user setup flow (macOS, Windows): first account is an administrator, and sudo or UAC handles elevation rather than a usable root (see sections 1 to 2).

---

## Sources

| Source | URL | What it gave |
|---|---|---|
| OWASP Password Storage Cheat Sheet | https://cheatsheetseries.owasp.org/cheatsheets/Password_Storage_Cheat_Sheet.html | Argon2id, scrypt, bcrypt, PBKDF2 parameters; pepper guidance |
| RFC 9106 | https://www.rfc-editor.org/rfc/rfc9106.html | Argon2 recommended parameter sets; Sept 2021, Informational |
| NIST SP 800-63B-4 (web) | https://pages.nist.gov/800-63-4/sp800-63b.html | Memorized secret rules, 100-attempt cap, storage |
| NIST SP 800-63B-4 (DOI) | https://doi.org/10.6028/NIST.SP.800-63B-4 | Final text; date to confirm |
| NIST 800-63-4 FAQ | https://pages.nist.gov/800-63-4-Implementation-Resources/faqs/ | Password managers and paste allowed (snippet) |
| sudoers manual | https://www.sudo.ws/docs/man/sudoers.man/ | timestamp_timeout 5 min; timestamp_type default tty; passwd_tries 3 |
| sudo advisory (unescape) | https://sudo.ws/alerts/unescape_overflow.html | Baron Samedit (snippet) |
| Qualys CVE-2021-3156 | https://blog.qualys.com/vulnerabilities-research/2021/01/26/cve-2021-3156-heap-based-buffer-overflow-in-sudo | Baron Samedit (snippet) |
| Red Hat CVE-2025-32463 | https://access.redhat.com/security/cve/cve-2025-32463 | chroot LPE, fixed 1.9.17p1 (snippet) |
| doas(1) OpenBSD | https://man.openbsd.org/doas | No persist option documented; -L flag; added OpenBSD 5.8 |
| run0 (systemd) | https://www.freedesktop.org/software/systemd/man/latest/run0.html | run0 design: no setuid, polkit, transient service |
| sudo-rs FAQ | https://trifectatech.org/blog/frequently-asked-question-about-sudo-rs/ | Licence and project background |
| sudo-rs crate COPYRIGHT | https://docs.rs/crate/sudo-rs/0.2.13/source/COPYRIGHT | Apache-2.0 OR MIT |
| Apple sudo_local/Touch ID | https://9to5mac.com/2025/03/07/stop-typing-your-sudo-password-use-touch-id-instead/ | pam_tid via sudo_local (secondary) |
| Microsoft UAC | https://learn.microsoft.com/en-us/windows/security/application-security/application-control/user-account-control/how-it-works | Consent vs credential prompt; secure desktop |
| Microsoft Appendix H | https://learn.microsoft.com/en-us/windows-server/identity/ad-ds/plan/security-best-practices/appendix-h--securing-local-administrator-accounts-and-groups | Built-in Administrator disabled by default (snippet) |
| chattr(1) | https://man.archlinux.org/man/chattr.1 | 'a' attribute: root or CAP_LINUX_IMMUTABLE; append-only opens |
| chflags(1) FreeBSD | https://man.freebsd.org/cgi/man.cgi?query=chflags&sektion=1 | SF_APPEND root; UF_APPEND owner or root |
| journald (systemd) | https://www.freedesktop.org/software/systemd/man/latest/systemd-journald.service.html | No FSS detail on this page |
| Marson/Poettering-related ePrint | https://eprint.iacr.org/2013/397 | Seekable sequential key generators (snippet) |
| journald FSS analysis | https://ia.cr/2023/867 | Forgery flaw in journald sealing (snippet, unconfirmed mapping) |
| auditd(8) mirror | https://keith.github.io/xcode-man-pages/auditd.8.html | BSM audit deprecated since macOS 11, off by default since 14 (snippet) |
| Windows event 4624 | https://learn.microsoft.com/en-us/previous-versions/windows/it-pro/windows-10/security/threat-protection/auditing/event-4624 | Logon fields and logon type values |
| Winlogon (Microsoft Learn) | https://learn.microsoft.com/windows/win32/secauthn/initializing-winlogon | Secure attention sequence (snippet) |
| systemd-logind | https://www.freedesktop.org/software/systemd/man/latest/systemd-logind.service.html | Users, sessions, seats; no SAK |
| pam_faildelay(8) | https://man7.org/linux/man-pages/man8/pam_faildelay.8.html | Per-app failure delay (snippet) |
| pam_faillock(8) | https://man7.org/linux/man-pages/man8/pam_faillock.8.html | Lockout by consecutive failures (snippet) |
| pam_fail_delay(3) | https://www.man7.org/linux/man-pages/man3/pam_fail_delay.3.html | Delay after all modules run (snippet) |
| Apple Platform Security (TCC) | https://support.apple.com/guide/security/secddd1d86a6 | Consent for Documents, Downloads, Desktop (snippet) |
| Apple Discussions (Tahoe report) | https://discussions.apple.com/thread/256294444 | Unverified user report |
| SentinelOne TCC research | https://www.sentinelone.com/labs/bypassing-macos-tcc-user-privacy-protections-by-accident-and-design/ | Full Disk Access and Automation bypass |
| Apple App Sandbox | https://developer.apple.com/documentation/security/app-sandbox | Page title only; body not retrieved |
| Android permissions | https://developer.android.com/training/permissions/requesting | Runtime permissions, one-time, auto-reset, denial |
| xdg-desktop-portal | https://flatpak.github.io/xdg-desktop-portal/ | Redirect only; no content |
| Windows capability declarations | https://learn.microsoft.com/en-us/windows/uwp/packaging/app-capability-declarations | DeviceCapability; per-app privacy toggles |
| systemd UIDS-GIDS | https://systemd.io/UIDS-GIDS/ | Human users from 1000; system below 1000 |
| Privacy Guides macOS | https://www.privacyguides.org/en/os/macos-overview/ | First account is an administrator |
| CIS/DISA macOS (Tenable) | https://www.tenable.com/audits/items/DISA_STIG_Apple_macOS_26_Tahoe_v1r2.audit:ae786aab9f079ec24b0d541c79dcae7b | macOS root login disabled (secondary) |
| Fedora yescrypt proposal | https://fedoraproject.org/wiki/Changes/yescrypt_as_default_hashing_method_for_shadow | yescrypt default (snippet) |
| Arch yescrypt news | https://archlinux.org/news/changes-to-default-password-hashing-algorithm-and-umask-settings/ | shadow 4.14.0, ENCRYPT_METHOD honoured (snippet) |
| yescrypt project | https://github.com/openwall/yescrypt | Distro defaults list (snippet) |
| cryptsetup MR 173 | https://gitlab.com/cryptsetup/cryptsetup/-/merge_requests/173 | LUKS2 default to Argon2id, 64 MiB benchmark min (snippet) |
| Red Hat bug 2133768 | https://bugzilla.redhat.com/show_bug.cgi?id=2133768 | Argon2id 2000 ms, 1 GiB, 4 threads (snippet, secondary) |
| Android Adiantum | https://source.android.com/security/encryption/adiantum?hl=en | Use case; advice against on ARMv8 CE (snippet) |
| Google Adiantum blog | https://security.googleblog.com/2019/02/introducing-adiantum-encryption-for.html | Design (snippet) |
| QEMU vmapple | https://www.qemu.org/docs/master/system/arm/vmapple.html | Emulated AES engine, not CPU AES (snippet) |
| Dörre/Ottenhues eprint | https://ia.cr/2023/867 | Duplicate of journald FSS row above |
</content>
