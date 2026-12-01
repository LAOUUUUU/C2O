# Research: getc2o.com as a Cloudflare Worker (static assets + R2)

**Date:** 2026-11-30
**Method:** read Cloudflare's docs pages (their `index.md` form) and the npm
registry on that date. Nothing here is from memory. The site lives in
`website-c2o/`.

## Versions checked (npm, 2026-11-30)
| Package | Latest | Note |
|---|---|---|
| wrangler | 4.169.1 | needs Node 22.12 or newer |
| vitest | 5.1.2 | |
| @cloudflare/vitest-plugin | 1.10.1 | supports Vitest `^4.1.0 \|\| ^5.0.0` |
| @cloudflare/vitest-pool-workers | 0.23.0 | **deprecated**: renamed to `@cloudflare/vitest-plugin`, no more updates |
| typescript | 7.0.2 | |

Cloudflare's "test pool" is now the **Vitest plugin**. We use the new name.

## Wrangler config
- JSON (`wrangler.json` / `wrangler.jsonc`) and TOML are both supported. The
  docs recommend **`wrangler.jsonc`** for new projects; some newer features
  exist only for JSON config.
- `name`, `main` and `compatibility_date` are the minimum to deploy.
- `compatibility_date`: "you should always set `compatibility_date` to the
  current date" for a new project. Old dates keep working.
- `routes` entries take `pattern` and `custom_domain`. `workers_dev` defaults
  to false once routes are configured.
- `build.command` runs before `wrangler dev` and `wrangler deploy`;
  `build.watch_dir` says what `dev` watches.
- `wrangler types` writes `worker-configuration.d.ts` (runtime types plus
  `Env`); recommended over `@cloudflare/workers-types`.

Sources:
- https://developers.cloudflare.com/workers/wrangler/configuration/
- https://developers.cloudflare.com/workers/configuration/compatibility-dates/
- https://developers.cloudflare.com/workers/wrangler/custom-builds/
- https://developers.cloudflare.com/workers/languages/typescript/

## Static assets
- `assets.directory` is uploaded with the Worker; `assets.binding` gives the
  Worker `env.ASSETS.fetch()`.
- Default order: a matching asset is served **without running the Worker**; a
  request with no match goes to the Worker.
- `not_found_handling: "404-page"` serves the nearest `404.html` with status 404.
- **Trap:** with `not_found_handling` set and a compatibility date of
  2025-04-01 or later, *navigation requests* (`Sec-Fetch-Mode: navigate`)
  that match no asset **do not invoke the Worker**. Clicking a `/dl/...` link
  in a browser would get the 404 page. `run_worker_first` with route patterns
  turns that off for those routes, so we list `/dl/*`, `/api/*` and
  `/download`.
- `run_worker_first`: boolean or an array of patterns (`*` glob, `!` negation,
  at most 100). On the free plan those requests count against Worker request
  limits and get 429 past them; plain asset requests are free and unlimited.
- `html_handling` default `auto-trailing-slash`: `/hub` serves `hub.html`,
  `/hub.html` redirects (307) to `/hub`, `/docs/` serves `docs/index.html`.
- Default asset headers: `Cache-Control: public, max-age=0, must-revalidate`
  plus `ETag`. A `_headers` file changes them, but **does not apply to
  responses made by Worker code**, so the Worker sets its own.
- Static assets don't answer range requests; downloads must go through the
  Worker (ours come from R2 anyway).

Sources:
- https://developers.cloudflare.com/workers/static-assets/
- https://developers.cloudflare.com/workers/static-assets/binding/
- https://developers.cloudflare.com/workers/static-assets/routing/worker-script/
- https://developers.cloudflare.com/workers/static-assets/routing/static-site-generation/
- https://developers.cloudflare.com/workers/static-assets/routing/advanced/html-handling/
- https://developers.cloudflare.com/workers/static-assets/headers/
- https://developers.cloudflare.com/workers/static-assets/billing-and-limitations/
- https://developers.cloudflare.com/workers/configuration/compatibility-flags/

## R2 from a Worker
- Config: `"r2_buckets": [{ "binding": "OS_FILES", "bucket_name": "c2o-files" }]`.
- `head(key)` returns metadata or `null`. `get(key, options)` returns the
  object with a streaming `body`, or `null`.
