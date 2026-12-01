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
`@cloudflare/vitest-plugin` and TypeScript.

## Layout
| Path | What |
|---|---|
| `src/` | the Worker: `/dl/*`, `/api/*`, `/download` |
| `pages/` | page contents; each starts with a title and description comment |
| `scripts/build.mjs` | layout, docs pages from `../docs/*.md`, sitemap |
| `scripts/markdown.mjs` | the Markdown converter (build time only) |
| `scripts/cf-token.sh` | keeps a Cloudflare API token in the Keychain |
| `public/` | static files; generated pages are not committed |
| `test/` | `*.test.ts` run in `workerd`, `*.test.mjs` in Node |
| `R2-LAYOUT.md` | bucket layout, index format, signature rules |
| `../research/website/RESEARCH.md` | what Cloudflare's docs said, with links |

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
- **At the first release:** `pages/index.html` ("nothing to download"), the
  footer in `scripts/build.mjs`, and the compatibility and Hub pages state what
  exists today.
- **At go-live:** the roadmap page's phase 10.
- **Docs pages:** edit `../docs/*.md`; the build picks them up. Everything in
  those top-level files is published on the site.
- **Logo** (not final): replace `public/assets/logo.svg`, then remake
  `public/assets/og.png` (1200x630) and `apple-touch-icon.png` (180x180), which
  are flat PNG copies of the mark.
- **Colours:** the tokens at the top of `public/assets/style.css`. `--blue` and
  `--deep` are too dark for text on black; a test enforces this.
- **Security headers:** `src/http.ts` and `public/_headers` must match.
- **Keep `no-transform`** on pages (`public/_headers`, `src/download-page.ts`).
  Without it the zone added a Cloudflare analytics beacon and a bot-check
  script to every page (seen on the first deploy). The CSP blocks scripts too.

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
