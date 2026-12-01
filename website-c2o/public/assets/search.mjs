// Search over /search.json, the index scripts/build.mjs writes: one entry per
// page section, { t: page title, h: section heading, u: URL, x: text }.
// Every query word must match the start of a word somewhere in an entry; a
// match in the title counts most, then the heading, then the text.
// Loaded by site.js the first time search opens. No dependencies.

const WORD = /[^\p{L}\p{N}_]+/u;
const words = (text) => text.toLowerCase().split(WORD).filter(Boolean);

/** Splits each entry into words once, so each keystroke only compares. */
export function prepare(entries) {
	return entries.map((entry) => ({ entry, title: words(entry.t), head: words(entry.h), text: words(entry.x) }));
}

const WEIGHT = { title: 10, head: 5, text: 1 };

function score(item, terms) {
	let total = 0;
	for (const term of terms) {
		let best = 0;
		for (const field of ["title", "head", "text"]) {
			const hits = item[field].filter((w) => w.startsWith(term));
			if (hits.length > 0) {
				// An exact word beats a prefix; in the text, more mentions rank higher (capped).
				best = WEIGHT[field] + (hits.includes(term) ? 0.5 : 0) + (field === "text" ? Math.min(hits.length - 1, 4) * 0.1 : 0);
				break;
			}
		}
		if (best === 0) return 0;
		total += best;
	}
	return total;
}

/** The best entries for `query`, highest score first, at most `limit`. */
export function search(items, query, limit = 10) {
	const terms = words(query);
	if (terms.length === 0) return [];
	return items
		.map((item, order) => ({ entry: item.entry, terms, score: score(item, terms), order }))
		.filter((r) => r.score > 0)
		.sort((a, b) => b.score - a.score || a.order - b.order)
		.slice(0, limit);
}

/**
 * About `max` characters of `text` around the first word that starts with one
 * of `terms`, as three plain strings so the caller can put the match in a
 * <mark> without touching innerHTML.
 */
export function snippet(text, terms, max = 140) {
	const escaped = terms.map((t) => t.replace(/[.*+?^${}()|[\]\\]/g, "\\$&"));
	const found = escaped.length ? new RegExp(`(?<![\\p{L}\\p{N}_])(?:${escaped.join("|")})[\\p{L}\\p{N}_]*`, "iu").exec(text) : null;
	if (!found) return { before: text.length > max ? `${text.slice(0, max).trimEnd()}…` : text, match: "", after: "" };
	const at = found.index;
	const end = at + found[0].length;
	let from = Math.max(0, at - Math.floor((max - found[0].length) / 2));
	if (from > 0) {
		const space = text.indexOf(" ", from);
		from = space >= 0 && space < at ? space + 1 : from;
	}
	const to = Math.min(text.length, from + max);
	return {
		before: `${from > 0 ? "…" : ""}${text.slice(from, at)}`,
		match: found[0],
		after: `${text.slice(end, to)}${to < text.length ? "…" : ""}`,
	};
}
