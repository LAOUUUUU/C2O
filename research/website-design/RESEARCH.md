# Research: what makes developer, OS and docs sites look and work well

**Date:** 2026-12-01
**For:** the getc2o.com redesign (`website-c2o/`), above all its docs pages.
**Method:** three research agents (Haiku) fetched real sites and primary
docs on 2026-12-01; this file sums up what they found and what we take from
it. Every claim below has a source. Anything not checked on a live page is
marked *unverified*. Fetches returned page text, not rendered pages, so
colours, fonts and spacing of the example sites are not verified.

## 1. What strong, restrained dev and OS sites do

| Site | What they show | Source |
|---|---|---|
| Odin | Code samples with a filename label, a Copy control and the expected output as comments; headings over rules | https://odin-lang.org/ |
| seL4 | Dated news list, real release numbers, a three-word tagline | https://sel4.systems/ |
| TigerBeetle | Real numbers (throughput, latency) as the visuals, with footnotes; one install line | https://tigerbeetle.com/ |
| Oxide | Real product material (console table, Terraform), hairline rules, "Fig. N" captions | https://oxide.computer/ |
| Hare | One "Hello, world", dated news, a rule above the footer, no boxes | https://harelang.org/ |
| Zed | The product itself (editor screenshots) is the image | https://zed.dev/ |
| Asahi Linux | One terminal line (`curl … \| sh`), plain sections | https://asahilinux.org/ |
| Zig | Code labelled `index.zig`, a separate shell block with test output (but emoji bullets, which we avoid) | https://ziglang.org/ |

All read 2026-12-01.

**Takeaway:** the striking sites use *their real material* as the visual:
terminal output, code, numbers, dated progress, captions. No illustrations,
no gradients. For C2O that means: the actual boot log, the K1-K7 milestone
table, the layered architecture, test counts.

## 2. Docs sites: layout and navigation

- **Three columns** are the norm: grouped sidebar left, content, "On this
  page" right (Deno, Bun, Tailwind, MDN, Asahi docs; Starlight and
  Docusaurus default to it). https://docs.deno.com/runtime/,
  https://bun.sh/docs, https://asahilinux.org/docs/,
  https://docusaurus.io/docs/markdown-features/toc (updated 2026-07-10).
- **On-page contents:** Starlight and Docusaurus default to h2-h3.
  https://starlight.astro.build/reference/configuration/ (updated 2026-11-13).
  Asahi puts "On this page" at the top of the content column.
- **Heading anchors:** on by default in Starlight (`headingLinks: true`);
  `#` on hover in Bun; `§` in Zig. https://ziglang.org/documentation/master/
- **Prev/next:** Starlight's `pagination` is on by default (same source);
  mdBook binds ← and → to chapters.
  https://rust-lang.github.io/mdBook/format/theme/index.html
- **Sidebar groups:** Starlight autogenerates groups per folder, sorted by
  file name. https://starlight.astro.build/guides/sidebar/ (updated 2026-05-07)
- **Breadcrumbs:** every node links to an ancestor, the current page is last
  and not a link; skip them on flat sites; they wrap badly on mobile.
  https://www.nngroup.com/articles/breadcrumbs/ (reviewed 2026-09-01)
- **Source links:** "Edit this page" / "View on GitHub" (Deno, Bun, MDN).
- Sidebar and content widths and breakpoints of these sites: *unverified*
  (theme CSS not reachable). Starlight's docs show `--sl-content-width: 50rem`
  as an example. https://starlight.astro.build/guides/css-and-tailwind/

## 3. Search without a backend

