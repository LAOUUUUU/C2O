// Builds the static site into public/: wraps each pages/*.html in the shared
// layout, turns ../docs/*.md into pages (no Markdown at run time) and writes
// the sitemap. The output files are not committed; see .gitignore.
import { mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { join, posix, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { escapeHtml, toHtml } from "./markdown.mjs";

const SITE = "https://getc2o.com";
const REPO = "https://github.com/LAOUUUUU/C2O";
const root = fileURLToPath(new URL("..", import.meta.url));

const NAV = [
	["/hub", "Hub"],
	["/download", "Download"],
	["/compatibility", "Compatibility"],
	["/roadmap", "Roadmap"],
	["/docs/", "Docs"],
];

/** The shared page shell. `route` is the page's path, or null for the 404. */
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
<meta property="og:image:alt" content="The C2O logo: two overlapping hexagons with a white C">
<meta name="twitter:card" content="summary_large_image">
<link rel="icon" href="/assets/logo.svg" type="image/svg+xml">
<link rel="apple-touch-icon" href="/assets/apple-touch-icon.png">
<link rel="stylesheet" href="/assets/style.css">
</head>
<body>
<a class="skip" href="#main">Skip to content</a>
<header class="site-header">
<div class="wrap">
<a class="brand" href="/"><img src="/assets/logo.svg" alt="" width="40" height="40"><span>C2O</span></a>
<nav aria-label="Main">
<ul>
${NAV.map(link).join("\n")}
<li><a href="${REPO}">GitHub</a></li>
</ul>
</nav>
</div>
</header>
<main id="main">
${body.trim()}
</main>
<footer class="site-footer">
<div class="wrap">
<p>C2O is early work. It runs no apps yet.</p>
<p><a href="${REPO}">Source code on GitHub</a>. No licence has been chosen yet.</p>
</div>
</footer>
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

const slugOf = (file) => (file === "TABLEOFCONTENTS.md" ? "" : file.replace(/\.md$/, "").toLowerCase());

const DOC_DESCRIPTIONS = {
	"": "The C2O project documents: state, roadmap, clean-room rules and lessons learned, as kept in the source tree.",
	state: "What is done in C2O today, what is in progress, what comes next, and the known technical debt.",
	roadmap: "The full C2O roadmap document: key design choices and every phase from setup to getc2o.com.",
	cleanroom: "The rules that keep C2O our own code: which public sources may be used, and which may not.",
	"lessons-from-macxos": "Traps found while building an earlier codebase, written down so C2O avoids them from the start.",
};

function docPages(docsDir) {
	// Menu order: the contents page, then these, then anything new by name.
	const first = ["TABLEOFCONTENTS.md", "state.md", "roadmap.md", "CLEANROOM.md"];
	const rank = (f) => (first.indexOf(f) + 1 || first.length + 1);
	const files = readdirSync(docsDir)
		.filter((f) => f.endsWith(".md"))
		.sort((a, b) => rank(a) - rank(b) || a.localeCompare(b));
	// A relative link goes to the matching page here, otherwise to GitHub.
	const rewrite = (href) => {
		const [raw, anchor] = href.split("#");
		const path = raw.replace(/^(\.\/)+/, "");
		const suffix = anchor === undefined ? "" : `#${anchor}`;
		if (files.includes(path)) return `/docs/${slugOf(path)}${suffix}`;
		const target = posix.normalize(posix.join("docs", path));
		if (target.startsWith("..")) return REPO;
		return `${REPO}/${path.endsWith("/") ? "tree" : "blob"}/main/${target.replace(/\/$/, "")}${suffix}`;
	};
	const docs = files.map((file) => {
		const markdown = readFileSync(join(docsDir, file), "utf8");
		const slug = slugOf(file);
		const heading = markdown.match(/^# +(.+)$/m)?.[1].replace(/[`*]/g, "") ?? file;
		return { file, slug, heading, html: toHtml(markdown, rewrite) };
	});
	const menu = (current) =>
		`<nav class="doc-nav" aria-label="Documents"><ul>${docs
			.map((d) => `<li><a href="/docs/${d.slug}"${d.slug === current ? ' aria-current="page"' : ""}>${escapeHtml(d.slug ? d.heading : "Contents")}</a></li>`)
			.join("")}</ul></nav>`;
	return docs.map((d) => ({
		path: `docs/${d.slug || "index"}.html`,
		route: `/docs/${d.slug}`,
		title: d.slug ? `${d.heading} | C2O docs` : "Docs | C2O",
		description: DOC_DESCRIPTIONS[d.slug] ?? `${d.heading}: a document from the C2O source tree, shown as it is written there.`.slice(0, 160),
		body: `<div class="wrap docs">
${menu(d.slug)}
<article class="prose">
${d.html}
<p class="source">Built from <a href="${REPO}/blob/main/docs/${d.file}">docs/${d.file}</a>.</p>
</article>
</div>`,
	}));
}

export function build({ out = join(root, "public"), docs = join(root, "../docs") } = {}) {
	const pagesDir = join(root, "pages");
	const pages = readdirSync(pagesDir)
		.filter((f) => f.endsWith(".html"))
		.sort()
		.map((file) => ({
			...readPage(join(pagesDir, file)),
			path: file,
			route: file === "404.html" ? null : file === "index.html" ? "/" : `/${file.replace(/\.html$/, "")}`,
		}));
	pages.push(...docPages(docs));

	const twice = pages.find((page, i) => pages.findIndex((p) => p.path === page.path) !== i);
	if (twice) throw new Error(`two sources would make the same page: ${twice.path}`);

	// Every .html in the output folder is generated, so drop the old ones: a
	// deleted source must not leave a page that would still be deployed.
	rmSync(join(out, "docs"), { recursive: true, force: true });
	mkdirSync(join(out, "docs"), { recursive: true });
	for (const file of readdirSync(out)) if (file.endsWith(".html")) rmSync(join(out, file));
	for (const page of pages) writeFileSync(join(out, page.path), layout(page));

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
