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

	it("uses the agreed colours", () => {
		expect([token("black"), token("text"), token("steel"), token("blue"), token("deep"), token("light")]).toEqual([
			"#000000", "#E8EDF2", "#A8B9CC", "#00599C", "#004482", "#659AD2",
		]);
		expect(css).toMatch(/body\s*{[^}]*background:\s*var\(--black\)/);
	});

	it("only colours text with pairs that reach 4.5:1", () => {
		for (const name of ["text", "steel", "light"]) expect(contrast(token(name), token("black"))).toBeGreaterThanOrEqual(4.5);
		// Text on the flat colour blocks.
		for (const [fg, bg] of [["white", "blue"], ["white", "deep"], ["black", "steel"], ["black", "light"]])
			expect(contrast(token(fg), token(bg)), `${fg} on ${bg}`).toBeGreaterThanOrEqual(4.5);
		// Every `color:` declaration uses one of the readable tokens.
		const used = [...css.matchAll(/(?<![-\w])color:\s*([^;}]+)/g)].map((m) => m[1].trim());
		for (const value of used) expect(value).toMatch(/^(var\(--(text|steel|light|white|black)\)|inherit)$/);
	});

	it("stays flat and square, with system fonts", () => {
		expect(css).not.toMatch(/gradient|blur|box-shadow|text-shadow|backdrop-filter|filter:|@import|@font-face|url\(/i);
		expect(css).not.toMatch(/border-radius/);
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
