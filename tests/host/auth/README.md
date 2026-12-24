# tests/host/auth/

Host tests for c2o-auth ([user/lib/auth/](../../../user/lib/auth/README.md)),
under ASan/UBSan. All names and passwords are made up.

- `make -f mk/auth.mk test-auth`: every test, then the freestanding check
  (about 20 to 35 seconds).
- `make -f mk/auth.mk bench-auth`: one password check at -O2, three times
  with each of C2O's two costs.

## Files
| File | What |
|---|---|
| [auth_test.h](auth_test.h), [db_test.h](db_test.h) | Helpers: random numbers from a fixed seed, exact-size copies so ASan sees one byte too far, right checksums for changed databases. |
| [test_auth_hash.c](test_auth_hash.c) | RFC 7693's example and self-test; RFC 9106's vectors for all three types with the memory after each pass, lanes in both orders; hashlib's answers; Argon2id against another implementation; limits; compare and wipe. |
| [test_auth_phc.c](test_auth_phc.c) | The PHC text's example down to its hash, refused spellings, every limit, every truncation, base64 for every character. |
| [test_auth_db.c](test_auth_db.c) | The format, every rule on names, ids, groups and paths, each bit of a file flipped, lines lost, doubled or moved, clashes, the writer; the next uid at every edge, and against a list of every uid ever given. |
| [test_auth_login.c](test_auth_login.c) | Policy, login, equal cost for unknown names, rehash, throttling against a slow model. |
| [test_auth_audit.c](test_auth_audit.c) | The format, values that try to forge a field or a record, every kind of tampering, rotation, cut tails. |
| [fuzz_auth.c](fuzz_auth.c) | 1,000,000 mutated PHC strings, 300,000 databases, 300,000 logs; half of the last two with checksums made right again. |
| [freestanding.sh](freestanding.sh) | Which outside symbols the library needs; fails when it can't tell. `mk/auth.mk` also tries it with a missing, a failing and a silent `nm`. |
| [bench_auth.c](bench_auth.c) | The timing, not a test. |
| [gen_vectors.py](gen_vectors.py) | Answers from Python's `hashlib`, and Argon2id's from the `cryptography` module when it is there. |
| [argon2_known.h](argon2_known.h) | 40 of those Argon2id answers, kept so that every machine checks them. |
| [golden_users.h](golden_users.h), [golden_log.h](golden_log.h) | A database and a log with sums and hashes made by `hashlib`. |
