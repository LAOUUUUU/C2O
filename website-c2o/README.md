# getc2o.com

One Cloudflare Worker that serves the C2O website and the downloads (system
images, Hub packs, drivers) from the R2 bucket `c2o-files`. TypeScript, no
framework. **Live at https://getc2o.com** (first deploy 2026-12-01).

## Preview
```sh
npm install   # first time only
npm run dev   # http://localhost:8787
```
`wrangler dev` builds the pages, then runs the Worker with a local, empty R2.
Nothing connects to your Cloudflare account.

## Commands
| Command | What it does |
|---|---|
| `npm run dev` | local preview |
| `npm run build` | write the pages into `public/` |
| `npm test` | build, Worker tests (in `workerd`), then Node tests |
| `npm run typecheck` | generate types and type-check |

Needs Node 22.12 or newer. Only development dependencies: wrangler, vitest,
`@cloudflare/vitest-plugin` and TypeScript. The pages use no framework and no
runtime packages.

## Layout
| Path | What |
|---|---|
| `src/` | the Worker: `/dl/*`, `/api/*`, `/download` |
| `pages/` | page contents; each starts with a title and description comment |
| `scripts/build.mjs` | layout, docs pages from `../docs/**/*.md`, search index, sitemap |
| `scripts/markdown.mjs` | the Markdown converter (build time only) |
| `public/assets/style.css` | the whole look; colour tokens at the top |
| `scripts/schematic.mjs` | the roadmap map: its parts, links, statuses and both layouts, drawn as SVG at build time |
| `public/assets/site.js` | the only script: search, copy buttons, docs menu, contents highlight |
| `public/assets/search.mjs` | search ranking over `/search.json` (loaded when search opens) |
| `public/assets/panic.mjs` | the `/panic` decoder (loaded on that page only) |
| `scripts/cf-token.sh` | keeps a Cloudflare API token in the Keychain |
| `public/` | static files; generated pages, `search.json` and the sitemap are not committed |
| `test/` | `*.test.ts` run in `workerd`, `*.test.mjs` in Node; `fixtures/panic/` holds panic links and their expected reports |
| `R2-LAYOUT.md` | bucket layout, index format, signature rules |
| `../research/website/RESEARCH.md` | what Cloudflare's docs said, with links |
| `../research/website-design/RESEARCH.md` | the design and docs research behind the current look |

## Docs pages
Every Markdown file under `../docs/` becomes a page:
- `docs/x.md` is `/docs/x`, `docs/modules/x.md` is `/docs/modules/x`, and so on
  for any subfolder. A folder's `README.md` is its overview page
  (`/docs/modules/`); the top-level `README.md` and `TABLEOFCONTENTS.md` are
  replaced by a generated `/docs/` index.
- The sidebar groups pages by folder: Project, Kernel modules (ordered by the
  milestone in the title, `(K1)` first), Decisions (by number). Page
  descriptions come from the tables in the folder `README.md` files.
- Each page gets breadcrumbs, an "On this page" list of its h2/h3 headings,
  a link on every heading, previous/next links in sidebar order, and a link
  to its source on GitHub. Relative links between docs go to the pages;
  links to code go to the `main` branch on GitHub.
- `search.json` holds one entry per page section (title, heading, URL, text)
  for every page except the 404.

## Script and search
Pages read fully without JavaScript. `site.js` adds:
- **Search:** a header button or Ctrl+K / Cmd+K opens a dialog; up and down
  move through results, Enter opens one, Esc closes. There is no single-key
  shortcut (WCAG 2.1.4). The first open loads `search.mjs` and `search.json`.
- Copy buttons on code blocks (not on the boot log, class `no-copy`).
- On narrow screens, the docs menu folds behind a button.
- The "On this page" entry for the section being read is highlighted.
- On `/panic`, the report decoder (below).

## The panic page
When the kernel panics it draws a QR code of `https://getc2o.com/panic#1.<digits>`
(format: `docs/modules/panic.md`, "The URL format"; decision 011). `/panic`
reads the report out of the fragment **in the browser**: browsers never send
the fragment to a server, and `panic.mjs` sends nothing, stores nothing and
writes text only, never HTML. It has its own inflate (RFC 1950/1951) so the
spec's limits for untrusted input hold the same in every browser: at most
8,000 digits, 64 KiB of report, 10-byte numbers, and a stream that ends
early, fails its Adler-32 or has bytes after it is refused with a readable
reason. It shows the message, build, CPU, thread, uptime, the exception
(ESR and SPSR in plain words) with all registers, and the log; "Copy as text"
copies the report (where a browser refuses, the text appears selected
instead), and the GitHub issues link fills nothing in. A box takes a pasted
link or bare digits too. Without JavaScript the page says so and points at
`tools/panic-decode.py`.

Tests (`test/panic.test.mjs`) decode real panic links: 4 printed by the
kernel under QEMU (panic, null-pointer fault, long message, panic with the
console lock held) and 30 from the kernel's fuzzed host test, each compared
field by field with `tools/panic-decode.py`'s output. To redo
`fixtures/panic/expected.json` after a format change:

```sh
python3 test/fixtures/panic/make-expected.py ../tools/panic-decode.py > test/fixtures/panic/expected.json
```

The inflater is checked against Node's zlib (stored, fixed, dynamic, RLE,
Huffman-only, many small blocks), cut and corrupted streams, a 10 MiB zip
bomb, and 3,000 mangled links that must only ever give a `PanicError`.