- Pagefind (Starlight's default) indexes the built HTML and has no server;
  index split into chunks. https://pagefind.app/docs/,
  https://starlight.astro.build/guides/site-search/ (updated 2026-11-12)
- mdBook prebuilds its index and links results to sections
  (`heading-split-level`), shows 30-word teasers, boosts titles.
  https://rust-lang.github.io/mdBook/format/configuration/renderers.html
- Docusaurus: local search suits sites whose "index is small and can be
  downloaded to your users' browsers". https://docusaurus.io/docs/search
- Libraries: MiniSearch (MIT, prefix + fuzzy + field boost), FlexSearch
  (Apache-2.0, 4.5-16 kB gz), Lunr (docs from 2020).
  https://github.com/lucaong/minisearch, https://github.com/nextapps-de/flexsearch,
  https://lunrjs.com/guides/index_prebuilding.html
- **Keys:** Deno shows ⌘K with a hint panel (↑↓, Enter, Esc). WCAG 2.1.4
  (Level A): a single-character shortcut such as `/` must be switchable off,
  remappable, or only active on focus.
  https://www.w3.org/WAI/WCAG21/Understanding/character-key-shortcuts
  (updated 2026-10-04). A document keydown listener must skip inputs,
  textareas, selects and contenteditable.
- **Accessible results:** the APG combobox pattern (`aria-expanded`,
  `aria-controls`, `aria-activedescendant`), or a plain list of links with
  a polite live region for the count.
  https://www.w3.org/WAI/ARIA/apg/patterns/combobox/

**Takeaway:** C2O has about 20 doc pages (63 kB of Markdown). A
hand-written search over a prebuilt JSON of sections (page, heading,
anchor, text) is enough and adds no dependency. Rank title > heading >
text, prefix matching, results linking to sections like mdBook.

## 4. Code blocks and tables

- mdBook shows a copy button on code by default (`copyable`). Odin labels
  samples with a filename; MDN and Zig label by language.
- Expressive Code (Starlight) does not wrap by default: long lines scroll.
  https://expressive-code.com/reference/configuration/
- Starlight makes tables `display: block; overflow: auto` so wide tables
  scroll inside the column.
  https://unpkg.com/@astrojs/starlight@0.43.2/style/markdown.css
- Copy button pattern: `navigator.clipboard.writeText` in try/catch, a
  `role="status"` message beside the button ("Copied" / "Copy failed"); the
  button only exists with JS.
  https://developer.chrome.com/docs/modern-web-guidance/guides/ui-components/copy-button,
  https://design-patterns.service.justice.gov.uk/components/copy-button
  (added 2026-01). The Clipboard API needs HTTPS and a user click; no CSP
  directive governs it. https://developer.mozilla.org/en-US/docs/Web/API/Clipboard/writeText

## 5. Readability and type

- Line length 50-75 characters, line height about 1.5, max width about 70ch.
  https://baymard.com/research-articles/line-length-readability (2022-05-10);
  45-90 in https://practicaltypography.com/line-length.html. WCAG 1.4.8
  (AAA): at most 80 characters, line spacing at least 1.5.
  https://www.w3.org/WAI/WCAG21/Understanding/visual-presentation.html
- Fluid type: `clamp()` with a `rem` minimum and a small `vw` slope, max at
  most 2.5x the min, test at zoom (vw-only sizes fail 1.4.4).
  https://smashingmagazine.com/2023/11/addressing-accessibility-concerns-fluid-type
- `text-wrap: balance` is ignored past 6 lines in Chromium; `pretty` for
  body text. https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/Properties/text-wrap
- `font-variant-numeric: tabular-nums` for stats and tables.
  https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/Properties/font-variant-numeric
- System font stacks (CC0): monospace `ui-monospace, 'Cascadia Code',
  'Source Code Pro', Menlo, Consolas, 'DejaVu Sans Mono', monospace`.
  https://github.com/system-fonts/modern-font-stacks

## 6. Fonts: self-host or system

- Inter, JetBrains Mono, IBM Plex, Geist / Geist Mono, Space Grotesk and
  Commit Mono are SIL OFL 1.1; Berkeley Mono is commercial. OFL allows
  self-hosting with the licence shipped beside the files; a subset is a
  modified version and may not use a Reserved Font Name (Inter declares
  one; Geist declares none). https://openfontlicense.org/ofl-faq/,
  https://github.com/rsms/inter, https://github.com/vercel/geist-font/blob/main/LICENSE.txt
- Self-hosting needs `font-src 'self'`, WOFF2 only, `font-display`
  (`optional` avoids layout shift). https://web.dev/articles/font-best-practices

**Decision for now:** system fonts. They cost nothing, need no download and
no CSP change, and the look comes from weight, size and spacing. Geist +
Geist Mono (OFL, no reserved name) is the best candidate if Lao wants a
house face later; that means downloading the font files, which needs Lao's
OK.

## 7. Dark theme, contrast, motion, accessibility

- WCAG 2.2: text 4.5:1 (large 3:1); UI parts and focus indicators 3:1.
  https://www.w3.org/WAI/WCAG22/Understanding/contrast-minimum.html,
  https://www.w3.org/WAI/WCAG22/Understanding/non-text-contrast.html
  (both updated 2026-10-04). `#00599C` on black is about 3.4:1: fine for
  rules and blocks, not for small text (our existing test already forbids it).
- Pure white on pure black is said to "halate"; off-white text is the usual
  fix. *Unverified* (blogs and forums only). We keep `#E8EDF2`.
- Visible focus with `:focus-visible`, never removed.
  https://www.w3.org/WAI/WCAG22/Understanding/focus-visible.html
  Skip link first, revealed on focus. https://webaim.org/techniques/skipnav/
- Motion: put it inside `prefers-reduced-motion: no-preference`, prefer
  opacity. https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/prefers-reduced-motion
- Cross-document view transitions: `@view-transition { navigation: auto; }`
  on both pages, same origin only. Chrome/Edge 126+, Safari 18.2+, Firefox
  partial. https://developer.chrome.com/docs/web-platform/view-transitions/cross-document,
  https://caniuse.com/cross-document-view-transitions (Oct 2026 data).
  A progressive extra: browsers without it just navigate.
- `<details>` works without JS. https://developer.mozilla.org/en-US/docs/Web/HTML/Reference/Elements/details

## 8. CSP for a little JavaScript

- `default-src 'none'` is the fallback for `script-src`, `connect-src`,
  `font-src` and others, so today it blocks any script and any `fetch()`.
  https://developer.mozilla.org/en-US/docs/Web/HTTP/Reference/Headers/Content-Security-Policy/default-src,
  .../connect-src
- `script-src 'self'` without `'unsafe-inline'` blocks inline scripts and
  `on…=` attributes: use one external file and `addEventListener`.
  .../script-src
- `form-action 'none'` blocks a no-JS search form, so search is JS-only and
  its button is hidden without JS.

**Change:** add `script-src 'self'; connect-src 'self'` (same origin only)
to the header in `src/http.ts` and `public/_headers`. Everything else
stays.

## The plan this research sets

1. Black, flat and square stays. Typography carries it: system sans at
   heavy weights with tight tracking for headings, mono for labels, numbers
   and status, tabular numbers. Hairline rules and figure captions instead
   of boxes and shadows.
2. Real content as the visuals: the actual boot log (QEMU, 4 CPUs,
   2026-12-01), the K1-K7 table with K1-K5 done and K6 in progress, the
   layered architecture, test counts from `docs/state.md`.
3. Docs: every `docs/**/*.md` becomes a page (modules and decisions too);
   grouped sidebar; h2-h3 contents list; heading anchor links; breadcrumbs;
   prev/next; source link to GitHub; descriptions from the folder guides.
4. Search: prebuilt `search.json` of sections, a small ES module that ranks
   it, a dialog opened by a header button or Ctrl/⌘K (no bare `/`, per WCAG
   2.1.4), arrow keys, live result count.
5. Copy buttons on code blocks (JS only, `role="status"` feedback).
6. Without JS every page reads fully; search and copy buttons simply aren't
   there. Restrained motion only when the reader allows it.
