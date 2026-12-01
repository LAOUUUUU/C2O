# R2 layout (bucket `c2o-files`, binding `OS_FILES`)

Nothing is published yet, and the bucket has not been created. This is the
layout the Worker expects.

```
c2o-files/
  images/<version>/<device>/c2o-<version>-<device>.<img|iso|utm.zip>
  packs/<name>/<version>/<name>-<version>-arm64.c2pack
  index/images.json
  index/images.json.sig
  index/packs.json
  index/packs.json.sig
```

## Names
- `<device>`: `qemu-virt`, `utm-apple-silicon`, `apple-m1`, `apple-m2`,
  `apple-m3`. Other laptops come later.
- `<version>`: the release version, for example `0.1.0`.
- `<name>`: lower-case letters, digits and hyphens, for example
  `windows-support`.
- Keys must not contain `..`, `\`, `//`, a leading `/` or control characters,
  and are at most 1024 bytes. The Worker refuses such keys.
- Drivers and firmware ship as packs, so they live under `packs/`.

## Files under `images/` and `packs/` never change
The Worker serves both prefixes with
`Cache-Control: public, max-age=31536000, immutable`. **Never overwrite a
published file**: browsers and caches may keep the old bytes for a year.
Publish a new version instead. Everything else is served with `no-cache`.

## Indexes
`index/images.json`:

```json
{
  "schema": 1,
  "images": [
    {
      "name": "C2O",
      "version": "0.1.0",
      "device": "qemu-virt",
      "size": 3145728,
      "sha256": "<64 hex characters>",
      "key": "images/0.1.0/qemu-virt/c2o-0.1.0-qemu-virt.img"
    }
  ]
}
```

`index/packs.json`:

```json
{
  "schema": 1,
  "packs": [
    {
      "name": "windows-support",
      "version": "1.0.0",
      "arch": "arm64",
      "size": 1048576,
      "sha256": "<64 hex characters>",
      "key": "packs/windows-support/1.0.0/windows-support-1.0.0-arm64.c2pack"
    }
  ]
}
```

| Field | Meaning |
|---|---|
| `name` | what it is |
| `version` | its version |
| `device` (images) / `arch` (packs) | what it runs on |
| `size` | exact size in bytes, a whole number above 0 |
| `sha256` | hex SHA-256 of the file |
| `key` | the R2 key; download it from `/dl/<key>` |

The download page leaves out an image entry that misses a field, has a size or
hash of the wrong shape, or has a key outside `images/`. If no entry is usable
it says the list can't be read.

## Signatures
`index/*.json.sig` is the detached Ed25519 signature of the index file, made
**offline** with a key that never touches Cloudflare, this repository or the
build box. The Worker only passes both files on, byte for byte. It never signs
and never verifies. The exact signature encoding is not decided yet (kernel
milestone K7 defines pack signing).

A `.c2pack` is also signed itself (kernel milestone K7), and an image's
integrity comes from the `sha256` in the signed index. `../docs/roadmap.md` says
each file's Ed25519 signature and hash are verified: whether images also get a
detached signature of their own is **not decided**.

Clients must:
1. verify the signature over the index bytes exactly as received (after
   undoing any HTTP compression), before reading anything from it;
2. check each downloaded file's size and SHA-256 against the verified index;
3. fetch the index and signature again if they don't match, in case an upload
   happened between the two requests;
4. refuse an index older than the one they already have. A signature alone
   does not stop an old index being served again, so a serial number or date
   in the signed index is needed. **Not in schema 1 yet; decide before the
   first release.**

## URLs
| URL | R2 key |
|---|---|
| `/api/images.json`, `/api/images.json.sig` | `index/images.json`, `.sig` |
| `/api/packs.json`, `/api/packs.json.sig` | `index/packs.json`, `.sig` |
| `/dl/<key>` | `<key>` |
| `/download` | reads `index/images.json` |

## Publishing order (when the time comes)
Upload the files first, then the signature, then the index. The index and its
signature are two objects, so there is a moment when they don't match; clients
retry (rule 3).

Try it locally, without touching Cloudflare:

```sh
npx wrangler r2 object put c2o-files/index/images.json --file images.json --local
```
