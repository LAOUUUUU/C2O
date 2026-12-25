# External research: Translucent "glass" UI material on a static website
**Date:** 2026-12-25

## Key findings

**1. backdrop-filter**
- Unprefixed support: Chrome 76, Edge 79, Firefox 103, Safari 18 (iOS Safari 18). Android Chrome and Firefox Android mirror desktop. Source: MDN BCD (https://raw.githubusercontent.com/mdn/browser-compat-data/main/css/properties/backdrop-filter.json). caniuse global 97.21% (Nov 2026 usage) (https://caniuse.com/css-backdrop-filter).
- Prefix: `-webkit-backdrop-filter` shipped in Safari 9 and Edge 17 (removed in Edge 79); BCD lists no removal for Safari. Safari 18+ and current Chrome/Firefox/Edge need no prefix. A `-webkit-` line is only needed for Safari 9-17 (BCD). Firefox was disabled by default before 103 (caniuse). BCD also notes that before Firefox 123 it was unsupported on systems with an unknown GPU vendor.
- Feature detection: `@supports (backdrop-filter: none) { ... } @supports not (backdrop-filter: none) { ... }` with a pre-blurred image fallback (https://web.dev/articles/backdrop-filter.md, undated).
- Backdrop root: an element with any of these becomes a backdrop root, so backdrop-filter only sees content painted between it and that element: the root element, `filter` other than none, `opacity` < 1, `mask`/`mask-image`/`mask-border`/`clip-path` other than none, `backdrop-filter` other than none, `mix-blend-mode` other than normal, and `will-change` set to any of those properties. MDN's example: a parent with `opacity: 0.9` makes a child's blur see only the parent's content (https://developer.mozilla.org/en-US/docs/Web/CSS/backdrop-filter). The MDN "Backdrop_root" guide URL returned 404 when I tried it.
- Performance: web.dev says "Caution: backdrop-filter may harm performance. Test it before deploying," and recommends an image fallback instead of a polyfill (https://web.dev/articles/backdrop-filter.md). Mozilla bug 1732817 (open, updated about a year ago; a large site scrolling on Firefox for Android) found that backdrop-filter stopped picture caching from working, so the whole page was redrawn on every scroll: "picture caching doesn't work very well on this page due to the presence of a backdrop filter" (https://bugzilla.mozilla.org/show_bug.cgi?id=1732817). Later comments in that bug report similar lag on YouTube and Twitter with a blurred fixed bar over scrolling content. Sticky headers over scrolling content are therefore the costliest pattern.
- Safari 27.3 (released 2026-12-14) runs accelerated time-based animations of `opacity`, `filter` and `backdrop-filter` in the compositor (Safari 26.4 did this for scroll-driven animations) (https://developer.a large site/documentation/safari-release-notes/safari-27_3-release-notes.md). I did not check other engines for this.

**2. Edge refraction via `backdrop-filter: url(#svgFilter)` with feDisplacementMap**
- Chromium is the only engine I found evidence renders it. Safari: WebKit bug 245510 ("backdrop-filter: url(#some-svg-filter) doesn't work with SVG filters like feDisplacementMap") is still NEW, last updated 2026-09-05, with the feature work pending in PR 68614 (https://bugs.webkit.org/show_bug.cgi?id=245510). A May 2026 report says an SVG filter in a foreignObject fails in Safari only, and that the reporter used it because backdrop-filter "only works in Chrome at the moment" (reporter's claim, https://bugs.webkit.org/show_bug.cgi?id=313914).
- Firefox: bug 1808785 was closed RESOLVED INVALID. Mozilla's graphics engineer wrote, "We don't currently support SVG filter graphs on backdrop-filter" (https://bugzilla.mozilla.org/show_bug.cgi?id=1808785). Exact date not shown.
- Feature detection: I found no source for testing a `url()` value with `@supports` or `CSS.supports()`. Gate the refraction layer only after testing it in the browser, and keep plain blur as the default.
- Fallback: plain `backdrop-filter: blur()` over a near-opaque tinted background, or the pre-blurred image (web.dev, above).
- A survey of demos (https://blog.master.dev/?p=6644) lists ones that combine feDisplacementMap and feGaussianBlur with backdrop-filter url(), a React glass effect library and a tutorial. That article makes no browser-support claims and recommends no fallback.

**3. Media features (BCD, https://raw.githubusercontent.com/mdn/browser-compat-data/main/css/at-rules/media.json)**
- `prefers-reduced-transparency`: Chrome 118, Edge 118, Firefox 113 (only behind `layout.css.prefers-reduced-transparency.enabled`), Safari NOT supported. Experimental (MDN: https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/prefers-reduced-transparency).
- `prefers-reduced-motion`: Chrome 74, Edge 74, Firefox 63 (Firefox Android 64), Safari 10.1.
- `prefers-contrast`: Chrome 96, Edge 96, Firefox 101, Safari 14.1. Values: no-preference, more, less, custom (https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/prefers-contrast).
- `forced-colors`: Chrome 89, Edge 79, Firefox 89, Safari 16. On Safari/iOS `forced-colors: active` never matches (BCD note).
- Practical: give `prefers-reduced-transparency: reduce` an opaque or near-opaque fallback, since Safari ignores it and Firefox needs a flag.

**4. corner-shape (superellipse/squircle)**
- Chrome 139 (stable 2025-08-05; https://developer.chrome.com/blog/new-in-chrome-139), Edge 139, Chrome Android 139 (BCD, https://raw.githubusercontent.com/mdn/browser-compat-data/main/css/properties/corner-shape.json).
- Safari 27.3 (2026-12-14): "Added support for the `corner-shape` property. (184950973)" (https://developer.a large site/documentation/safari-release-notes/safari-27_3-release-notes.md). WebKit bug 319759 "Implement superellipse case" was fixed in Nightly on 2026-07-20 (https://bugs.webkit.org/show_bug.cgi?id=319759). Safari releases before 27.3 do not support it.
- Firefox: caniuse lists desktop Firefox 165 as supported (https://caniuse.com/mdn-css_properties_corner-shape). BCD lists only "preview" and gives no version. Firefox 158 (2026-10-13) shipped it only in Nightly behind `layout.css.corner-shape.enabled` (https://developer.mozilla.org/en-US/Firefox/Releases/158; bug 2070927, https://bugzilla.mozilla.org/show_bug.cgi?id=2070927). I could not open the Firefox 165 notes (404).
- Syntax (MDN, https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/Properties/corner-shape): `corner-shape: squircle` equals `superellipse(2)`; `superellipse(<number> | infinity | -infinity)`. No effect unless `border-radius` is non-zero, and no effect when `border-shape` is set.
- Fallback: plain `border-radius` already works everywhere. Wrap the squircle in `@supports (corner-shape: squircle)`. I did not confirm that this exact @supports form works in every engine.

**5. CSP and inline SVG `<filter>` referenced by url(#id)**
- Not confirmed by a source. CSP3 (Working Draft, 2026-12-08, https://www.w3.org/TR/CSP3/) says inline checks apply to `style` attributes and inline style blocks; the part I could read did not cover style-src in detail or fragment-only URLs.
- Reasoning only: a `url(#id)` pointing into the same document does not create a network request, so `style-src 'self'` should not block it. The inline `<svg>` is markup, not a style. Avoid `style="..."` attributes on the SVG elements and JS-set `element.style` inside the SVG, since those are the known CSP trips (a Mozilla bug about SVG style set before insertion, bug 1637954, appeared in search results but I did not open it). Test in Chrome, Firefox and Safari with the exact policy before relying on it.

**6. linear() spring-like easing**
- Chrome 113, Edge 113, Firefox 112, Safari 17.2 (BCD, https://raw.githubusercontent.com/mdn/browser-compat-data/main/css/types/easing-function.json; MDN: "widely available since December 2023", https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/Values/easing-function/linear).
- Generator by Jake Archibald and Adam Argyle, with Spring, Bounce, Simple elastic and Material presets (https://developer.chrome.com/docs/css-ui/css-linear-easing-function, undated).
- Detection and fallback: "Use `CSS.supports()` to check if the browser handles the `linear()` function," and "The browser will ignore the `linear()` value if it doesn't recognize it, falling back to the previous valid declaration" (https://developer.chrome.com/docs/modern-web-guidance/guides/ui-behaviors/physics-based-easing, undated). Write the plain `transition` first, then the `linear()` version.
- Animate only `transform` and `opacity` with linear() easing. Do not animate `backdrop-filter` or layout properties.

## Current best practices
- Ship glass as a progressive enhancement: opaque or tinted background first, then `@supports (backdrop-filter: blur(1px)) { ... }`. Add `-webkit-backdrop-filter` only if you must support Safari 9-17.
- Keep blur areas small. Do not put a blurred sticky header over long scrolling content on phones without measuring on a real mid-range Android device. Consider a solid background once scrolled, or blur only the bar itself.
- Respect `prefers-reduced-transparency: reduce` (Chrome/Edge; Firefox only with its flag; Safari does not match), `prefers-reduced-motion: reduce` (all engines) and `forced-colors: active` (Chrome/Edge/Firefox; Safari never matches it).
- Use `corner-shape` only as a progressive enhancement; `border-radius` is the default.
- Animate with `linear()` plus a plain-transition fallback.

## Breaking changes / gotchas
- Backdrop root: any ancestor with `opacity < 1`, `filter`, `mask`, `clip-path`, `mix-blend-mode`, `backdrop-filter` or `will-change` on those properties will cut off the blur. Check the header's parents before debugging a "blur does nothing" bug.
- `backdrop-filter: url(#svg)` looks correct only in Chromium today. Ship it as an extra layer, not the only glass look.
- Firefox corner-shape status depends on whether 165 is stable (caniuse says yes, but I could not confirm the release notes).
- Safari 27.3 is the first Safari with corner-shape (Dec 2026), so older iPhones show plain border-radius corners.

## Unverified
- CSP behavior for `url(#id)` to an inline SVG filter under `style-src 'self'`: no source found either way.
- Chrome's rendering of `backdrop-filter: url(#svg)` comes only from secondary reports and bug comments, not from a Chrome release note or a Chromium bug I opened.
- A working feature test for the `url()` form (`@supports (backdrop-filter: url(#x))`) was not confirmed.
- Blur-radius numbers (8-16px, "beyond ~20px nobody can tell") come from secondary guides only; I did not verify them.
- Firefox corner-shape in the stable channel (caniuse says 165; MDN Firefox 165 notes returned 404).
- prefers-reduced-transparency in Safari: BCD says not supported; WebKit bug 175497 was not opened.
- Whether Safari 27.3's "external and data: URL filter references" entry covers `backdrop-filter`: the entry is about `filter`, so I assume it does not.
- The Frontend Masters article (redirected to master.dev) was not read; the Master.dev copy was.
- caniuse's backdrop-filter page did not expose per-browser rows through my fetch, so per-browser versions come from BCD.
- The Chrome linear() article and physics guide have no visible dates.

## Sources
- https://developer.mozilla.org/en-US/docs/Web/CSS/backdrop-filter: MDN backdrop-filter page with the backdrop-root list and the opacity example (undated, read 2026-12-25)
- https://raw.githubusercontent.com/mdn/browser-compat-data/main/css/properties/backdrop-filter.json: MDN BCD, backdrop-filter versions and prefix (current main branch, undated)
- https://raw.githubusercontent.com/mdn/browser-compat-data/main/css/at-rules/media.json: MDN BCD, reduced-transparency, reduced-motion, contrast and forced-colors (current main, undated)
- https://raw.githubusercontent.com/mdn/browser-compat-data/main/css/properties/corner-shape.json: MDN BCD, corner-shape versions (current main, undated)
- https://raw.githubusercontent.com/mdn/browser-compat-data/main/css/types/easing-function.json: MDN BCD, linear() versions (current main, undated)
- https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/Properties/corner-shape: MDN corner-shape syntax and notes (undated)
- https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/prefers-reduced-transparency: MDN description (undated)
- https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/At-rules/@media/prefers-contrast: MDN values (undated)
- https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/Values/easing-function/linear: MDN linear() page (baseline since Dec 2023)
- https://developer.mozilla.org/en-US/Firefox/Releases/158: Firefox 158 notes, released 2026-10-13
- https://caniuse.com/css-backdrop-filter: caniuse support table, usage Nov 2026
- https://caniuse.com/mdn-css_properties_corner-shape: caniuse corner-shape table, usage Nov 2026
- https://web.dev/articles/backdrop-filter.md: web.dev guide, undated, cites Chrome 76
- https://developer.a large site/documentation/safari-release-notes/safari-27_3-release-notes.md: Safari 27.3 notes, released 2026-12-14
- https://developer.chrome.com/blog/new-in-chrome-139: Chrome 139 post, 2025-08-05
- https://developer.chrome.com/docs/css-ui/css-linear-easing-function: Chrome linear() article, undated
- https://developer.chrome.com/docs/modern-web-guidance/guides/ui-behaviors/physics-based-easing: Chrome physics-based easing guide, undated
- https://www.w3.org/TR/CSP3/: CSP Level 3 Working Draft, 2026-12-08 (excerpt only)
- https://www.w3.org/TR/css-conditional-3/: CSS Conditional 3, CR draft 2024-08-15 (@supports rules; no url() detail found)
- https://bugs.webkit.org/show_bug.cgi?id=245510: WebKit, backdrop-filter url() open, updated 2026-09-05
- https://bugs.webkit.org/show_bug.cgi?id=313914: WebKit, SVG filter in foreignObject Safari-only, updated 2026-05-26
- https://bugs.webkit.org/show_bug.cgi?id=319759: WebKit, corner-shape superellipse fixed in Nightly 2026-07-20
- https://bugzilla.mozilla.org/show_bug.cgi?id=1808785: Mozilla, SVG filter graphs in backdrop-filter, RESOLVED INVALID (date not shown)
- https://bugzilla.mozilla.org/show_bug.cgi?id=1732817: Mozilla, backdrop-filter scrolling on Firefox for Android, open (about 5 years old)
- https://bugzilla.mozilla.org/show_bug.cgi?id=2070927: Mozilla, corner-shape in Nightly, fixed for 158 (re-landed)
