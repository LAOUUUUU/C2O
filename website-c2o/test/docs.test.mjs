// The docs pages: every Markdown file under docs/ becomes a page with the
// sidebar, an on-page contents list, heading anchors, previous/next links, and
// an entry in the search index.
import { mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { afterAll, describe, expect, it } from "vitest";
import { build } from "../scripts/build.mjs";

const root = fileURLToPath(new URL("..", import.meta.url));
const docs = join(root, "../docs");
const out = mkdtempSync(join(tmpdir(), "c2o-docs-"));
build({ out });
afterAll(() => rmSync(out, { recursive: true, force: true }));

const read = (path) => readFileSync(join(out, path), "utf8");
const between = (html, start, end) => {
	const at = html.indexOf(start);
	return at < 0 ? "" : html.slice(at, html.indexOf(end, at) + end.length);
};
const sidebarOf = (html) => between(html, '<nav class="doc-nav"', "</nav>");
const tocOf = (html) => between(html, '<nav class="toc"', "</nav>");
const articleOf = (html) => between(html, '<article class="prose"', "</article>");
const hrefs = (html) => [...html.matchAll(/href="([^"]*)"/g)].map((m) => m[1]);

// The Markdown files that get a page: every .md except the top-level README.md
// and TABLEOFCONTENTS.md, which the generated /docs/ index replaces.
const sources = readdirSync(docs, { withFileTypes: true }).flatMap((e) =>
	e.isDirectory()
		? readdirSync(join(docs, e.name)).filter((f) => f.endsWith(".md")).map((f) => `${e.name}/${f}`)
		: e.name.endsWith(".md") && !["README.md", "TABLEOFCONTENTS.md"].includes(e.name) ? [e.name] : [],
);
const outputOf = (file) =>
	`docs/${file.replace(/(^|\/)README\.md$/, "$1index.md").replace(/\.md$/, "").toLowerCase()}.html`;
const routeOf = (output) => `/${output.replace(/(index)?\.html$/, "")}`;
const docPages = ["docs/index.html", ...sources.map(outputOf)];

describe("docs pages", () => {
	it("has a page for every document, including modules/ and decisions/", () => {
		expect(sources.some((f) => f.startsWith("modules/"))).toBe(true);
		expect(sources.some((f) => f.startsWith("decisions/"))).toBe(true);
		for (const page of docPages) expect(() => read(page), page).not.toThrow();
		expect(read("docs/modules/boot.html")).toContain("<h1");
		expect(read("docs/modules/index.html")).toMatch(/<h1[^>]*>Kernel modules</);
	});

	it("lists every docs page in the sidebar, in groups, with the current page marked", () => {
		const routes = docPages.map((p) => routeOf(p));
		for (const page of docPages) {
			const nav = sidebarOf(read(page));
			expect(hrefs(nav).sort(), page).toEqual([...routes].sort());
			expect(nav.match(/aria-current="page"/g), page).toHaveLength(1);
			expect(nav).toContain(`href="${routeOf(page)}" aria-current="page"`);
		}
		const nav = sidebarOf(read("docs/index.html"));
		for (const group of ["Project", "Kernel modules", "Decisions"]) expect(nav).toContain(`>${group}<`);
	});

	it("orders kernel modules by milestone and decisions by number", () => {
		const nav = sidebarOf(read("docs/index.html"));
		const order = (names) => names.map((n) => nav.indexOf(`href="${n}"`));
		const modules = order(["/docs/modules/boot", "/docs/modules/interrupts", "/docs/modules/memory", "/docs/modules/smp", "/docs/modules/processes"]);
		expect(modules.every((at) => at > 0)).toBe(true);
		expect([...modules].sort((a, b) => a - b)).toEqual(modules);
		const decisions = [...nav.matchAll(/href="\/docs\/decisions\/(\d{3})/g)].map((m) => m[1]);
		expect(decisions.length).toBeGreaterThan(0);
		expect([...decisions].sort()).toEqual(decisions);
	});

	it("gives each page an on-page contents list of its h2 and h3 headings", () => {
		const html = read("docs/state.html");
		const toc = tocOf(html);
		const ids = [...articleOf(html).matchAll(/<h[23] id="([^"]+)"/g)].map((m) => m[1]);
		expect(ids.length).toBeGreaterThan(2);
		expect(hrefs(toc)).toEqual(ids.map((id) => `#${id}`));
		expect(toc).toContain('aria-label="On this page"');
	});

	it("makes every heading below the title a link to itself", () => {
		for (const page of docPages) {
			const article = articleOf(read(page));
			for (const [, level, id, inner] of article.matchAll(/<h([2-4]) id="([^"]+)">(.*?)<\/h\1>/g))
				expect(inner, `${page} h${level}#${id}`).toMatch(new RegExp(`^<a class="anchor" href="#${id}">`));
		}
	});

	it("links each page to the previous and next page in sidebar order", () => {
		const order = hrefs(sidebarOf(read("docs/index.html")));
		const byRoute = new Map(docPages.map((p) => [routeOf(p), p]));
		order.forEach((route, i) => {
			const pager = between(read(byRoute.get(route)), '<nav class="pager"', "</nav>");
			const prev = pager.match(/<a class="prev" href="([^"]+)"/)?.[1];
			const next = pager.match(/<a class="next" href="([^"]+)"/)?.[1];
			expect(prev, route).toBe(order[i - 1]);
			expect(next, route).toBe(order[i + 1]);
		});
	});

	it("shows a breadcrumb trail of links to the ancestors", () => {
		const crumbs = between(read("docs/modules/boot.html"), '<nav class="crumbs"', "</nav>");
		expect(hrefs(crumbs)).toEqual(["/docs/", "/docs/modules/"]);
	});

	it("rewrites links between folders to the pages, and the rest to GitHub", () => {
		const html = articleOf(read("docs/modules/processes.html"));
		expect(html).toContain('href="/docs/decisions/004-processes-personalities-binfmt"');
		const index = read("docs/index.html");
		expect(index).toContain('href="/docs/state"');
		expect(index).toContain('href="/docs/modules/boot"');
	});

	it("never repeats an id in a page, even for headings named like the layout's parts", () => {
		for (const page of docPages) {
			const ids = [...read(page).matchAll(/ id="([^"]+)"/g)].map((m) => m[1]);
			expect(ids.length - new Set(ids).size, page).toBe(0);
		}
	});

	it("describes each page from the folder guides", () => {
		const description = (page) => read(page).match(/<meta name="description" content="([^"]+)">/)[1];
		expect(description("docs/modules/boot.html")).toMatch(/boot path/i);
		expect(description("docs/state.html")).toMatch(/status/i);
	});
});

