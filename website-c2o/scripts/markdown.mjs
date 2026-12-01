// A small Markdown to HTML converter for the files in docs/: headings,
// paragraphs, nested lists, tables, fenced code, quotes, rules, and inline
// code, bold, italic and links. Raw HTML is always escaped. Build time only.

const ENTITIES = { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" };
export const escapeHtml = (text) => text.replace(/[&<>"']/g, (c) => ENTITIES[c]);

const ITEM = /^( *)([-*+]|\d+[.)]) +(.*)$/;
const FENCE = /^ *(`{3,}|~{3,})/;
const HEADING = /^(#{1,6}) +(.*)$/;
const RULE = /^ *([-*_])( *\1){2,} *$/;
const TABLE_RULE = /^\|? *:?-+:? *(\| *:?-+:? *)*\|? *$/;

const startsBlock = (lines, i) =>
	FENCE.test(lines[i]) ||
	HEADING.test(lines[i]) ||
	RULE.test(lines[i]) ||
	ITEM.test(lines[i]) ||
	lines[i].startsWith(">") ||
	(lines[i].startsWith("|") && TABLE_RULE.test(lines[i + 1] ?? ""));

// Only a list starting at 1 may cut a paragraph short, so a wrapped line that
// happens to begin with "2026." stays text.
const endsParagraph = (lines, i) => startsBlock(lines, i) && !/^ *(?!1[.)])\d+[.)] /.test(lines[i]);

function safeHref(href, rewrite) {
	const url = href.trim();
	const scheme = url.match(/^([a-z][a-z0-9+.-]*):/i)?.[1]?.toLowerCase();
	if (scheme && !["http", "https", "mailto"].includes(scheme)) return null;
	return scheme || url.startsWith("#") ? url : rewrite(url);
}

function inline(text, rewrite) {
	// Pieces that are already HTML are parked so later rules can't touch them.
	const parked = [];
	const park = (html) => `\u0000${parked.push(html) - 1}\u0000`;
	const emphasis = (s) =>
		s
			.replace(/\*\*(?=\S)(.+?)(?<=\S)\*\*/g, "<strong>$1</strong>")
			.replace(/(?<![\w*])\*(?=[^\s*])([^*]+?)(?<=[^\s*])\*(?![\w*])/g, "<em>$1</em>");

	let out = text
		// One pass, so a backslash inside code stays and an escaped backtick opens nothing.
		.replace(/\\([\\`*_{}[\]()#+.!<>|~-])|`([^`]+)`/g, (_, escaped, code) =>
			park(escaped === undefined ? `<code>${escapeHtml(code)}</code>` : escapeHtml(escaped)),
		)
		.replace(/\[([^\]]+)\]\(([^()]*(?:\([^()]*\))?[^()]*)\)/g, (_, label, href) => {
			const body = emphasis(escapeHtml(label));
			const url = safeHref(href, rewrite);
			return park(url === null ? body : `<a href="${escapeHtml(url)}">${body}</a>`);
		})
		.replace(/\bhttps?:\/\/[^\s<>()"\u0000]+[^\s<>()"'*\u0000.,;:!?]/g, (url) =>
			park(`<a href="${escapeHtml(url)}">${escapeHtml(url)}</a>`),
		);
	out = emphasis(escapeHtml(out));
	// A parked link can hold parked code.
	while (out.includes("\u0000")) out = out.replace(/\u0000(\d+)\u0000/g, (_, n) => parked[Number(n)]);
	return out;
}

function list(lines, start, rewrite) {
	const [, indent, marker] = lines[start].match(ITEM);
	const ordered = /\d/.test(marker);
	const items = [];
	let i = start;
	while (i < lines.length) {
		const match = lines[i].match(ITEM);
		if (!match || match[1].length !== indent.length || /\d/.test(match[2]) !== ordered) break;
		// The item's body: the rest of its first line and every deeper line.
		const body = [match[3]];
		for (i++; i < lines.length; i++) {
			if (lines[i].trim() === "") {
				const next = lines.slice(i + 1).find((l) => l.trim() !== "");
				if (next === undefined || next.search(/\S/) <= indent.length) break;
				body.push("");
				continue;
			}
			if (lines[i].search(/\S/) <= indent.length && startsBlock(lines, i)) break;
			if (lines[i].search(/\S/) <= indent.length && body.at(-1) === "") break;
			body.push(lines[i]);
		}
		// Strip the indentation shared by the continuation lines.
		const depth = Math.min(...body.slice(1).filter((l) => l.trim()).map((l) => l.search(/\S/)));
		const inner = blocks([body[0], ...body.slice(1).map((l) => l.slice(depth))], rewrite);
		items.push(`<li>${inner.replace(/^<p>(.*?)<\/p>/s, "$1")}</li>`);
		// Blank lines between two items don't end the list.
		let next = i;
		while (next < lines.length && lines[next].trim() === "") next++;
		if (ITEM.test(lines[next] ?? "")) i = next;
	}
	const first = Number.parseInt(marker, 10);
	const tag = ordered ? "ol" : "ul";
	const attr = ordered && first !== 1 ? ` start="${first}"` : "";
	return [`<${tag}${attr}>\n${items.join("\n")}\n</${tag}>`, i];
}

const cells = (row) =>
	row
		.trim()
		.replace(/^\||(?<!\\)\|$/g, "")
		.split(/(?<!\\)\|/)
		.map((cell) => cell.trim().replaceAll("\\|", "|"));

function blocks(lines, rewrite, ids = new Map()) {
	const out = [];
	let i = 0;
	while (i < lines.length) {
		const line = lines[i];
		if (line.trim() === "") {
			i++;
		} else if (FENCE.test(line)) {
			// Closed by the same character, at least as many of them.
			const open = line.match(FENCE)[1];
			const closes = (l) => l.trim().startsWith(open) && l.trim() === open[0].repeat(l.trim().length);
			const code = [];
			for (i++; i < lines.length && !closes(lines[i]); i++) code.push(lines[i]);
			i++;
			out.push(`<pre><code>${escapeHtml(code.join("\n"))}</code></pre>`);
		} else if (HEADING.test(line)) {
			const [, hashes, rest] = line.match(HEADING);
			// A closing run of # counts only after a space ("C#" keeps its #).
			const title = rest.trimEnd().replace(/(?<=^| )#+$/, "").trimEnd();
			const slug = title.toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-|-$/g, "") || "section";
			const count = (ids.get(slug) ?? 0) + 1;
			ids.set(slug, count);
			const id = count === 1 ? slug : `${slug}-${count}`;
			out.push(`<h${hashes.length} id="${id}">${inline(title, rewrite)}</h${hashes.length}>`);
			i++;
		} else if (RULE.test(line)) {
			out.push("<hr>");
			i++;
		} else if (ITEM.test(line)) {
			const [html, next] = list(lines, i, rewrite);
			out.push(html);
			i = next;
		} else if (line.startsWith(">")) {
			const quote = [];
			for (; i < lines.length && lines[i].startsWith(">"); i++) quote.push(lines[i].replace(/^> ?/, ""));
			out.push(`<blockquote>${blocks(quote, rewrite, ids)}</blockquote>`);
		} else if (line.startsWith("|") && TABLE_RULE.test(lines[i + 1] ?? "")) {
			const row = (text, tag) => `<tr>${cells(text).map((c) => `<${tag}>${inline(c, rewrite)}</${tag}>`).join("")}</tr>`;
			const head = row(line, "th");
			const body = [];
			for (i += 2; i < lines.length && lines[i].startsWith("|"); i++) body.push(row(lines[i], "td"));
			out.push(`<div class="table-scroll"><table><thead>${head}</thead><tbody>${body.join("")}</tbody></table></div>`);
		} else {
			const text = [line.trim()];
			for (i++; i < lines.length && lines[i].trim() !== "" && !endsParagraph(lines, i); i++) text.push(lines[i].trim());
			out.push(`<p>${inline(text.join(" "), rewrite)}</p>`);
		}
	}
	return out.join("\n");
}

export function toHtml(markdown, rewrite = (href) => href) {
	return blocks(markdown.replaceAll("\u0000", "").replaceAll("\r", "").replaceAll("\t", "    ").split("\n"), rewrite);
}
