// The built site: metadata, links, sitemap, and the look's rules.
import { existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, relative } from "node:path";
import { fileURLToPath } from "node:url";
import { afterAll, describe, expect, it } from "vitest";
import { build } from "../scripts/build.mjs";

const root = fileURLToPath(new URL("..", import.meta.url));
const docs = join(root, "../docs");
const out = mkdtempSync(join(tmpdir(), "c2o-site-"));
build({ out });
afterAll(() => rmSync(out, { recursive: true, force: true }));

const walk = (dir) =>
	readdirSync(dir, { withFileTypes: true }).flatMap((e) =>
		e.isDirectory() ? walk(join(dir, e.name)) : [join(dir, e.name)],
	);
const pages = Object.fromEntries(walk(out).filter((f) => f.endsWith(".html")).map((f) => [relative(out, f), readFileSync(f, "utf8")]));
const routeOf = (file) => `/${file.replace(/(index)?\.html$/, "")}`;
const routes = new Map(Object.keys(pages).map((f) => [routeOf(f), pages[f]]));
const one = (html, re) => html.match(re)?.[1];
const docFiles = readdirSync(docs).filter((f) => f.endsWith(".md"));

describe("built pages", () => {
	it("has the pages of the brief and one per file in docs/", () => {
		for (const route of ["/", "/hub", "/download", "/compatibility", "/roadmap", "/panic", "/docs/", "/404"])
			expect(routes.has(route), route).toBe(true);
		// One page per document is checked in docs.test.mjs.
		expect(Object.keys(pages).filter((f) => f.startsWith("docs/")).length).toBeGreaterThanOrEqual(docFiles.length);
		expect(pages["docs/roadmap.html"]).toContain("Personalities");
		expect(pages["docs/index.html"]).toContain('href="/docs/state"');
	});

	it.each(Object.keys(pages))("%s has its metadata", (file) => {
		const html = pages[file];
		expect(html).toMatch(/^<!doctype html>\n<html lang="en">/);
		expect(html).toContain('name="viewport"');
		expect(html.match(/<h1[ >]/g)).toHaveLength(1);
		const title = one(html, /<title>([^<]+)<\/title>/);
		const description = one(html, /<meta name="description" content="([^"]+)">/);
		expect(title).toBeTruthy();
		expect(description.length).toBeGreaterThan(30);
		expect(description.length).toBeLessThanOrEqual(160);
		expect(html).toContain(`<meta property="og:title" content="${title}">`);
		expect(html).toContain(`<meta property="og:description" content="${description}">`);
		expect(html).toContain('<meta property="og:image" content="https://getc2o.com/assets/og.png">');
		expect(html).toContain('<link rel="icon" href="/assets/c2o-mark.svg" type="image/svg+xml">');
		expect(html).toContain('<link rel="icon" href="/favicon.ico" sizes="16x16 32x32 64x64">');
		if (file === "404.html") expect(html).toContain('content="noindex"');
		else expect(html).toContain(`<link rel="canonical" href="https://getc2o.com${routeOf(file)}">`);
	});

	it("gives every page its own title and description", () => {
		for (const re of [/<title>([^<]+)</, /name="description" content="([^"]+)"/]) {
			const values = Object.values(pages).map((html) => one(html, re));
			expect(new Set(values).size).toBe(values.length);
		}
	});

	it("has no broken internal links or anchors", () => {
		const broken = [];
		for (const [file, html] of Object.entries(pages)) {
			for (const [, url] of html.matchAll(/(?:href|src)="([^"]*)"/g)) {
				if (/^(https?:|mailto:)/.test(url)) continue;
				const [path, anchor] = url.split("#");
				const page = path === "" ? html : routes.get(path);
				if (page) {
					if (anchor && !page.includes(`id="${anchor}"`)) broken.push(`${file}: ${url}`);
				} else if (!(path.startsWith("/") && existsSync(join(root, "public", path)) && path !== "/")) {
					if (!path.startsWith("/api/")) broken.push(`${file}: ${url}`);
				}
			}
		}
		expect(broken).toEqual([]);
	});

	it("loads nothing from other sites and runs only the site's own script file", () => {
		for (const [file, html] of Object.entries(pages)) {
			// Exactly one script: same origin, a file (no inline code), so the CSP needs no hashes.
			expect([...html.matchAll(/<script\b[^>]*>[^<]*<\/script>/g)].map((m) => m[0]), file).toEqual([
				'<script src="/assets/site.js"></script>',
			]);
			expect(html.match(/<script\b/g), file).toHaveLength(1);
			expect(html, file).not.toMatch(/<(iframe|style)[ >]/);
			expect(html, file).not.toMatch(/ (style|on[a-z]+)="/);
			expect(html, file).not.toMatch(/src="https?:/);
			for (const [, url] of html.matchAll(/<link [^>]*href="(https?:[^"]*)"/g))
				expect(url, file).toMatch(/^https:\/\/getc2o\.com\//);
		}
	});

	it("has a /panic page that works without sending anything", () => {
		const html = pages["panic.html"];
		// site.js loads the decoder when it finds these; the report goes into _panic-report.
		for (const id of ["_panic", "_panic-report", "_panic-input"]) expect(html).toContain(`id="${id}"`);
		expect(html).toMatch(/class="panic-nojs[ "]/);
		expect(html).not.toMatch(/<form\b/);
		const site = readFileSync(join(root, "public/assets/site.js"), "utf8");
		expect(site).toContain('import("/assets/panic.mjs")');
	});

	it("uses no emoji", () => {
		for (const [file, html] of Object.entries(pages)) {
			if (!file.startsWith("docs/")) expect(html, file).not.toMatch(/\p{Extended_Pictographic}/u);
		}
	});

	it("links every milestone row on the roadmap to its page", () => {
		const rows = [...pages["roadmap.html"].matchAll(/<th scope="row">([\s\S]*?)<\/th>/g)].map((m) => m[1]);
		expect(rows.length).toBeGreaterThanOrEqual(12);
		for (const row of rows) expect(row).toMatch(/^<a href="\/docs\/[^"]+">K\d+[ab]?<\/a>$/);
	});

	it("has a roadmap entry for every phase in docs/roadmap.md", () => {
		const phases = [...readFileSync(join(docs, "roadmap.md"), "utf8").matchAll(/^### (\d+)\./gm)].map((m) => m[1]);
		expect(phases.length).toBeGreaterThan(0);
		for (const n of phases) expect(pages["roadmap.html"]).toContain(`id="phase-${n}"`);
		expect(pages["roadmap.html"].match(/id="phase-\d+"/g)).toHaveLength(phases.length);
	});

	it("lists every page except the 404 in the sitemap", () => {
		const listed = [...readFileSync(join(out, "sitemap.xml"), "utf8").matchAll(/<loc>([^<]+)<\/loc>/g)].map((m) => m[1]);
		const expected = [...routes.keys()].filter((r) => r !== "/404").map((r) => `https://getc2o.com${r}`);
		expect(listed.sort()).toEqual(expected.sort());
	});

	it("uses the C2O mark from brand/ (Lao's pick, 2026-12-01)", () => {
		const asset = (name) => readFileSync(join(root, "public", name));
		// The full mark (C 2 O) everywhere, the header and tab icon included (Lao,
		// 2026-12-01, over the brand rule that keeps it above 96 px).
		const full = asset("assets/c2o-mark.svg").toString();
		expect(full).toContain('viewBox="0 0 326.733 260.000"');
		for (const id of ["hexA", "hexB", "overlap", "C-steel", "C-overlap", "2", "O"]) expect(full).toContain(`id="${id}"`);
		expect(full).not.toMatch(/<(script|image|use|foreignObject)\b|href=/);
		expect(existsSync(join(root, "public/assets/logo.svg"))).toBe(false);
		// The header's size keeps the full mark's shape, a little taller than the old 28 px.
		const header = pages["index.html"].match(/<a class="brand" href="\/"><img src="\/assets\/c2o-mark.svg" alt="" width="(\d+)" height="(\d+)">/);
		expect(Number(header[1]) / Number(header[2])).toBeCloseTo(326.733 / 260, 1);
		expect(Number(header[2])).toBeGreaterThanOrEqual(32);
		// Link previews: 1200 x 630; home-screen icon: 180 x 180.
		const size = (png) => [png.readUInt32BE(16), png.readUInt32BE(20)];
		expect(size(asset("assets/og.png"))).toEqual([1200, 630]);
		expect(size(asset("assets/apple-touch-icon.png"))).toEqual([180, 180]);
		// favicon.ico: the full mark at 16, 32 and 64 px (brand/png/c2o-mark-*.png).
		const ico = asset("favicon.ico");
		expect(ico.readUInt16LE(2)).toBe(1);
		expect(ico.readUInt16LE(4)).toBe(3);
		const sizes = [0, 1, 2].map((i) => ico[6 + 16 * i] || 256);
		expect(sizes).toEqual([16, 32, 64]);
		for (let i = 0; i < 3; i++) {
			const at = ico.readUInt32LE(6 + 16 * i + 12);
			const length = ico.readUInt32LE(6 + 16 * i + 8);
			expect(ico.subarray(at, at + 8).toString("latin1")).toBe("\x89PNG\r\n\x1a\n");
			expect(at + length).toBeLessThanOrEqual(ico.length);
			expect(ico.readUInt32BE(at + 16)).toBe(sizes[i]);
		}
		// The full mark on the home page, at 96 px wide or more.
		const hero = pages["index.html"].match(/<img class="hero-mark" src="\/assets\/c2o-mark.svg" alt="([^"]+)" width="(\d+)"/);
		expect(hero[1]).toMatch(/C2O/);
		expect(Number(hero[2])).toBeGreaterThanOrEqual(96);
	});

	it("has a robots.txt that disallows nothing", () => {
		const robots = readFileSync(join(root, "public/robots.txt"), "utf8");
		expect(robots).not.toMatch(/disallow/i);
		expect(robots).toContain("Sitemap: https://getc2o.com/sitemap.xml");
	});
});

describe("rebuilding", () => {
	const scratch = () => mkdtempSync(join(tmpdir(), "c2o-build-"));

	it("removes pages that no longer have a source", () => {
		const target = scratch();
		writeFileSync(join(target, "old-page.html"), "stale");
		build({ out: target });
		expect(existsSync(join(target, "old-page.html"))).toBe(false);
		rmSync(target, { recursive: true, force: true });
	});

	it("links ./other.md to its page", () => {
		const [source, target] = [scratch(), scratch()];
		writeFileSync(join(source, "roadmap.md"), "# Roadmap\n\n## X\n");
		writeFileSync(join(source, "state.md"), "# State\n\n[r](./roadmap.md#x)\n");
		build({ out: target, docs: source });
		expect(readFileSync(join(target, "docs/state.html"), "utf8")).toContain('href="/docs/roadmap#x"');
		for (const dir of [source, target]) rmSync(dir, { recursive: true, force: true });
	});

	it("refuses two documents that would make the same page", () => {
		const [source, target] = [scratch(), scratch()];
		mkdirSync(source, { recursive: true });
		writeFileSync(join(source, "index.md"), "# One\n");
		writeFileSync(join(source, "TABLEOFCONTENTS.md"), "# Two\n");
		expect(() => build({ out: target, docs: source })).toThrow(/same page/);
		for (const dir of [source, target]) rmSync(dir, { recursive: true, force: true });
	});
});

describe("the look", () => {
	const css = readFileSync(join(root, "public/assets/style.css"), "utf8");
	const token = (name) => one(css, new RegExp(`--${name}:\\s*(#[0-9a-fA-F]{6})\\b`));
	const luminance = (hex) => {
		const [r, g, b] = [1, 3, 5].map((i) => {
			const c = parseInt(hex.slice(i, i + 2), 16) / 255;
			return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
		});
		return 0.2126 * r + 0.7152 * g + 0.0722 * b;
	};
	const contrast = (a, b) => {
		const [x, y] = [luminance(a), luminance(b)].sort((p, q) => q - p);
		return (x + 0.05) / (y + 0.05);
	};

	const rule = (re) => [...css.matchAll(re)].map((m) => m[0]);
	// The stylesheet with every block of one at-rule taken out (braces counted).
	const without = (start) => {
		let rest = css;
		for (;;) {
			const at = rest.indexOf(start);
			if (at < 0) return rest;
			let depth = 0;
			let end = rest.indexOf("{", at);
			do depth += rest[end] === "{" ? 1 : rest[end] === "}" ? -1 : 0;
			while (++end < rest.length && depth > 0);
			rest = rest.slice(0, at) + rest.slice(end);
		}
	};
	const hex = (channels) => `#${channels.map((c) => Math.round(c).toString(16).padStart(2, "0")).join("")}`;

	it("uses the Twinlight colours, the desktop's own tokens", () => {
		expect([
			token("black"), token("surface-1"), token("surface-2"), token("surface-3"),
			token("text"), token("steel"), token("muted"), token("blue"), token("light"),
		]).toEqual([
			"#000000", "#0B0D10", "#14171B", "#1C2026",
			"#F2F4F7", "#A8B9CC", "#7C8A99", "#00599C", "#418AD1",
		]);
		expect(css).toMatch(/body\s*{[^}]*background:\s*var\(--black\)/);
	});

	it("only colours text with pairs that reach 4.5:1", () => {
		for (const name of ["text", "steel", "muted", "light"])
			for (const surface of ["black", "surface-1"])
				expect(contrast(token(name), token(surface)), `${name} on ${surface}`).toBeGreaterThanOrEqual(4.5);
		for (const name of ["text", "steel"]) expect(contrast(token(name), token("surface-3"))).toBeGreaterThanOrEqual(4.5);
		for (const [fg, bg] of [["white", "blue"], ["white", "deep"], ["black", "steel"]])
			expect(contrast(token(fg), token(bg)), `${fg} on ${bg}`).toBeGreaterThanOrEqual(4.5);
		const used = [...css.matchAll(/(?<![-\w])color:\s*([^;}]+)/g)].map((m) => m[1].trim());
		for (const value of used) expect(value).toMatch(/^(var\(--(text|steel|muted|light|white|black)\)|inherit)$/);
	});

	// The desktop's rule for its glass, kept here too: text on it stays readable
	// over anything, so the worst case (white behind) is checked.
	it("keeps each glass tint strong enough for its text over a white backdrop", () => {
		// Thin glass (the bars) carries only the main text colour; standard glass
		// also carries the secondary one.
		for (const [name, texts] of [["glass-thin", ["text"]], ["glass", ["text", "steel"]]]) {
			const glass = css.match(new RegExp(`--${name}:\\s*rgb\\((\\d+) (\\d+) (\\d+) / (0\\.\\d+)\\)`));
			expect(glass, name).not.toBeNull();
			const alpha = Number(glass[4]);
			const worst = hex([1, 2, 3].map((i) => Number(glass[i]) * alpha + 255 * (1 - alpha)));
			for (const text of texts) expect(contrast(token(text), worst), `${text} on ${name}`).toBeGreaterThanOrEqual(4.5);
		}
	});

	it("draws glass with the shared tint, and stays solid where glass is unwanted", () => {
		const blurred = rule(/[^{}]*{[^{}]*(?<!-webkit-)backdrop-filter:[^{}]*}/g).filter((r) => !/backdrop-filter:\s*none/.test(r));
		expect(blurred.length).toBeGreaterThan(0);
		for (const block of blurred) {
			expect(block, block).toMatch(/-webkit-backdrop-filter:/);
			expect(block, block).toMatch(/background(-color)?:\s*var\(--glass(-thin)?\)/);
		}
		// Each fallback turns the glass tint solid, so nothing shows through.
		for (const query of ["(prefers-reduced-transparency: reduce)", "(prefers-contrast: more)"]) {
			const block = css.slice(css.indexOf(`@media ${query}`));
			expect(css, query).toContain(`@media ${query}`);
			expect(block, query).toMatch(/--glass:\s*var\(--surface-\d\)/);
			expect(block, query).toMatch(/--glass-thin:\s*var\(--surface-\d\)/);
		}
		expect(css).toMatch(/@supports not \(\(backdrop-filter:[^{]+{[^}]*--glass:\s*var\(--surface-\d\)/);
		expect(css).toContain("@media (forced-colors: active)");
	});

	it("moves things only for people who haven't asked for less motion", () => {
		const still = without("@media (prefers-reduced-motion: no-preference)").replace(/@keyframes[^{]+{(?:[^{}]*{[^{}]*})*[^{}]*}/g, "");
		expect(still).not.toMatch(/(?<![-\w])(animation|transition)(-[a-z]+)?:/);
	});

	it("keeps flat fills, system fonts and only its own files", () => {
		expect(css).not.toMatch(/gradient|@import|@font-face|text-shadow/i);
		for (const [, url] of css.matchAll(/url\(\s*["']?([^"')]+)/g))
			expect(url.startsWith("/assets/") || url.startsWith("#"), url).toBe(true);
		for (const [, path] of css.matchAll(/url\(\s*["']?(\/assets\/[^"')]+)/g))
			expect(existsSync(join(root, "public", path)), path).toBe(true);
	});

	// The desktop's design is described in its own terms only (STATUS.md rule 9).
	it("keeps every focused element clear of the phone bar", () => {
		expect(css).toMatch(/@media \(max-width: 43\.99rem\) {[^@]*scroll-padding-bottom:/);
	});

	it("keeps links readable on top of the wallpaper's shapes", () => {
		const svg = readFileSync(join(root, "public/assets/wallpaper.svg"), "utf8");
		const fills = [...svg.matchAll(/fill="(#[0-9a-fA-F]{6})"/g)].map((m) => m[1]);
		expect(fills.length).toBeGreaterThan(0);
		for (const fill of fills) expect(contrast(token("light"), fill), fill).toBeGreaterThanOrEqual(4.5);
	});

	it("keeps the key hint on the bar in the main text colour", () => {
		expect(css).toMatch(/\.search-button kbd\s*{[^}]*color:\s*var\(--text\)/);
	});

	it("compares its design to nobody else's", () => {
		const text = [...Object.values(pages).filter((_, i) => !Object.keys(pages)[i].startsWith("docs/")), css,
			readFileSync(join(root, "public/assets/site.js"), "utf8"),
			readFileSync(join(root, "../research/website-glass/EXTERNAL.md"), "utf8")].join("\n");
		expect(text).not.toMatch(/liquid\s*glass|macos[- ](like|style)|like macos|apple[- ](like|style)|inspired by|apple\.com/i);
	});

	it("lets pages run and fetch only from their own origin", () => {
		const source = readFileSync(join(root, "src/http.ts"), "utf8");
		const csp = one(source, /"content-security-policy":\s*"([^"]+)"/);
		expect(csp).toContain("default-src 'none'");
		expect(csp).toContain("script-src 'self';");
		expect(csp).toContain("connect-src 'self';");
		expect(csp).not.toMatch(/unsafe|\*|https?:/);
	});

	it("sends the same security headers for assets as the Worker does", () => {
		const headers = readFileSync(join(root, "public/_headers"), "utf8");
		const source = readFileSync(join(root, "src/http.ts"), "utf8");
		for (const name of ["content-security-policy", "x-content-type-options", "referrer-policy"]) {
			const value = one(source, new RegExp(`"${name}":\\s*"([^"]+)"`));
			expect(headers.toLowerCase()).toContain(`${name}: ${value.toLowerCase()}`);
		}
	});
});
