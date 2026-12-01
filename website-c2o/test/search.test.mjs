// The browser search over search.json: public/assets/search.mjs.
import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import { prepare, search, snippet } from "../public/assets/search.mjs";

const index = prepare([
	{ t: "State", h: "Tech debt", u: "/docs/state#tech-debt", x: "PL011 baud rate isn't set. One global run queue." },
	{ t: "Threads, scheduler and SMP", h: "", u: "/docs/modules/smp", x: "Kernel threads and a round robin scheduler." },
	{ t: "Boot", h: "Files", u: "/docs/modules/boot#files", x: "start.S drops from EL2 to EL1 and calls kmain." },
	{ t: "Roadmap", h: "Scheduler notes", u: "/roadmap#notes", x: "Later work." },
]);
const urls = (query) => search(index, query).map((r) => r.entry.u);

describe("search", () => {
	it("finds nothing for an empty or blank query", () => {
		expect(search(index, "")).toEqual([]);
		expect(search(index, "  \t")).toEqual([]);
	});

	it("matches word prefixes, ignoring case and punctuation", () => {
		expect(urls("SCHED")).toContain("/docs/modules/smp");
		expect(urls("pl011!")).toEqual(["/docs/state#tech-debt"]);
		expect(urls("el2")).toEqual(["/docs/modules/boot#files"]);
	});

	it("needs every word to match", () => {
		expect(urls("round robin")).toEqual(["/docs/modules/smp"]);
		expect(urls("round boot")).toEqual([]);
	});

	it("ranks a title match above a heading match above a text match", () => {
		expect(urls("scheduler")).toEqual(["/docs/modules/smp", "/roadmap#notes"]);
		const both = prepare([
			{ t: "A", h: "", u: "/a", x: "kernel" },
			{ t: "B", h: "Kernel", u: "/b", x: "" },
			{ t: "Kernel", h: "", u: "/c", x: "" },
		]);
		expect(search(both, "kernel").map((r) => r.entry.u)).toEqual(["/c", "/b", "/a"]);
	});

	it("ranks text that mentions a word more often higher", () => {
		const texts = prepare([
			{ t: "A", h: "", u: "/a", x: "ttbr1 once" },
			{ t: "B", h: "", u: "/b", x: "ttbr1 and ttbr1 and ttbr1" },
		]);
		expect(search(texts, "ttbr1").map((r) => r.entry.u)).toEqual(["/b", "/a"]);
	});

	it("caps the number of results", () => {
		const many = prepare(Array.from({ length: 50 }, (_, i) => ({ t: `Page ${i}`, h: "", u: `/p${i}`, x: "same words" })));
		expect(search(many, "same", 8)).toHaveLength(8);
	});
});

describe("snippet", () => {
	it("cuts the text around the first match and marks it", () => {
		const text = `${"word ".repeat(60)}needle ${"tail ".repeat(60)}`;
		const { before, match, after } = snippet(text, ["needle"], 100);
		expect(match).toBe("needle");
		expect(before.length + match.length + after.length).toBeLessThanOrEqual(104);
		expect(before.startsWith("…")).toBe(true);
		expect(after.endsWith("…")).toBe(true);
	});

	it("starts at the beginning when nothing in the text matches", () => {
		expect(snippet("short text", ["zzz"], 100)).toEqual({ before: "short text", match: "", after: "" });
	});
});

describe("site.js", () => {
	// Index text is shown in the dialog; it is only safe as text.
	it("never writes HTML from strings", () => {
		const source = readFileSync(new URL("../public/assets/site.js", import.meta.url), "utf8");
		expect(source).not.toMatch(/innerHTML|outerHTML|insertAdjacentHTML|document\.write|setHTML/);
	});
});
