// The roadmap schematic: every part of C2O as a node, linked in the order it
// is built, drawn as SVG at build time (two layouts: wide and phone). The
// statuses follow docs/state.md; update them with each milestone. Motion and
// colours are in public/assets/style.css, the hover highlight in site.js.
import { escapeHtml } from "./markdown.mjs";

const node = (id, name, sub, status, extra = {}) => ({ id, name, sub, status, ...extra });
const doc = (path) => ({ href: `/docs/${path}` });

const KERNEL = [
	node("k1", "K1", "Boot", "done", { phase: 2, ...doc("modules/boot") }),
	node("k2", "K2", "Interrupts", "done", doc("modules/interrupts")),
	node("k3", "K3", "Memory", "done", doc("modules/memory")),
	node("k4", "K4", "All cores", "done", doc("modules/smp")),
	node("k5", "K5", "Processes", "done", doc("modules/processes")),
	node("k6", "K6", "Files, shell", "done", doc("modules/files")),
	node("k7", "K7", "Signed packs", "done", doc("modules/modules-packs")),
	node("k8", "K8", "User memory", "done", doc("modules/user-vm")),
	node("k9", "K9", "Threads", "done", doc("modules/threads")),
	node("k10", "K10", "Time, random", "done", doc("modules/vfs-time-random")),
	node("k11a", "K11a", "Shared pages", "done", doc("modules/shm")),
	node("k11b", "K11b", "Messaging", "done", doc("modules/channels")),
];

const TRACKS = [
	["Storage", [
		node("disk", "Disk and c2fs", "journaled", "done", doc("modules/disk")),
		node("share", "/host folder", "shared with the Mac", "done", doc("modules/host-folder")),
		node("exfat", "exFAT", "parked", "planned"),
	]],
	["Network", [
		node("udp", "UDP and ping", "virtio-net", "done", doc("modules/net")),
		node("tcp", "TCP sockets", "being built", "now", doc("modules/net")),
		node("dns", "DNS and TLS", "after TCP", "planned"),
	]],
	["Users", [
		node("perm", "Permissions", "users, privileges", "done", doc("modules/permissions")),
		node("accounts", "Accounts", "passwords (library)", "done", doc("modules/auth")),
		node("login", "Login", "not yet", "planned"),
	]],
	["Desktop", [
		node("drivers", "Display, input", "G1 to G5", "done", doc("modules/display")),
		node("draw", "2D drawing", "G6", "done", doc("modules/gfx")),
		node("text", "Text", "G7", "done", doc("modules/text")),
		node("glass", "Glass material", "G10, on screen later", "now", doc("modules/glass")),
		node("winserver", "Window server", "G9, input next", "now", doc("modules/window-server")),
		node("twinlight", "Twinlight", "the desktop", "planned"),
		node("games", "Games, 3D", "graphics", "planned", { phase: 8 }),
	]],
	["Mac", [
		node("m1", "M1", "command line", "done", { phase: 3, ...doc("modules/mac-darwin") }),
		node("m2", "M2", "dyld, libSystem", "done", doc("modules/mac-dyld")),
		node("m3", "M3", "Objective-C", "planned"),
		node("app", "Mac apps", "frameworks, .app", "planned"),
	]],
	["Windows", [
		node("w0", "W0", "program reader", "done", { phase: 4, ...doc("modules/pe") }),
		node("w1", "W1", "console .exe", "done", doc("modules/nt")),
		node("w2", "W2", "DLLs", "done", doc("modules/nt")),
		node("w3", "W3", "core libraries", "planned"),
		node("wgui", "Windows, .msi", "later", "planned"),
	]],
	["Linux", [
		node("linux", "Linux programs", "personality", "planned", { phase: 6 }),
		node("wayland", "Wayland", "compositor", "planned"),
	]],
	["Formats", [
		node("formats", "File formats", "sniff and decode", "planned", { phase: 7 }),
		node("codecs", "More codecs", "video, documents", "planned"),
	]],
];

