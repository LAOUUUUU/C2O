// Builds the static site into public/: wraps each pages/*.html in the shared
// layout, turns every ../docs/**/*.md into a docs page (sidebar, contents
// list, heading anchors, breadcrumbs, previous/next), writes the search index
// and the sitemap. No Markdown at run time. The output files are not
// committed; see .gitignore.
import { existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, posix, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { renderSchematic } from "./schematic.mjs";
import { escapeHtml, toHtml } from "./markdown.mjs";

const SITE = "https://getc2o.com";
const REPO = "https://github.com/LAOUUUUU/C2O";
const root = fileURLToPath(new URL("..", import.meta.url));

const NAV = [
	["/docs/", "Docs"],
	["/roadmap", "Roadmap"],
	["/compatibility", "Compatibility"],
	["/hub", "Hub"],
	["/download", "Download"],
];

/**
 * The shared page shell. `route` is the page's path, or null for the 404.
 * Its own ids start with "_", which heading ids (a-z, 0-9, -) never do.
 */
function layout({ route, title, description, body }) {
	const t = escapeHtml(title);
	const d = escapeHtml(description);
	const link = ([href, label]) => {
		const here = route === href || (href === "/docs/" && route?.startsWith("/docs/"));
		return `<li><a href="${href}"${here ? ' aria-current="page"' : ""}>${label}</a></li>`;
	};
	const where = route
		? `<link rel="canonical" href="${SITE}${route}">\n<meta property="og:url" content="${SITE}${route}">`
		: '<meta name="robots" content="noindex">';
	return `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="color-scheme" content="dark">
<meta name="theme-color" content="#000000">
<title>${t}</title>
<meta name="description" content="${d}">
${where}
<meta property="og:type" content="website">
<meta property="og:site_name" content="C2O">
<meta property="og:title" content="${t}">
<meta property="og:description" content="${d}">
<meta property="og:image" content="${SITE}/assets/og.png">
<meta property="og:image:width" content="1200">
<meta property="og:image:height" content="630">
<meta property="og:image:alt" content="The C2O mark: two overlapping hexagons, steel and blue, spelling C, 2 and O">
<meta name="twitter:card" content="summary_large_image">
<link rel="icon" href="/assets/c2o-mark.svg" type="image/svg+xml">
<link rel="icon" href="/favicon.ico" sizes="16x16 32x32 64x64">
<link rel="apple-touch-icon" href="/assets/apple-touch-icon.png">
<link rel="stylesheet" href="/assets/style.css">
<script src="/assets/site.js"></script>
</head>
<body>
<a class="skip" href="#_main">Skip to content</a>
<header class="site-header">
<div class="bar">
<a class="brand" href="/"><img src="/assets/c2o-mark.svg" alt="" width="45" height="36"><span>C2O</span></a>
<nav class="site-nav" aria-label="Main">
<ul>
${NAV.map(link).join("\n")}
<li><a href="${REPO}">GitHub</a></li>
</ul>
</nav>
<button type="button" class="search-button" aria-haspopup="dialog" aria-controls="_search" aria-keyshortcuts="Control+K Meta+K"><span>Search</span><kbd>Ctrl K</kbd></button>
</div>
</header>
<main id="_main">
${body.trim()}
</main>
<footer class="site-footer">
<div class="wrap foot">
<div class="foot-about">
<p class="foot-name">C2O</p>
<p>An operating system written from scratch in C and C++ for ARM64. Early work: it runs no apps yet.</p>
</div>
<nav class="foot-links" aria-label="Footer">
<ul>
<li><a href="/docs/">Docs</a></li>
<li><a href="/docs/state">State</a></li>
<li><a href="/roadmap">Roadmap</a></li>
<li><a href="/compatibility">Compatibility</a></li>
<li><a href="/docs/cleanroom">Clean-room rules</a></li>
<li><a href="${REPO}">Source on GitHub</a></li>
</ul>
</nav>
<p class="foot-fine">Source-available under the <a href="https://github.com/LAOUUUUU/C2O/blob/main/LICENSE.md">PolyForm Noncommercial License 1.0.0</a>: free for noncommercial use. The docs pages are built from the <code>docs/</code> folder of the source tree.</p>
</div>
</footer>
<dialog id="_search" class="search" aria-label="Search the site">
<div class="search-bar" role="search">
<label class="visually-hidden" for="_search-input">Search the site</label>
<input id="_search-input" type="search" placeholder="Search the docs and pages" autocomplete="off" spellcheck="false" aria-describedby="_search-status" aria-controls="_search-results">
<button type="button" class="search-close">Close</button>
</div>
<p id="_search-status" class="search-status" role="status"></p>
<ol id="_search-results" class="search-results"></ol>
<p class="search-keys"><kbd>Up</kbd> <kbd>Down</kbd> move, <kbd>Enter</kbd> opens, <kbd>Esc</kbd> closes</p>
</dialog>
</body>
</html>
`;
}

/** A page file: a comment with `title:` and `description:`, then its HTML. */
function readPage(file) {
	const text = readFileSync(file, "utf8");
	const match = text.match(/^<!--\s*\ntitle: (.+)\ndescription: (.+)\n-->\n/);
	if (!match) throw new Error(`${file}: missing the title/description comment`);
	return { title: match[1].trim(), description: match[2].trim(), body: text.slice(match[0].length) };
}

// ---------------------------------------------------------------------------
// Text helpers

const NAMED = { amp: "&", lt: "<", gt: ">", quot: '"', apos: "'", nbsp: " ", middot: "\u00b7", mdash: "\u2014", ndash: "\u2013", hellip: "\u2026", rarr: "\u2192", larr: "\u2190", times: "\u00d7" };
const decode = (text) =>
	text.replace(/&(#x[0-9a-f]+|#\d+|[a-z]+);/gi, (entity, name) => {
		if (name[0] !== "#") return NAMED[name.toLowerCase()] ?? entity;
		const code = name[1] === "x" || name[1] === "X" ? Number.parseInt(name.slice(2), 16) : Number(name.slice(1));
		return code > 0 && code <= 0x10ffff ? String.fromCodePoint(code) : entity;
	});
/** Visible text of an HTML fragment. Formatting inside a sentence joins up; anything else is a word break. */
export const textOf = (html) =>
	decode(
		html
			.replace(/<\/?(?:a|code|strong|em|b|i|mark)\b[^>]*>/g, "")
			.replace(/<[^>]*>/g, " "),
	)
		.replace(/\s+/g, " ")
		.trim();

/** Markdown inline text without links or emphasis, as plain text. */
const plain = (md) =>
	md
		.replace(/\[([^\]]+)\]\([^)]*\)/g, "$1")
		.replace(/\\(.)/g, "$1")
		.replace(/[`*]/g, "")
		.replace(/\s+/g, " ")
		.trim();

/** Markdown inline text as HTML with only code spans kept. */
const codeOnly = (md) =>
	escapeHtml(plain(md.replace(/`([^`]+)`/g, "\u0001$1\u0002")))
		.replace(/\u0001/g, "<code>")
		.replace(/\u0002/g, "</code>");

/** At most `max` characters, cut at a word. */
function clip(text, max = 150) {
	if (text.length <= max) return text;
	const space = text.lastIndexOf(" ", max - 1);
	return `${text.slice(0, space > 0 ? space : max - 1).replace(/[,;:.]$/, "")}…`;
}

const slugify = (text) => text.toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-|-$/g, "") || "section";

