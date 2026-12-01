// /download: the static template public/download.html with the image list from
// index/images.json filled in at request time. The signature is not checked
// here; verifying it is the installer's and the Hub's job (planned).
import { fail, readOnly, secure } from "./http";
import { isSafeKey } from "./keys";

interface Image {
	name: string;
	version: string;
	device: string;
	size: number;
	sha256: string;
	key: string;
}

/** Display order. Other devices in the index are listed after these. */
const DEVICES: Record<string, string> = {
	"qemu-virt": "QEMU virt",
	"utm-apple-silicon": "UTM on Apple Silicon",
	"apple-m1": "Apple M1",
	"apple-m2": "Apple M2",
	"apple-m3": "Apple M3",
};

function isImage(value: unknown): value is Image {
	if (typeof value !== "object" || value === null) return false;
	const entry = value as Record<string, unknown>;
	const text = (field: string) => typeof entry[field] === "string" && entry[field] !== "";
	return (
		["name", "version", "device", "sha256", "key"].every(text) &&
		Number.isSafeInteger(entry.size) &&
		(entry.size as number) > 0 &&
		/^[0-9a-f]{64}$/i.test(entry.sha256 as string) &&
		(entry.key as string).startsWith("images/") &&
		isSafeKey(entry.key as string)
	);
}

/** The usable entries, or null if the index can't be read. */
function readIndex(body: string): Image[] | null {
	let images: unknown;
	try {
		images = (JSON.parse(body) as { images?: unknown } | null)?.images;
	} catch {
		return null;
	}
	if (!Array.isArray(images)) return null;
	const usable = images.filter(isImage);
	return images.length > 0 && usable.length === 0 ? null : usable;
}

const ENTITIES: Record<string, string> = { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" };
const escape = (text: string) => text.replace(/[&<>"']/g, (c) => ENTITIES[c]!);

function formatSize(bytes: number): string {
	const units = ["KiB", "MiB", "GiB", "TiB"];
	if (bytes < 1024) return `${bytes} bytes`;
	const power = Math.min(units.length, Math.floor(Math.log2(bytes) / 10));
	return `${(bytes / 1024 ** power).toFixed(1)} ${units[power - 1]}`;
}

/** Highest version first; a release comes before its pre-releases ("1.0-rc"). */
function newestFirst(a: Image, b: Image): number {
	const compare = (x: string, y: string) => y.localeCompare(x, "en", { numeric: true });
	const split = (version: string) => {
		const dash = version.indexOf("-");
		return dash < 0 ? [version, ""] : [version.slice(0, dash), version.slice(dash + 1)];
	};
	const [coreA, preA] = split(a.version) as [string, string];
	const [coreB, preB] = split(b.version) as [string, string];
	if (coreA !== coreB) return compare(coreA, coreB);
	if ((preA === "") !== (preB === "")) return preA === "" ? -1 : 1;
	return compare(preA, preB);
}

function row(image: Image): string {
	const href = `/dl/${image.key.split("/").map(encodeURIComponent).join("/")}`;
	const file = image.key.slice(image.key.lastIndexOf("/") + 1);
	return `<li class="file">
<p class="file-name"><strong>${escape(image.name)} ${escape(image.version)}</strong>
<span>${formatSize(image.size)} (${image.size} bytes)</span></p>
<p><a href="${escape(href)}">${escape(file)}</a></p>
<p class="hash"><span>sha256</span> <code>${image.sha256.toLowerCase()}</code></p>
</li>`;
}

const notice = (title: string, text: string) =>
	`<div class="notice"><p class="notice-title">${title}</p><p>${text}</p></div>`;

export function renderImages(images: Image[] | null): string {
	if (images === null) {
		return notice(
			"The download list can&#39;t be read",
			"The image index on the server is not in the expected form. Try again later.",
		);
	}
	if (images.length === 0) {
		return notice("No downloads yet", "No C2O image has been published. This page will list them when one is.");
	}
	const known = Object.keys(DEVICES);
	const others = [...new Set(images.map((i) => i.device).filter((d) => !known.includes(d)))].sort();
	return [...known, ...others]
		.map((device) => {
			const files = images.filter((i) => i.device === device).sort(newestFirst);
			if (files.length === 0) return "";
			const title = Object.hasOwn(DEVICES, device) ? DEVICES[device]! : device;
			return `<section class="device">
<h2>${escape(title)}</h2>
<p class="device-id"><code>${escape(device)}</code></p>
<ul class="files">
${files.map(row).join("\n")}
</ul>
</section>`;
		})
		.join("\n");
}

export async function downloadPage(request: Request, env: Env): Promise<Response> {
	const refused = readOnly(request);
	if (refused) return refused;

	// A fresh request: the browser's validators describe the filled page, not
	// the template.
	const template = await env.ASSETS.fetch(new URL("/download", request.url));
	if (!template.ok) return fail(500, "Download page template is missing");

	let images: Image[] | null;
	try {
		const index = await env.OS_FILES.get("index/images.json");
		images = index === null ? [] : readIndex(await index.text());
	} catch (error) {
		console.error("download page: reading the index failed", error);
		images = null;
	}
	const list = renderImages(images);

	const headers = secure(new Headers({ "content-type": "text/html; charset=utf-8", "cache-control": "no-cache, no-transform" }));
	const page = new HTMLRewriter()
		.on("#downloads", {
			element(element) {
				element.setInnerContent(list, { html: true });
			},
		})
		.transform(new Response(template.body, { headers }));
	if (request.method === "HEAD") {
		await page.body?.cancel();
		return new Response(null, { headers });
	}
	return page;
}
