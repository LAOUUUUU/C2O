// Asset-first routing as deployed: exports.default.fetch() skips it, so this
// uses wrangler's test harness.
// https://developers.cloudflare.com/workers/testing/test-harness/get-started/
import { createTestHarness } from "wrangler";
import { afterAll, beforeAll, describe, expect, it } from "vitest";

const server = createTestHarness({ workers: [{ configPath: "./wrangler.jsonc" }] });
// What a browser sends when a link is clicked.
const NAVIGATE = { headers: { "sec-fetch-mode": "navigate", accept: "text/html" } };

beforeAll(async () => {
	await server.listen();
	const env = await server.getWorker().getEnv();
	await env.OS_FILES.put("images/0.1.0/qemu-virt/a.img", "image-bytes");
});
afterAll(async () => {
	await server.close();
});

describe("routing", () => {
	it.each(["/", "/hub", "/download", "/compatibility", "/roadmap", "/panic", "/docs/", "/docs/roadmap"])(
		"serves %s",
		async (path) => {
			const res = await server.fetch(path, NAVIGATE);
			expect(res.status).toBe(200);
			expect(res.headers.get("content-type")).toContain("text/html");
			expect(res.headers.get("content-security-policy")).toContain("default-src 'none'");
			expect(res.headers.get("x-content-type-options")).toBe("nosniff");
		},
	);

	// "no-transform" tells Cloudflare not to add scripts to the pages
	// (https://developers.cloudflare.com/web-analytics/get-started/).
	it.each(["/", "/hub", "/download", "/panic", "/docs/state", "/nope"])("forbids changing %s on the way", async (path) => {
		const res = await server.fetch(path, NAVIGATE);
		expect(res.headers.get("cache-control")).toContain("no-transform");
	});

	it("reaches the Worker when a browser opens a download link", async () => {
		const res = await server.fetch("/dl/images/0.1.0/qemu-virt/a.img", NAVIGATE);
		expect(res.status).toBe(200);
		expect(await res.text()).toBe("image-bytes");
	});

	it("reaches the Worker when a browser opens an API URL", async () => {
		const res = await server.fetch("/api/images.json", NAVIGATE);
		expect(res.status).toBe(404);
		expect(await res.json()).toEqual({ error: "not found" });
	});

	it("renders the download page from R2", async () => {
		const res = await server.fetch("/download", NAVIGATE);
		expect(await res.text()).toContain("No downloads yet");
	});

	it.each(["/nope", "/docs/nope", "/assets/nope.png"])("shows the 404 page for %s", async (path) => {
		const res = await server.fetch(path, NAVIGATE);
		expect(res.status).toBe(404);
		expect(await res.text()).toContain("Page not found");
	});

	it("404s an unknown path for a non-browser client too", async () => {
		const res = await server.fetch("/nope");
		expect(res.status).toBe(404);
	});

	it.each([
		["/robots.txt", "text/plain"],
		["/sitemap.xml", "xml"],
		["/assets/logo.svg", "image/svg+xml"],
		["/assets/style.css", "text/css"],
		["/assets/og.png", "image/png"],
		["/assets/c2o-mark.svg", "image/svg+xml"],
		["/favicon.ico", "image/"],
		["/assets/apple-touch-icon.png", "image/png"],
		["/assets/site.js", "javascript"],
		["/assets/search.mjs", "javascript"],
		["/assets/panic.mjs", "javascript"],
		["/search.json", "application/json"],
	])("serves %s", async (path, type) => {
		const res = await server.fetch(path);
		expect(res.status).toBe(200);
		expect(res.headers.get("content-type")).toContain(type);
	});

	it("does not publish the _headers file", async () => {
		expect((await server.fetch("/_headers")).status).toBe(404);
	});
});