// ---------------------------------------------------------------------------
// Headings: anchors, contents list, sections for search

const HEADING = /<h([2-4]) id="([^"]+)">(.*?)<\/h\1>/g;

/** Lets keyboard users scroll wide code and tables (Safari skips them otherwise). */
const focusableScrollers = (html) =>
	html
		.replace(/<pre>/g, '<pre tabindex="0">')
		.replace(/<div class="table-scroll">/g, '<div class="table-scroll" tabindex="0" role="region" aria-label="Table">');

/** Wraps each h2-h4 that has an id in a link to itself. */
export const withAnchors = (html) =>
	html.replace(HEADING, (_, level, id, inner) => {
		const label = inner.replace(/<\/?a\b[^>]*>/g, "");
		return `<h${level} id="${id}"><a class="anchor" href="#${id}">${label}</a></h${level}>`;
	});

/** Gives every h2 without an id one made from its text, unique in the page. */
function withIds(html) {
	const taken = new Set([...html.matchAll(/ id="([^"]+)"/g)].map((m) => m[1]));
	return html.replace(/<h2>(.*?)<\/h2>/g, (_, inner) => {
		const base = slugify(textOf(inner));
		let id = base;
		for (let n = 2; taken.has(id); n++) id = `${base}-${n}`;
		taken.add(id);
		return `<h2 id="${id}">${inner}</h2>`;
	});
}

/** The h2 and h3 headings of a fragment: { level, id, text }. */
export const headingsOf = (html) =>
	[...html.matchAll(/<h([23]) id="([^"]+)">(.*?)<\/h\1>/g)].map(([, level, id, inner]) => ({
		level: Number(level),
		id,
		text: textOf(inner),
	}));