- `get` options: `range` (an `R2Range` `{offset,length}` / `{suffix}`, or the
  request `Headers`) and `onlyIf` (`R2Conditional` or the request headers).
- When an `onlyIf` precondition fails, `get` returns the object **without a
  body** (so the Worker answers 304 or 412 itself). `If-Range` is the one
  conditional header R2 does not handle.
- A range that can't be satisfied makes `get` **throw**, message ending
  `(10039)`; the docs say to `head()` then answer 416 with
  `Content-Range: bytes */<size>`.
- With a `Headers` range, R2 reads the whole object when the header is
  malformed or asks for several ranges.
- Use `httpEtag` (already quoted) for the `ETag` header. `writeHttpMetadata()`
  copies stored `Content-Type` and friends.
- R2 is strongly consistent: a finished write is visible everywhere at once.
- Object keys are at most 1024 bytes. Response bodies from a Worker have no
  size limit; the CDN cache limit is 512 MB (Free/Pro/Business).

Sources:
- https://developers.cloudflare.com/r2/api/workers/workers-api-reference/
- https://developers.cloudflare.com/r2/api/workers/workers-api-usage/
- https://developers.cloudflare.com/r2/api/error-codes/
- https://developers.cloudflare.com/r2/reference/consistency/
- https://developers.cloudflare.com/workers/platform/limits/

## Local development
- `wrangler dev` uses **local simulations** of bindings by default; a binding
  touches the real resource only with `remote: true`. We never set it.
- `wrangler r2 object put <bucket>/<key> --file <f> --local` seeds the local
  bucket.

Sources:
- https://developers.cloudflare.com/workers/local-development/
- https://developers.cloudflare.com/workers/wrangler/commands/r2/

## Tests
- `vitest.config.ts` uses `cloudflareTest({ wrangler: { configPath } })` from
  `@cloudflare/vitest-plugin`; `remoteBindings: false` keeps runs offline.
  Tests run inside `workerd` with a local R2, isolated per test file.
- `env` and `exports` come from `cloudflare:workers`;
  `exports.default.fetch()` calls the Worker **and skips asset routing**.
- To test asset-first routing, use `createTestHarness()` from `wrangler`
  (`server.listen()`, `server.fetch()`, `server.getWorker().getEnv()` to seed
  storage, `server.reset()`, `server.close()`). It runs in plain Node.

Sources:
- https://developers.cloudflare.com/workers/testing/vitest-integration/
- https://developers.cloudflare.com/workers/testing/vitest-integration/write-your-first-test/
- https://developers.cloudflare.com/workers/testing/vitest-integration/configuration/
- https://developers.cloudflare.com/workers/testing/vitest-integration/test-apis/
- https://developers.cloudflare.com/workers/testing/vitest-integration/migration-guides/migrate-to-vitest-plugin/
- https://developers.cloudflare.com/workers/testing/test-harness/get-started/
- https://developers.cloudflare.com/workers/testing/test-harness/prepare-test-state/

## Deploying (not done)
- A Custom Domain (`routes: [{ pattern, custom_domain: true }]`) needs an
  active Cloudflare zone for getc2o.com; Cloudflare then creates the DNS
  record and certificate. It can't be added over an existing CNAME.
- Workers also has an opt-in response cache (`"cache": { "enabled": true }`).
  We leave it off for now: R2 reads are strongly consistent and simple.

Sources:
- https://developers.cloudflare.com/workers/configuration/routing/custom-domains/
- https://developers.cloudflare.com/workers/cache/

## What this means for the design
1. `wrangler.jsonc`, `compatibility_date` 2026-11-30, assets from `public/`,
   `not_found_handling: "404-page"`, `run_worker_first` for the three dynamic
   routes.
2. `/dl/<key>`: parse the single `Range` ourselves (so a valid range always
   answers 206, and `Content-Range` comes from the object size), handle
   `If-Range`, 416 from error 10039, `HEAD` through `head()`. The `ETag` and
   date conditions are checked in the Worker instead of `onlyIf`, so `GET` and
   `HEAD` share one rule and 304 and 412 can't be mixed up.
3. Security headers: `_headers` for assets, the same set added in the Worker.
4. Tests: the Vitest plugin for the Worker, `createTestHarness()` for routing.

## Not verified
- Behaviour on Cloudflare's real network (nothing was deployed).
- Whether the edge changes headers such as `Content-Length` on large streamed
  downloads on this zone's plan.