describe("search index", () => {
	const index = JSON.parse(read("search.json"));
	const pages = new Map(
		readdirSync(out, { recursive: true })
			.filter((f) => f.endsWith(".html") && f !== "404.html")
			.map((f) => [routeOf(f), read(f)]),
	);

	it("has sections of every page, docs and site pages alike", () => {
		const covered = new Set(index.map((e) => e.u.split("#")[0]));
		for (const route of pages.keys()) expect(covered, route).toContain(route);
	});

	it("points every entry at a page and an anchor that exist", () => {
		for (const entry of index) {
			const [route, anchor] = entry.u.split("#");
			expect(pages.has(route), entry.u).toBe(true);
			if (anchor) expect(pages.get(route), entry.u).toContain(`id="${anchor}"`);
			expect(entry.t.length, entry.u).toBeGreaterThan(0);
		}
	});

	it("holds plain text, not HTML", () => {
		for (const entry of index) for (const field of [entry.t, entry.h, entry.x]) expect(field).not.toMatch(/<\/?(a|code|p|li|ul|ol|h[1-6]|table|tr|td|th|strong|em|pre|div|span|nav)\b[^>]*>|&([a-z]+|#\d+|#x[0-9a-f]+);/i);
		// Separate elements stay separate words, so "boot" finds the K1 row.
		const home = index.find((e) => e.u === "/#kernel-milestones");
		expect(home.x).toMatch(/\bK1 Boot\b/);
		const state = index.find((e) => e.u === "/docs/state#tech-debt");
		expect(state?.h).toBe("Tech debt");
		// The section's text is there, as plain words (no Markdown left over).
		expect(state?.x.length).toBeGreaterThan(0);
		expect(state?.x).not.toMatch(/\*\*|`/);
	});

	// Each section is clipped to 5,000 characters, so the index grows with the
	// number of sections, not their length. 1 MB uncompressed (far less
	// gzipped) still loads fast; past that, split the index per section.
	it("stays small", () => {
		expect(readFileSync(join(out, "search.json")).length).toBeLessThan(1_000_000);
	});
});

describe("building docs from a folder", () => {
	const scratch = () => mkdtempSync(join(tmpdir(), "c2o-docs-src-"));

	it("resolves relative links from inside a subfolder, with anchors", () => {
		const [source, target] = [scratch(), scratch()];
		mkdirSync(join(source, "modules"));
		mkdirSync(join(source, "decisions"));
		writeFileSync(join(source, "state.md"), "# State\n\n## Done\n");
		writeFileSync(join(source, "modules/boot.md"), "# Boot (K1)\n\n[why](../decisions/001-x.md#reason), [all](../decisions/), [s](../state.md), [code](../../kernel/core/main.c)\n");
		writeFileSync(join(source, "decisions/001-x.md"), "# 001: X\n\n## Reason\n");
		build({ out: target, docs: source });
		const html = readFileSync(join(target, "docs/modules/boot.html"), "utf8");
		expect(html).toContain('href="/docs/decisions/001-x#reason"');
		expect(html).toContain('href="/docs/decisions/"');
		expect(html).toContain('href="/docs/state"');
		expect(html).toContain('href="https://github.com/LAOUUUUU/C2O/blob/main/kernel/core/main.c"');
		for (const dir of [source, target]) rmSync(dir, { recursive: true, force: true });
	});

	it("escapes whatever the Markdown and its file names hold", () => {
		const [source, target] = [scratch(), scratch()];
		mkdirSync(join(source, "modules"));
		writeFileSync(join(source, "README.md"), '| File | What |\n|---|---|\n| [state.md](state.md) | <script>alert(1)</script> "q" & co |\n');
		writeFileSync(join(source, "state.md"), '# St<b>ate "x"\n\n## Search\n\n## Main <img src=x onerror=alert(1)>\n\n[j](javascript:alert(1))\n');
		writeFileSync(join(source, "modules/a.md"), "# A <i>b</i> (K1)\n");
		build({ out: target, docs: source });
		for (const page of ["docs/index.html", "docs/state.html", "docs/modules/a.html"]) {
			const html = readFileSync(join(target, page), "utf8");
			// The layout's own script and logo aside, nothing from the Markdown is a tag.
			const own = html.replace('<script src="/assets/site.js"></script>', "").replace(/<img src="\/assets\/c2o-mark\.svg"[^>]*>/, "");
			expect(own, page).not.toMatch(/<(script|img|b|i)[ >]|javascript:/);
			expect(own, page).toMatch(/&lt;(script|b|i)&gt;/);
			const ids = [...html.matchAll(/ id="([^"]+)"/g)].map((m) => m[1]);
			expect(ids.length - new Set(ids).size, page).toBe(0);
		}
		const search = readFileSync(join(target, "search.json"), "utf8");
		expect(() => JSON.parse(search)).not.toThrow();
		for (const dir of [source, target]) rmSync(dir, { recursive: true, force: true });
	});

	it("refuses file names that would make a bad URL, and skips hidden folders", () => {
		const [source, target] = [scratch(), scratch()];
		mkdirSync(join(source, ".obsidian"));
		writeFileSync(join(source, ".obsidian/x.md"), "# Hidden\n");
		writeFileSync(join(source, "state.md"), "# State\n");
		build({ out: target, docs: source });
		expect(readFileSync(join(target, "docs/index.html"), "utf8")).not.toContain("Hidden");
		writeFileSync(join(source, 'we"ird.md'), "# W\n");
		expect(() => build({ out: target, docs: source })).toThrow(/file name/);
		for (const dir of [source, target]) rmSync(dir, { recursive: true, force: true });
	});

	it("sends links to the contents file or a folder guide to the index pages", () => {
		const [source, target] = [scratch(), scratch()];
		mkdirSync(join(source, "modules"));
		writeFileSync(join(source, "TABLEOFCONTENTS.md"), "# Docs\n");
		writeFileSync(join(source, "modules/README.md"), "# docs/modules/\n\nAll modules.\n");
		writeFileSync(join(source, "state.md"), "# State\n\n[c](TABLEOFCONTENTS.md), [m](modules/README.md), [r](README.md)\n");
		build({ out: target, docs: source });
		const html = readFileSync(join(target, "docs/state.html"), "utf8");
		expect(html).toContain('<a href="/docs/">c</a>');
		expect(html).toContain('<a href="/docs/modules/">m</a>');
		expect(html).toContain('<a href="/docs/">r</a>');
		for (const dir of [source, target]) rmSync(dir, { recursive: true, force: true });
	});

	it("keeps numbered files in number order even when a title names a milestone", () => {
		const [source, target] = [scratch(), scratch()];
		mkdirSync(join(source, "decisions"));
		writeFileSync(join(source, "decisions/001-a.md"), "# 001: A\n");
		writeFileSync(join(source, "decisions/002-b.md"), "# 002: B (K8 part b)\n");
		build({ out: target, docs: source });
		const html = readFileSync(join(target, "docs/decisions/index.html"), "utf8");
		expect(html.indexOf('href="/docs/decisions/001-a"')).toBeLessThan(html.indexOf('href="/docs/decisions/002-b"'));
		for (const dir of [source, target]) rmSync(dir, { recursive: true, force: true });
	});

	it("makes a folder index page even without a README", () => {
		const [source, target] = [scratch(), scratch()];
		mkdirSync(join(source, "modules"));
		writeFileSync(join(source, "modules/boot.md"), "# Boot (K1)\n");
		build({ out: target, docs: source });
		expect(readFileSync(join(target, "docs/modules/index.html"), "utf8")).toContain('href="/docs/modules/boot"');
		for (const dir of [source, target]) rmSync(dir, { recursive: true, force: true });
	});
});