## Worker behaviour
- `GET`/`HEAD /dl/<key>`: streams the object. Content-Type by extension, always
  as an attachment. Single byte ranges (206, 416), `If-Range`, ETag and date
  conditions (304, 412). `images/` and `packs/` are cached for a year,
  everything else is revalidated. Missing key: 404. Keys with `..` and other
  odd shapes: 400. There is no listing.
- `/api/images.json`, `/api/packs.json` and their `.sig`: stored bytes,
  unchanged. 404 while they don't exist.
- `/download`: lists the images in `index/images.json`; "No downloads yet" when
  it is missing or empty.

## Changing things
- **Text:** edit `pages/*.html`. Claims must match `../docs/` and
  `../README.md`; label anything else "planned". The roadmap page is written by
  hand; a test fails if `docs/roadmap.md` gains or loses a phase, but not if a
  status changes, so update it with each milestone.
- **When a part's status changes:** its node in `scripts/schematic.mjs` (done,
  now, planned). Tests keep nodes from overlapping and labels inside their boxes.
- **At each kernel milestone:** the milestone tiles, the numbers (milestones
  done, boot cases, host test programs) and Fig. 4 in `pages/index.html`; the K
  table in `pages/roadmap.html`; `pages/compatibility.html`.
- **Pictures on the home page:** Fig. 1 and 2 are C2O's own screen in QEMU
  (`public/assets/shot-windows.png`: `desk "wintest try"`;
  `shot-text.png`: `textdemo` in a build with `FONT_DIR`). Take new ones when
  the desktop changes; never draw or retouch them (cropping is fine).
- **The boot log** (Fig. 3) is real output (QEMU 11.1, `-cpu cortex-a76 -smp 4
  -m 512M`, virtualization on, 2027-01-02): replace it with a fresh capture,
  never edit it by hand.
- **At the first release:** `pages/index.html` ("nothing to download"), the
  footer in `scripts/build.mjs`, and the compatibility and Hub pages state what
  exists today.
- **At go-live:** the roadmap page's phase 10.
- **Docs pages:** edit `../docs/*.md`; the build picks them up. Everything in
  those top-level files is published on the site.
- **Logo:** the full C2O mark (C 2 O) from `../brand/` everywhere, the header
  and tab icon included (Lao, 2026-12-01, over the brand rule that keeps the
  full mark above 96 px; rules in `../brand/README.md`). Copies here:
  `public/assets/c2o-mark.svg` = `brand/c2o-mark.svg` (header, SVG tab icon,
  home page), `public/assets/apple-touch-icon.png` = `brand/web/`'s, and
  `public/favicon.ico` packed from `brand/png/c2o-mark-{16,32,64}.png` with
  `python3 scripts/favicon-ico.py public/favicon.ico <the three PNGs>`. `public/assets/og.png` (1200x630, link previews) is drawn from
  the mark's geometry: `python3 scripts/og-image.py ../brand/c2o-mark-geometry.json public/assets/og.png`.
  If the mark changes, copy the files again and redraw `og.png`.
- **Look:** Twinlight, the design of C2O's own desktop
  (`../research/desktop/RESEARCH.md`): content is opaque, controls (header,
  phone bar, search, docs menu, buttons) are translucent glass, corners are
  rounded, motion is springs. Describe it only in C2O's own terms.
- **Colours:** the tokens at the top of `public/assets/style.css`. `--blue` and
  `--deep` are too dark for text on black. `--glass-thin` carries only the main
  text colour, `--glass` also the secondary one; a test checks both stay
  readable over a white backdrop.
- **Fallbacks:** glass turns solid for reduced transparency, more contrast and
  browsers without `backdrop-filter`; motion only runs without a reduced-motion
  setting. No gradients, no web fonts, only files from this site. The tests
  enforce these. `public/assets/wallpaper.svg` is our own drawing.
- **Security headers:** `src/http.ts` and `public/_headers` must match.
- **Keep `no-transform`** on pages (`public/_headers`, `src/download-page.ts`).
  Without it the zone added a Cloudflare analytics beacon and a bot-check
  script to every page (seen on the first deploy). The CSP allows scripts and
  fetches from this site only (`script-src 'self'; connect-src 'self'`), so
  injected scripts are blocked too. Pages may load only `/assets/site.js`, as
  a file (a test checks): no inline scripts, styles or event attributes.

## Cloudflare token
Deploying needs either `npx wrangler login` or an API token. The script keeps a
token in the macOS Keychain, never in a file:

```sh
scripts/cf-token.sh set               # paste it at the hidden prompt
scripts/cf-token.sh wrangler whoami   # use it
scripts/cf-token.sh remove
```
Make the token from the "Edit Cloudflare Workers" permissions, limited to one
account and the getc2o.com zone, with an expiry date. Anything running as your
user can use a stored token.

## Deploying
Lao decides when. From this folder, with a token stored (see above):

```sh
npm test
CLOUDFLARE_ACCOUNT_ID=<account that holds getc2o.com> scripts/cf-token.sh wrangler deploy
```
The account variable is only needed when the login can see several accounts.

Already set up (2026-12-01): the R2 bucket `c2o-files`, bound as `OS_FILES`,
and the custom domain `getc2o.com` (in `wrangler.jsonc`; Cloudflare manages its
DNS record and certificate). The bucket is empty.

A deploy publishes the working tree, including the docs pages built from
`../docs/*.md`, so check those files first. Their links point at the `main`
branch on GitHub.

Not decided: `www.getc2o.com` (not set up), HSTS, the Workers plan (on the free
plan, `/dl`, `/api` and `/download` count against 100,000 requests a day), and
whether Cloudflare's own `robots.txt` or analytics features stay off for the
zone (they can add content or scripts the repository doesn't control).
