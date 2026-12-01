import { describe, expect, it } from "vitest";
import { toHtml } from "../scripts/markdown.mjs";

const html = (md, link) => toHtml(md, link).replace(/\n+/g, "");

describe("toHtml", () => {
	it("makes headings with ids, unique when repeated", () => {
		expect(html("# C2O docs\n## K1: Boot!\n## K1: Boot!")).toBe(
			'<h1 id="c2o-docs">C2O docs</h1><h2 id="k1-boot">K1: Boot!</h2><h2 id="k1-boot-2">K1: Boot!</h2>',
		);
	});

	it("joins wrapped lines into one paragraph", () => {
		expect(html("one\ntwo\n\nthree")).toBe("<p>one two</p><p>three</p>");
	});

	it("escapes HTML everywhere", () => {
		const out = html('a <script> & "q"\n\n`<b>`\n\n```\n<i>\n```');
		expect(out).not.toMatch(/<script|<b>|<i>/);
		expect(out).toContain("&lt;script&gt; &amp; &quot;q&quot;");
		expect(out).toContain("<code>&lt;b&gt;</code>");
		expect(out).toContain("<pre><code>&lt;i&gt;</code></pre>");
	});

	it("does bold and italic, and leaves code and underscores alone", () => {
		expect(html("**big** and *small* but `a ** b *c*` and fdt_find_x 2*3")).toBe(
			"<p><strong>big</strong> and <em>small</em> but <code>a ** b *c*</code> and fdt_find_x 2*3</p>",
		);
	});

	it("handles bold that wraps over two lines and holds code", () => {
		expect(html("- **a `b`\n  c** d")).toBe("<ul><li><strong>a <code>b</code> c</strong> d</li></ul>");
	});

	it("nests lists and keeps wrapped item text", () => {
		expect(html("- one\n  more\n  - in\n    deep\n- two")).toBe(
			"<ul><li>one more<ul><li>in deep</li></ul></li><li>two</li></ul>",
		);
	});

	it("keeps ordered lists, their start number and nested bullets", () => {
		expect(html("3. c\n4. d\n   - e\n\nafter")).toBe(
			'<ol start="3"><li>c</li><li>d<ul><li>e</li></ul></li></ol><p>after</p>',
		);
	});

	it("keeps one list across a blank line between items", () => {
		expect(html("1. a\n\n2. b")).toBe("<ol><li>a</li><li>b</li></ol>");
	});

	it("makes tables", () => {
		expect(html("| a | b |\n|---|---|\n| `x` | y \\| z |")).toBe(
			'<div class="table-scroll"><table><thead><tr><th>a</th><th>b</th></tr></thead><tbody><tr><td><code>x</code></td><td>y | z</td></tr></tbody></table></div>',
		);
	});

	it("rewrites links through the callback", () => {
		const out = html("[a *b*](x.md#y) and [`c.md`](c.md)", (href) => `/docs/${href}`);
		expect(out).toBe('<p><a href="/docs/x.md#y">a <em>b</em></a> and <a href="/docs/c.md"><code>c.md</code></a></p>');
	});

	it("links bare web addresses without trailing punctuation", () => {
		expect(html("see https://example.com/a_b. Done")).toBe(
			'<p>see <a href="https://example.com/a_b">https://example.com/a_b</a>. Done</p>',
		);
	});

	it.each(["javascript:alert(1)", "data:text/html,x", " JavaScript:x", "vbscript:x"])(
		"drops the unsafe link %s",
		(href) => {
			const out = html(`[a](${href})`);
			expect(out).not.toContain("href");
			expect(out).toContain("a");
		},
	);

	it("ends a bare address before quotes and asterisks", () => {
		const link = '<a href="https://getc2o.com">https://getc2o.com</a>';
		expect(html("**https://getc2o.com**")).toBe(`<p><strong>${link}</strong></p>`);
		expect(html('see "https://getc2o.com" now')).toBe(`<p>see &quot;${link}&quot; now</p>`);
		expect(html("'https://getc2o.com'")).toBe(`<p>&#39;${link}&#39;</p>`);
	});

	it("only drops closing hashes that follow a space", () => {
		expect(html("## C and C#")).toBe('<h2 id="c-and-c">C and C#</h2>');
		expect(html("## Title ##  ")).toBe('<h2 id="title">Title</h2>');
	});

	it("reads a long run of spaces in a heading quickly", () => {
		const start = performance.now();
		toHtml(`# a${" ".repeat(20000)}b`);
		expect(performance.now() - start).toBeLessThan(1000);
	});

	it("does not start a list from a wrapped line that begins with a number", () => {
		expect(html("The year was\n2026. It was good.")).toBe("<p>The year was 2026. It was good.</p>");
		expect(html("- is phase\n  9. Then more")).toBe("<ul><li>is phase 9. Then more</li></ul>");
		expect(html("text\n1. one")).toBe("<p>text</p><ol><li>one</li></ol>");
	});

	it("handles tilde and long fences", () => {
		expect(html("~~~\n*a*\n~~~")).toBe("<pre><code>*a*</code></pre>");
		expect(toHtml("````\n```\nx\n```\n````")).toBe("<pre><code>```\nx\n```</code></pre>");
	});

	it("honours backslash escapes outside code", () => {
		expect(html("\\*not\\* and `a\\*b`")).toBe("<p>*not* and <code>a\\*b</code></p>");
	});

	it("does not let a URL break out of its attribute", () => {
		expect(html('[a](x"onclick="y)')).not.toContain('" onclick="');
		expect(html('[a](x"onclick="y)')).not.toContain('"onclick="');
	});
});