const SETUP = [
	node("setup", "Setup", "plan, rules", "done", { phase: 0, ...doc("cleanroom") }),
	node("brand", "Brand", "the C2O mark", "done", { phase: 1 }),
];
const TOGETHER = [
	node("x86", "x86-64 bridge", "translator", "planned", { phase: 5 }),
	node("metal", "Bare metal", "M1, M2 first", "planned", { phase: 9 }),
	node("hub", "Hub packs", "first real pack next", "planned", { href: "/hub" }),
	node("site", "getc2o.com", "this site", "now", { phase: 10 }),
];

export const NODES = [...SETUP, ...KERNEL, ...TRACKS.flatMap(([, nodes]) => nodes), ...TOGETHER];

const chain = (nodes) => nodes.slice(1).map((n, i) => [nodes[i].id, n.id]);

export const EDGES = [
	...chain(SETUP),
	["setup", "k1"],
	...chain(KERNEL),
	...TRACKS.map(([, nodes]) => ["bus", nodes[0].id]),
	...TRACKS.flatMap(([, nodes]) => chain(nodes)),
	["app", "x86"],
	["wgui", "x86"],
	["k7", "hub"],
	["x86", "hub"],
	["hub", "site"],
	["bus", "metal"],
];

const box = (x, y, w, h) => ({ x, y, w, h });
const BUS_Y = 188;

export function layoutWide() {
	const boxes = { setup: box(20, 24, 120, 46), brand: box(166, 24, 120, 46) };
	KERNEL.forEach((n, i) => (boxes[n.id] = box(20 + i * 98, 112, 88, 46)));
	const labels = [{ x: 1186, y: 98, text: "Kernel", end: true }];
	const column = (c) => 18 + c * 147;
	TRACKS.forEach(([title, nodes], c) => {
		labels.push({ x: column(c), y: 220, text: title });
		nodes.forEach((n, r) => (boxes[n.id] = box(column(c), 232 + r * 62, 134, 48)));
	});
	boxes.x86 = box(column(4) + 74, 556, 134, 48);
	boxes.metal = box(column(7), 556, 134, 48);
	boxes.hub = box(column(4), 692, 281, 48);
	boxes.site = box(column(6), 692, 134, 48);
	return { width: 1200, height: 756, boxes, labels, bus: `M62 ${BUS_Y}H${column(7) + 67}` };
}

export function layoutNarrow() {
	const boxes = {};
	const labels = [];
	let y = 8;
	SETUP.forEach((n, i) => (boxes[n.id] = box(44 + i * 154, y, 142, 46)));
	y += 78;
	labels.push({ x: 44, y, text: "Kernel" });
	y += 10;
	KERNEL.forEach((n, i) => (boxes[n.id] = box(44 + (i % 3) * 104, y + Math.floor(i / 3) * 56, 96, 46)));
	y += 4 * 56;
	for (const [title, nodes] of [...TRACKS, ["Where it comes together", TOGETHER]]) {
		y += 28;
		labels.push({ x: 44, y, text: title });
		y += 10;
		for (const n of nodes) {
			boxes[n.id] = box(56, y, 260, 48);
			y += 60;
		}
	}
	return { width: 360, height: y, boxes, labels, bus: `M18 ${boxes.k1.y + 23}V${boxes.site.y + 24}` };
}

const mid = (b) => ({ x: b.x + b.w / 2, y: b.y + b.h / 2 });

/** The path of one link in the wide layout: down, across, down. */
function wideRoute(from, to, boxes) {
	const b = boxes[to];
	if (from === "bus") {
		// Bare metal sits under the Formats track: go round it on the right.
		if (to === "metal") return `M${mid(b).x} ${BUS_Y}H1192V${mid(b).y}H${b.x + b.w}`;
		return `M${mid(b).x} ${BUS_Y}V${b.y}`;
	}
	const a = boxes[from];
	// K7's pack format goes down the gap beside the Mac track.
	if (from === "k7" && to === "hub") return `M${mid(a).x} ${a.y + a.h}V${BUS_Y - 14}H${b.x - 7}V${b.y - 16}H${b.x + 40}V${b.y}`;
	if (a.y === b.y) return `M${a.x + a.w} ${mid(a).y}H${b.x}`;
	const half = b.y - 16;
	return `M${mid(a).x} ${a.y + a.h}V${half}H${mid(b).x}V${b.y}`;
}

