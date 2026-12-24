# user/lib/auth/

c2o-auth (U0): passwords, the user database and the audit log, as pure
functions. `authd` (U2) and `admin` (U3) will be built on it; nothing uses it
yet. It is freestanding (only `memset` and `memcpy` from outside), allocates
nothing, reads no clock and makes no random numbers: the caller gives memory,
time and salts. How it works: [docs/modules/auth.md](../../../docs/modules/auth.md).
Tests: [tests/host/auth/](../../../tests/host/auth/README.md), run by
[mk/auth.mk](../../../mk/README.md).

## Files
| File | What |
|---|---|
| [auth.h](auth.h) | The public API, with every limit. |
| [internal.h](internal.h) | What the files share: text helpers, Argon2 in steps. |
| [util.c](util.c) | Wiping, constant-time compare, decimal, hex, `%XX` escaping, UTF-8. |
| [blake2b.c](blake2b.c) | BLAKE2b (RFC 7693), keyed or not. |
| [sha256.c](sha256.c) | SHA-256 (FIPS 180-4). |
| [argon2.c](argon2.c) | Argon2id version 0x13 (RFC 9106), lanes one after another. |
| [phc.c](phc.c) | PHC strings and unpadded base64, constant time for salts and hashes. |
| [userdb.c](userdb.c) | The user database: rules, reader, writer, lookups. |
| [login.c](login.c) | Password policy, new records, checking a login, throttling. |
| [audit.c](audit.c) | Audit records, the hash chain, the verifier. |
