# External research: signing formats, key IDs, rotation and anti-rollback for C2O packs
**Date:** 2026-12-01

Scope: design ideas only. No code or exact struct layouts are copied. Byte layouts below are summaries of what the sources say.

## Key findings

### 1. minisign and signify (small Ed25519 signing tools)
- minisign signature file has 4 lines: untrusted comment, `base64(alg || key_id || signature)`, trusted comment, `base64(global_signature)`. (https://jedisct1.github.io/minisign/)
- Algorithm id `Ed` = Ed25519 over the raw file bytes (legacy). `ED` = Ed25519 over the BLAKE2b-512 digest of the file (prehashed). (https://jedisct1.github.io/minisign/)
- Key id is 8 random bytes, stored in both the public key file and the signature; it must match. It is random, not derived from the key. (https://jedisct1.github.io/minisign/)
- Public key file: untrusted comment line + `base64(alg || key_id || public_key)`. (https://jedisct1.github.io/minisign/)
- Trusted comment is covered by a global signature: Ed25519 over `(signature || trusted comment)`, so a tampered comment (name, version, timestamp) fails verification. (https://jedisct1.github.io/minisign/)
- Prehashing became the default in minisign 0.10: "Prehashing is now enabled by default, regardless of the input size", and `-H` rejects legacy non-prehashed signatures. HashEdDSA was added in 0.6, when pure EdDSA was still the default. (https://github.com/jedisct1/minisign/releases)
- Stated reason on the docs: hashing first means signing and verifying need very little memory. I did not find a fuller written rationale for choosing BLAKE2b-512. (https://jedisct1.github.io/minisign/)
- signify (OpenBSD): public key, secret key and signature files share one format: a one-line comment, then one base64 line. Key names follow `name.pub` / `name.sec`. `-t keytype` checks the key against a known pub key in /etc/signify. (https://man.openbsd.org/signify)
- signify `-z` stores the signature inside the gzip header instead of a separate file; `-x` names the sig file, and `-e` embeds the message after the signature. The byte layout of the embedded block is not on the man page. (https://man.openbsd.org/signify)
- minisign README says signify signatures verify with minisign and vice versa. (https://github.com/jedisct1/minisign)

### 2. The Update Framework (TUF), spec 1.0.x
- Four top-level roles: root (lists trusted keys for all roles; keep offline), targets (describes target files, can delegate), snapshot (versions of targets metadata, stops mix-and-match), timestamp (short-lived, points at snapshot hash, re-signed often). Mirrors are optional. (https://theupdateframework.github.io/specification/latest/)
- Version numbers: each metadata file has an integer version > 0. Root increments by exactly one; timestamp, snapshot and targets versions must not decrease. This is the rollback defence. (https://theupdateframework.github.io/specification/latest/)
- Expiry: each file has a UTC `expires`. Clients refuse expired files. Clients record a fixed update start time; new metadata must expire after it, or the client reports a freeze attack. (https://theupdateframework.github.io/specification/latest/)
- Threshold: each role has a `threshold`. Each key id counts at most once, and duplicate key ids in one file are not allowed. (https://theupdateframework.github.io/specification/latest/)
- Key id = hex SHA-256 of the canonical form of the public key; clients recompute it. (https://theupdateframework.github.io/specification/latest/)
- Root rotation: client fetches root N+1, N+2 ... one at a time. Each new root must be signed by a threshold of the previous trusted root and a threshold of its own keys. If timestamp or snapshot keys changed, the client drops its trusted timestamp and snapshot files. (https://theupdateframework.github.io/specification/latest/)
- python-tuf is the reference implementation in Python and says it targets TUF spec 1.0. (https://github.com/theupdateframework/python-tuf)

### 3. Android Verified Boot (AVB) and APK signing
- AVB rollback check: the image is rejected unless `rollback_index[n] >= stored_rollback_index[n]` for each index n. (https://android.googlesource.com/platform/external/avb/+/refs/heads/main/README.md)
- Stored indexes and verification keys need tamper-evident storage. The bootloader updates stored indexes before handing off to the OS. With A/B slots, it updates them only from slots marked SUCCESSFUL. (same README)
- Lock/unlock state change clears all stored rollback indexes. (same README)
- APK v2: the signing block sits before the ZIP central directory (block id `0x7109871a`). Content is hashed in 1 MB chunks, each chunk digest prefixed with `0xa5`, and the top-level digest prefixed with `0x5a`. Signed data includes the algorithm list, so signatures cannot be stripped or added silently. (https://source.android.com/docs/security/features/apksigning/v2)
- APK v3 key rotation: a proof-of-rotation list (attribute `0x3ba06f8c`) where each signing cert signs the next one, with per-node trust flags. Rotation was added in Android 9 (API 28) and is not recommended for Android 12 and earlier. (https://source.android.com/docs/security/features/apksigning/v3)

### 4. Linux kernel module signing (design only)
- Signature is appended after the ELF body, followed by a marker string. The marker only shows a signature exists; it does not prove validity. (https://docs.kernel.org/admin-guide/module-signing.html)
- Public keys are compiled into a built-in key ring at build time; the private key is needed only at build time. Runtime-added keys must be signed by a key already in the ring. (same page)
- Enforcement: permissive by default (unsigned or unknown-key modules load, taint is set); restrictive with `module.sig_enforce=1`. An unparseable signature block is always refused, and a bad signature against a known key is always refused. (same page)

### 5. Ed25519 variants and domain separation (RFC 8032)
- Ed25519 (PureEdDSA): 32-byte public key, 64-byte signature, empty context. (https://www.rfc-editor.org/rfc/rfc8032)
- Ed25519ph: signs SHA-512 of the message with phflag=1. Ed25519ctx: phflag=0 with a context of up to 255 octets. The RFC says the ph variants SHOULD NOT be used and recommends plain Ed25519 for 128-bit security. (same RFC, section 8.5 per summary)
- Domain separation is built into the RFC: dom2(x, y) = "SigEd25519 no Ed25519 collisions" || octet(x) || octet(len(y)) || y. The RFC advises that contexts be constant strings defined by the protocol, not built from message content. (same RFC, section 8.3 per summary)
- Large files: the common pattern is to sign a small manifest that lists each payload's digest (APK v2 does this in a Merkle-like way; TUF targets list hashes and lengths; minisign uses a digest for big inputs). The signature covers the manifest, not the payload.

## Current best practices
- Sign the exact bytes that ship. Do not re-serialize JSON before verifying (TUF uses canonical JSON for this reason). Store the index bytes and sign those bytes.
- Put a key id in every signed container and check it before any crypto. Verify the full public key, not just the id.
- Use a trusted comment or a signed header for name, version and serial, so the metadata is covered by the signature (minisign global signature).
- Keep the root key offline; sign short-lived index files with a separate online key (TUF timestamp idea).
- Make version/serial checks strictly monotonic, and store the highest accepted value on the device only after a successful install or boot (AVB).
- Compile trusted keys into the kernel and refuse unparseable signatures in every mode (Linux module signing).
- Use a domain-separation prefix or label in every signed message type, and never sign a raw payload with a key used for another object type (RFC 8032 dom2 idea, APK 0xa5/0x5a prefixes).

## Breaking changes / gotchas
- minisign 0.10 made prehashed (`ED`) the default. Old verifiers may reject `ED` signatures, and `Ed` (legacy) support is planned for removal. Do not depend on either format's legacy path. (https://github.com/jedisct1/minisign/releases)
- minisign key id is random, so it is not a fingerprint. It only tells you which key to try. (https://jedisct1.github.io/minisign/)
- TUF rule: root updates must increment by exactly one. Skipping versions breaks clients. (https://theupdateframework.github.io/specification/latest/)
- AVB stored rollback indexes can be cleared by unlock. A device-local counter alone does not stop a user who can unlock it. (https://android.googlesource.com/platform/external/avb/+/refs/heads/main/README.md)
- RFC 8032 advises against Ed25519ph and Ed25519ctx for new protocols. Use plain Ed25519 over a tagged manifest instead. (https://www.rfc-editor.org/rfc/rfc8032)
- Linux module signing: a marker string is not a signature check. Always verify the signature block itself. (https://docs.kernel.org/admin-guide/module-signing.html)

## Unverified
- Chrome OS verified boot rollback design (firmware/kernel versions in TPM/NVRAM): the fetched Chromium page did not cover it. Not verified; omitted from findings.
- AVB `rollback_index_location` meaning (per-key or per-partition index): the README only shows its use in commands. Not confirmed.
- AVB README page has no visible date. Rollback text is from the `main` branch as of this fetch.
- minisign release dates: the releases page lists day and month only, so years are not confirmed. Only the 0.10 and 0.6 ordering was confirmed.
- minisign's full reason for BLAKE2b-512 (vs SHA-512): only the memory benefit is documented. Not verified.
- signify key id or fingerprint: the man page shows none. The comment line is the only identifier. Not verified beyond that.
- signify `-z` gzip block byte layout: not described on the man page.
- TUF spec version: the fetched page says 1.0.37 and "last modified 8 October 2026". Taken from the page only; not checked against a changelog.
- python-tuf latest release version and date: not found on the repo page. Not verified.
- APK v2/v3 constants (block ids, attribute ids, chunk sizes) are from the Android pages as summarized. Confirm against the Android source before reuse; they are not needed for the C2O design.
- Recommendations below are my design judgement, not from a source.

## Sources
- https://jedisct1.github.io/minisign/: minisign docs; signature/public key format, 'Ed' vs 'ED', key id, trusted comment. Undated.
- https://github.com/jedisct1/minisign: README; deterministic signatures, signify compatibility. Undated.
- https://github.com/jedisct1/minisign/releases: release notes for 0.3 to 0.12; prehash default in 0.10, HashEdDSA in 0.6. Years not shown.
- https://man.openbsd.org/signify: signify man page; key/sig file format, `-z` gzip embedding, `-t` keytype. Undated.
- https://theupdateframework.github.io/specification/latest/: TUF spec; roles, versions, expiry, thresholds, keyid, root rotation. Page says 1.0.37, last modified 2026-10-08.
- https://github.com/theupdateframework/python-tuf: reference implementation, targets TUF 1.0. Undated.
- https://android.googlesource.com/platform/external/avb/+/refs/heads/main/README.md: AVB README; rollback comparison, tamper-evident storage, update rules. Undated (live main branch).
- https://source.android.com/docs/security/features/apksigning/v2: APK Signature Scheme v2; block placement, chunked digest, prefixes, algorithm list. Undated.
- https://source.android.com/docs/security/features/apksigning/v3: APK v3 key rotation; proof-of-rotation, minSdk/maxSdk, API level notes. Undated.
- https://docs.kernel.org/admin-guide/module-signing.html: Linux module signing; appended signature, built-in key ring, enforcement. Undated (kernel docs).
- https://www.rfc-editor.org/rfc/rfc8032: RFC 8032; Ed25519, Ed25519ph, Ed25519ctx, dom2, key/sig sizes. 2017.
- https://source.android.com/docs/security/features/verifiedboot/avb: fetched; no rollback detail on the page. Used only as a pointer.
- https://www.chromium.org/chromium-os/chromiumos-design-docs/verified-boot/: fetched; no rollback detail found. Not used.

---

# Recommendations for C2O (one offline release key + one dev key)

- **Key IDs:** Derive the id from the public key, not at random: `key_id = SHA-256("C2O-KEYID-v1" || pubkey32)`, keep the first 8 bytes as a lookup hint, and always compare the full 32-byte key. Store the full pubkey in the trust list, not just the id.
- **Domain separation:** Give each signed object its own ASCII label that is length-prefixed in the signed bytes, e.g. `"C2O-PACK-MANIFEST-v1"`, `"C2O-INDEX-v1"`, `"C2O-KEYROT-v1"`. Never reuse a label across object types or channels.
- **Signed bytes:** Sign `label || len(header) || header || manifest_bytes` for `.c2pack`, and sign the exact index JSON bytes (with the label) for the index. Do not re-serialize JSON before verifying.
- **Rollback serials:** Put an integer `serial` (monotonic, starts at 1) per package name inside the signed manifest, and an index `version` that rises by exactly one per release. The device stores the highest accepted serial per package name only after a successful install, and refuses equal or lower values unless an explicit downgrade flag is set in a dev build.
- **Expiry:** Index files expire in 7 to 14 days and are re-signed by the online dev or release key. Release key signs root-level statements with a long expiry (1 to 2 years). Clients treat an expired index as a freeze attack and keep the last good one.
- **Rotation:** To rotate the release key, sign a new root statement (version N+1) with the old release key, naming the new key. Clients accept only a chain from their trusted root, as TUF does. Keep the same key id scheme so old verifiers still parse the file.
- **Dev key scope:** Accept the dev key only in a build flag (dev builds), tagged in the trust list with its channel name. Release builds compile in only the release public key, as Linux does with its built-in ring.
- **Large payloads:** The manifest lists `SHA-256` and `size` for each module and library file. Verify the manifest signature first, then hash each file before loading it. Do not sign the payloads themselves.
- **Fail closed:** Reject unknown key ids, unparseable headers, bad signatures and expired files in every mode, with no permissive fallback in release builds (Linux module signing rule).
- **Limit to note:** With one release key, there is no threshold. A lost or leaked release key cannot be revoked without a root update already signed by it, so keep an offline backup copy of the release key and a documented revocation path in the README.

Sources: see the list in the file above. Written to research/k7-modules-packs/EXTERNAL-signing.md