/** Phone layout: short straight links, everything else along the left spine. */
function narrowRoute(from, to, boxes) {
	const b = boxes[to];
	if (from === "bus") return `M18 ${mid(b).y}H${b.x}`;
	const a = boxes[from];
	if (a.y === b.y) return `M${a.x + a.w} ${mid(a).y}H${b.x}`;
	if (a.x === b.x && b.y - (a.y + a.h) <= 16) return `M${mid(a).x} ${a.y + a.h}V${b.y}`;
	return `M${a.x} ${mid(a).y}H18V${mid(b).y}H${b.x}`;
}

/** 0 at the top of the drawing: how late a part is drawn in. */
const step = (y, height) => Math.min(9, Math.floor((y / height) * 10));

function svg(name, layout, route) {
	const { width, height, boxes, labels, bus } = layout();
	const byId = Object.fromEntries(NODES.map((n) => [n.id, n]));
	const edges = EDGES.map(([from, to]) => {
		const d = route(from, to, boxes);
		const link = `data-from="${from}" data-to="${to}" d="${d}"`;
		const line = `<path class="s-edge d${step(boxes[to].y, height)}" pathLength="1" ${link}/>`;
		return byId[to].status === "now" ? `${line}<path class="s-flow" ${link}/>` : line;
	});
	const nodes = NODES.map((n) => {
		const b = boxes[n.id];
		const { x } = mid(b);
		const [open, close] = n.href ? [`<a href="${n.href}"`, "</a>"] : ['<g tabindex="0"', "</g>"];
		const ring = n.status === "now" ? `<rect class="s-ring" x="${b.x}" y="${b.y}" width="${b.w}" height="${b.h}" rx="12"/>` : "";
		const state = { done: "done", now: "being built", planned: "planned" }[n.status];
		return `${open} class="s-node ${n.status} d${step(b.y, height)}" data-node="${n.id}" aria-label="${escapeHtml(`${n.name}, ${n.sub}: ${state}`)}">${ring}<rect class="s-box" x="${b.x}" y="${b.y}" width="${b.w}" height="${b.h}" rx="12"/><text class="s-name" x="${x}" y="${b.y + 20}">${escapeHtml(n.name)}</text><text class="s-sub" x="${x}" y="${b.y + 36}">${escapeHtml(n.sub)}</text>${close}`;
	});
	const titles = labels.map((l) => `<text class="s-col${l.end ? " end" : ""}" x="${l.x}" y="${l.y}">${escapeHtml(l.text)}</text>`);
	return `<svg class="s-map s-${name}" viewBox="0 0 ${width} ${height}" role="group" aria-label="Map of C2O: the kernel along the top, and the tracks built on it. The same facts are listed below.">
<g class="s-edges"><path class="s-bus d1" pathLength="1" d="${bus}"/>${edges.join("")}</g>
<g>${titles.join("")}${nodes.join("")}</g>
</svg>`;
}

export function renderSchematic() {
	return `<figure class="wrap schematic">
<div class="s-window">
<div class="s-head">
<p class="s-legend"><span class="s-key done">Done</span><span class="s-key now">Being built</span><span class="s-key planned">Planned</span></p>
<button type="button" class="s-pause" aria-pressed="false">Pause motion</button>
</div>
${svg("wide", layoutWide, wideRoute)}
${svg("narrow", layoutNarrow, narrowRoute)}
</div>
<figcaption><b>Fig. 1.</b> Everything in C2O and what it hangs from. Lines follow the order each part is built in. Pick a part to light up its path; most open their page in the docs.</figcaption>
</figure>`;
}
