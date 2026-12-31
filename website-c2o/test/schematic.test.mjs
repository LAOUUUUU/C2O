// The roadmap schematic: its data, both layouts and the SVG built from them.
import { mkdtempSync, readFileSync, readdirSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { describe, expect, it } from "vitest";
import { build } from "../scripts/build.mjs";
import { EDGES, NODES, layoutNarrow, layoutWide, renderSchematic } from "../scripts/schematic.mjs";

const docs = fileURLToPath(new URL("../../docs", import.meta.url));
const ids = NODES.map((n) => n.id);

describe("the data", () => {
	it("has unique nodes with a known status", () => {
		expect(new Set(ids).size).toBe(ids.length);
		for (const n of NODES) expect(["done", "now", "planned"], n.id).toContain(n.status);
	});

	it("only links nodes that exist, once each", () => {
		for (const [from, to] of EDGES) {
			expect([...ids, "bus"], `${from} -> ${to}`).toContain(from);
			expect([...ids, "bus"], `${from} -> ${to}`).toContain(to);
		}
		expect(new Set(EDGES.map(String)).size).toBe(EDGES.length);
	});

	it("leaves nothing unconnected", () => {
		for (const id of ids) expect(EDGES.some((e) => e.includes(id)), id).toBe(true);
	});

	it("shows every phase of docs/roadmap.md", () => {
		const phases = [...readFileSync(join(docs, "roadmap.md"), "utf8").matchAll(/^### (\d+)\./gm)].map((m) => Number(m[1]));
		const shown = new Set(NODES.map((n) => n.phase).filter((p) => p !== undefined));
		expect([...shown].sort((a, b) => a - b)).toEqual(phases);
	});

	it("links only to docs pages that have a source", () => {
		// A page's address is its file's name in small letters (CLEANROOM.md). Compared
		// as text: a Mac's disk finds cleanroom.md too, GitHub's Linux doesn't.
		const pages = readdirSync(docs, { recursive: true }).filter((f) => f.endsWith(".md")).map((f) => `/docs/${f.slice(0, -3).toLowerCase()}`);
		for (const n of NODES.filter((n) => n.href && n.href !== "/roadmap" && n.href !== "/hub")) expect(pages, n.href).toContain(n.href);
	});
});

describe.each([
	["wide", layoutWide],
	["narrow", layoutNarrow],
])("the %s layout", (_name, layout) => {
	const { width, height, boxes } = layout();

	it("places every node inside the drawing, with none overlapping", () => {
		expect(Object.keys(boxes).sort()).toEqual([...ids].sort());
		const all = Object.entries(boxes);
		for (const [id, b] of all) {
			expect(b.x >= 0 && b.y >= 0 && b.x + b.w <= width && b.y + b.h <= height, id).toBe(true);
		}
		for (let i = 0; i < all.length; i++)
			for (let j = i + 1; j < all.length; j++) {
				const [[a, p], [b, q]] = [all[i], all[j]];
				const apart = p.x + p.w <= q.x || q.x + q.w <= p.x || p.y + p.h <= q.y || q.y + q.h <= p.y;
				expect(apart, `${a} on ${b}`).toBe(true);
			}
	});

	it("makes every label fit its box", () => {
		for (const n of NODES) {
			const b = boxes[n.id];
			// System sans runs about 0.56 of the size per character.
			expect(n.name.length * 14 * 0.56, `${n.id}: ${n.name}`).toBeLessThanOrEqual(b.w - 8);
			if (n.sub && b.h >= 40) expect(n.sub.length * 11 * 0.56, `${n.id}: ${n.sub}`).toBeLessThanOrEqual(b.w - 8);
		}
	});
});

describe("the drawing", () => {
	const html = renderSchematic();

	it("draws both layouts, each with every node", () => {
		expect(html.match(/<svg /g)).toHaveLength(2);
		for (const id of ids) expect(html.match(new RegExp(`data-node="${id}"`, "g")), id).toHaveLength(2);
	});

	it("needs no inline styles or scripts, and repeats no id", () => {
		expect(html).not.toMatch(/<(script|style)\b| (style|on[a-z]+|id)="/);
	});

	it("says what it is to a screen reader and can be paused", () => {
		expect(html).toMatch(/<svg [^>]*aria-label="[^"]+"/);
		expect(html).toContain('class="s-pause"');
	});

	it("moves a signal only along links into work in progress", () => {
		const now = new Set(NODES.filter((n) => n.status === "now").map((n) => n.id));
		const flows = [...html.matchAll(/class="s-flow"[^>]*data-to="([^"]+)"/g)].map((m) => m[1]);
		expect(flows.length).toBeGreaterThan(0);
		for (const to of flows) expect(now.has(to), to).toBe(true);
	});
});

describe("on the roadmap page", () => {
	it("is built into the page in place of its marker", () => {
		const out = mkdtempSync(join(tmpdir(), "c2o-map-"));
		build({ out });
		const page = readFileSync(join(out, "roadmap.html"), "utf8");
		expect(page).toContain('class="s-map s-wide"');
		expect(page).not.toContain("<!-- schematic -->");
		rmSync(out, { recursive: true, force: true });
	});
});