function toc(html) {
	const heads = headingsOf(html);
	if (heads.length < 2) return "";
	const items = heads
		.map((h) => `<li${h.level === 3 ? ' class="sub"' : ""}><a href="#${h.id}">${escapeHtml(h.text)}</a></li>`)
		.join("\n");
	return `<nav class="toc" aria-label="On this page">
<p class="toc-title">On this page</p>
<ul>
${items}
</ul>
</nav>`;
}

/** Search entries for one page: the text before the first heading, then each h2/h3 section. */
function sections(title, route, html) {
	const parts = html.split(/(?=<h[23] id=")/);
	return parts
		.map((part, i) => {
			const head = i === 0 ? null : part.match(/^<h([23]) id="([^"]+)">(.*?)<\/h\1>/);
			const body = head ? part.slice(head[0].length) : part;
			return {
				t: title,
				h: head ? textOf(head[3]) : "",
				u: head ? `${route}#${head[2]}` : route,
				x: clip(textOf(body.replace(/<h1[^>]*>.*?<\/h1>/s, "")), 5000),
			};
		})
		.filter((e, i) => i === 0 || e.h || e.x);
}

// ---------------------------------------------------------------------------
// Docs

const GROUPS = { modules: "Kernel modules", decisions: "Decisions" };
const GROUP_ORDER = ["modules", "decisions"];
const TOP_FIRST = ["state.md", "roadmap.md", "CLEANROOM.md"];
const SKIP_TOP = ["README.md", "TABLEOFCONTENTS.md"];

const TOP_INTRO =
	"The plan, the state of the work, one page per kernel module and one per design decision. These pages are built from the <code>docs/</code> folder of the source tree and say exactly what it says.";

/** File → description, from the table in a folder's README.md (the folder guides). */
function folderGuide(file) {
	const guide = new Map();
	if (!existsSync(file)) return guide;
	for (const line of readFileSync(file, "utf8").split("\n")) {
		if (!line.startsWith("|")) continue;
		const cells = line.split(/(?<!\\)\|/).slice(1, -1).map((c) => c.trim());
		const target = cells[0]?.match(/\[[^\]]*\]\(([^)#]+)\)/)?.[1];
		if (target && cells[1]) guide.set(target.replace(/^\.\//, ""), cells[1]);
	}
	return guide;
}

/** A description for the <meta> tag: no leading "K1." or "K4, 2026-12-01." */
const metaDescription = (md) => clip(plain(md).replace(/^K\d[^.]*\.\s+/, ""));

// Names become URLs and attributes as they are, so only plain ones are allowed.
const GOOD_FILE = /^[A-Za-z0-9][\w.-]*\.md$/;
const GOOD_DIR = /^[A-Za-z0-9][\w-]*$/;
const hidden = (name) => name.startsWith(".") || name.startsWith("_") || name === "node_modules";
function checkName(dir, name) {
	if (!GOOD_FILE.test(name)) throw new Error(`docs/${dir ? `${dir}/` : ""}${name}: unsupported file name (letters, digits, . _ - only)`);
	return name;
}

/** Reads docs/ into groups of pages, in sidebar order. Hidden folders (".x", "_x") are skipped. */
function collectDocs(docsDir) {
	const entries = readdirSync(docsDir, { withFileTypes: true }).filter((e) => !hidden(e.name));
	const mdIn = (dir) =>
		readdirSync(join(docsDir, dir))
			.filter((f) => f.endsWith(".md") && !hidden(f))
			.map((f) => checkName(dir, f));
	const groups = [];

	// Top level: the generated contents page, then the documents.
	const topGuide = folderGuide(join(docsDir, "README.md"));
	const rank = (f) => TOP_FIRST.indexOf(f) + 1 || TOP_FIRST.length + 1;
	const top = entries
		.filter((e) => e.isFile() && e.name.endsWith(".md") && !SKIP_TOP.includes(e.name))
		.map((e) => checkName("", e.name))
		.sort((a, b) => rank(a) - rank(b) || a.localeCompare(b));
	groups.push({
		dir: "",
		title: "Project",
		index: { dir: "", route: "/docs/", label: "Overview", heading: "Documentation", generated: true },
		pages: top.map((file) => docPage(docsDir, "", file, topGuide)),
	});

	const dirs = entries
		.filter((e) => e.isDirectory() && GOOD_DIR.test(e.name))
		.map((e) => e.name)
		.sort((a, b) => (GROUP_ORDER.indexOf(a) + 1 || 99) - (GROUP_ORDER.indexOf(b) + 1 || 99) || a.localeCompare(b));
	for (const dir of dirs) {
		const files = mdIn(dir);
		if (files.length === 0) continue;
		const guide = folderGuide(join(docsDir, dir, "README.md"));
		const title = GROUPS[dir] ?? dir[0].toUpperCase() + dir.slice(1);
		// A folder of numbered files (decisions/001-x.md) keeps its numbers' order;
		// otherwise pages go by the milestone in their title, "(K1)" first.
		const milestone = (p) => Number(p.heading.match(/\(K(\d+)/)?.[1] ?? Number.POSITIVE_INFINITY);
		const pages = files.filter((f) => f !== "README.md").map((file) => docPage(docsDir, dir, file, guide));
		const numbered = pages.every((p) => /^\d+-/.test(p.file.slice(dir.length + 1)));
		pages.sort((a, b) => (numbered ? 0 : milestone(a) - milestone(b)) || a.file.localeCompare(b.file));
		const readme = files.includes("README.md");
		const intro = readme
			? readFileSync(join(docsDir, dir, "README.md"), "utf8").split(/\n\s*\n/).find((p) => !p.startsWith("#") && !p.startsWith("|"))
			: undefined;
		groups.push({
			dir,
			title,
			index: {
				dir,
				route: `/docs/${dir}/`,
				label: "Overview",
				heading: title,
				file: readme ? `${dir}/README.md` : null,
				generated: !readme,
				description: intro ? metaDescription(intro) : `The ${title.toLowerCase()} pages of the C2O docs.`,
			},
			pages,
		});
	}
	return groups;
}

function docPage(docsDir, dir, name, guide) {
	const file = dir ? `${dir}/${name}` : name;
	const markdown = readFileSync(join(docsDir, file), "utf8");
	const heading = plain(markdown.match(/^# +(.+)$/m)?.[1] ?? name.replace(/\.md$/, ""));
	const slug = name.replace(/\.md$/, "").toLowerCase();
	let label = heading;
	let tag = "";
	const decision = heading.match(/^(\d{3}):\s*(.+)$/);
	const milestone = heading.match(/^(.*?)\s*\((K[^)]*)\)$/);
	if (decision) [, tag, label] = decision;
	else if (milestone) {
		label = milestone[1];
		tag = milestone[2].match(/K\d+/)[0];
	}
	const about = guide.get(name);
	return {
		file,
		dir,
		route: dir ? `/docs/${dir}/${slug}` : `/docs/${slug}`,
		heading,
		label,
		tag,
		markdown,
		summary: about ? codeOnly(about.replace(/^K\d[^.]*\.\s+/, "")) : "",
		description: about
			? metaDescription(about)
			: `${heading}: a document from the C2O source tree, shown as it is written there.`.slice(0, 150),
	};
}

const outputOf = (route) => (route.endsWith("/") ? `${route.slice(1)}index.html` : `${route.slice(1)}.html`);

function docPages(docsDir) {
	const groups = collectDocs(docsDir);
	const order = groups.flatMap((g) => [{ ...g.index, group: g }, ...g.pages.map((p) => ({ ...p, group: g }))]);

	// Markdown file (relative to docs/) → route, for link rewriting.
	const routeOfFile = new Map([
		["README.md", "/docs/"],
		["TABLEOFCONTENTS.md", "/docs/"],
	]);
	for (const page of order) if (page.file) routeOfFile.set(page.file, page.route);
	for (const g of groups) if (g.dir) routeOfFile.set(`${g.dir}/README.md`, g.index.route);

	// A relative link goes to the matching page here, otherwise to GitHub.
	const rewriteFrom = (dir) => (href) => {
		const hash = href.indexOf("#");
		const raw = hash < 0 ? href : href.slice(0, hash);
		const suffix = hash < 0 ? "" : href.slice(hash);
		const target = posix.normalize(posix.join("docs", dir, raw));
		if (target.startsWith("..")) return REPO;
		const inDocs = target === "docs/" || target.startsWith("docs/") ? target.slice(5) : null;
		if (inDocs !== null) {
			const folder = inDocs.endsWith("/") || inDocs === "" ? `${inDocs}README.md` : null;
			const route = routeOfFile.get(folder ?? inDocs);
			if (route) return `${route}${suffix}`;
		}
		const kind = raw.endsWith("/") ? "tree" : "blob";
		return `${REPO}/${kind}/main/${target.replace(/\/$/, "")}${suffix}`;
	};

	const sidebar = (current) => {
		const item = (p) =>
			`<li><a href="${p.route}"${p.route === current ? ' aria-current="page"' : ""}>${p.tag ? `<span class="nav-tag">${escapeHtml(p.tag)}</span>` : ""}<span>${escapeHtml(p.label)}</span></a></li>`;
		const blocks = groups.map(
			(g) => `<p class="nav-group">${escapeHtml(g.title)}</p>
<ul>
${[g.index, ...g.pages].map(item).join("\n")}
</ul>`,
		);
		return `<aside class="docs-side">
<button type="button" class="side-toggle" aria-expanded="false" aria-controls="_doc-nav">Docs menu</button>
<nav class="doc-nav" id="_doc-nav" aria-label="Docs">
${blocks.join("\n")}
</nav>
</aside>`;
	};

	const listing = (g) => `<ul class="doc-list">
${g.pages
	.map(
		(p) =>
			`<li><a href="${p.route}">${p.tag ? `<span class="nav-tag">${escapeHtml(p.tag)}</span>` : ""}<span class="doc-list-title">${escapeHtml(p.label)}</span></a>${p.summary ? `<p>${p.summary}</p>` : ""}</li>`,
	)
	.join("\n")}
</ul>`;

	const contentOf = (page) => {
		if (page.route === "/docs/") {
			const parts = groups.map(
				(g) => `<h2 id="${slugify(g.title)}">${escapeHtml(g.title)}</h2>
${g.dir ? `<p><a href="${g.index.route}">About the ${escapeHtml(g.title.toLowerCase())}</a></p>\n` : ""}${listing(g)}`,
			);
			return `<h1>Documentation</h1>\n<p class="lead">${TOP_INTRO}</p>\n${parts.join("\n")}`;
		}
		if (page.generated) return `<h1>${escapeHtml(page.heading)}</h1>\n${listing(page.group)}`;
		const md = readFileSync(join(docsDir, page.file), "utf8");
		let html = toHtml(md, rewriteFrom(page.dir));
		// A folder guide gets the group's name as its title.
		if (page.file.endsWith("README.md")) html = html.replace(/<h1 id="[^"]*">.*?<\/h1>/, `<h1>${escapeHtml(page.heading)}</h1>`);
		return html;
	};

	return order.map((page, i) => {
		const content = focusableScrollers(withAnchors(contentOf(page)));
		const crumbs =
			page.route === "/docs/"
				? ""
				: `<nav class="crumbs" aria-label="Breadcrumb"><ol><li><a href="/docs/">Docs</a></li>${
						page.group.dir && page.route !== page.group.index.route
							? `<li><a href="${page.group.index.route}">${escapeHtml(page.group.title)}</a></li>`
							: ""
					}<li aria-current="page">${escapeHtml(page.label === "Overview" ? page.heading : page.label)}</li></ol></nav>`;
		const prev = order[i - 1];
		const next = order[i + 1];
		const pageName = (p) => (p.label === "Overview" ? p.heading : p.label);
		const pager = `<nav class="pager" aria-label="Previous and next page">
${prev ? `<a class="prev" href="${prev.route}"><span class="pager-dir">Previous</span><span class="pager-name">${escapeHtml(pageName(prev))}</span></a>` : "<span></span>"}
${next ? `<a class="next" href="${next.route}"><span class="pager-dir">Next</span><span class="pager-name">${escapeHtml(pageName(next))}</span></a>` : ""}
</nav>`;
		const source = page.file
			? `<p class="source">Source: <a href="${REPO}/blob/main/docs/${page.file}"><code>docs/${escapeHtml(page.file)}</code></a></p>`
			: "";
		const title = page.route === "/docs/" ? "Docs | C2O" : `${page.heading} | C2O docs`;
		const description =
			page.route === "/docs/"
				? "The C2O documents: state, roadmap, clean-room rules, a page per kernel module and per design decision, from the source tree."
				: page.description;
		return {
			path: outputOf(page.route),
			route: page.route,
			title,
			description,
			searchTitle: page.heading,
			content,
			body: `<div class="docs">
${sidebar(page.route)}
${toc(content)}
<article class="prose">
${crumbs}
${content}
<footer class="doc-end">
${source}
${pager}
</footer>
</article>
</div>`,
		};
	});
}

// ---------------------------------------------------------------------------

export function build({ out = join(root, "public"), docs = join(root, "../docs") } = {}) {
	const pagesDir = join(root, "pages");
	const pages = readdirSync(pagesDir)
		.filter((f) => f.endsWith(".html"))
		.sort()
		.map((file) => {
			const page = readPage(join(pagesDir, file));
			const body = withIds(page.body).replace("<!-- schematic -->", () => renderSchematic());
			return {
				...page,
				body,
				content: body,
				searchTitle: page.title.replace(/ \| C2O$/, ""),
				path: file,
				route: file === "404.html" ? null : file === "index.html" ? "/" : `/${file.replace(/\.html$/, "")}`,
			};
		});
	pages.push(...docPages(docs));

	for (const page of pages) {
		const ids = [...layout(page).matchAll(/ id="([^"]+)"/g)].map((m) => m[1]);
		const repeated = ids.find((id, i) => ids.indexOf(id) !== i);
		if (repeated) throw new Error(`${page.path}: the id "${repeated}" is used twice`);
	}

	const twice = pages.find((page, i) => pages.findIndex((p) => p.path === page.path) !== i);
	if (twice) throw new Error(`two sources would make the same page: ${twice.path}`);

	// Every .html in the output folder is generated, so drop the old ones: a
	// deleted source must not leave a page that would still be deployed.
	rmSync(join(out, "docs"), { recursive: true, force: true });
	mkdirSync(join(out, "docs"), { recursive: true });
	for (const file of readdirSync(out)) if (file.endsWith(".html")) rmSync(join(out, file));
	for (const page of pages) {
		mkdirSync(dirname(join(out, page.path)), { recursive: true });
		writeFileSync(join(out, page.path), layout(page));
	}

	const index = pages.filter((p) => p.route).flatMap((p) => sections(p.searchTitle, p.route, p.content));
	writeFileSync(join(out, "search.json"), JSON.stringify(index));

	const urls = pages.filter((p) => p.route).map((p) => `<url><loc>${SITE}${p.route}</loc></url>`);
	writeFileSync(
		join(out, "sitemap.xml"),
		`<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n${urls.join("\n")}\n</urlset>\n`,
	);
	return pages.length;
}

if (import.meta.url === pathToFileURL(resolve(process.argv[1] ?? "")).href) {
	console.log(`Built ${build()} pages into public/`);
}
