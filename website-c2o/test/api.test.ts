import { env, exports } from "cloudflare:workers";
import { beforeEach, describe, expect, it } from "vitest";

const get = (path: string, init?: RequestInit) =>
	exports.default.fetch(`https://getc2o.com${path}`, init);

// Odd spacing and a trailing newline: the bytes must come back untouched,
// because the signature covers them.
const IMAGES = '{ "schema":1,\n\t"images" : [] }\n';
const SIG = new Uint8Array([0, 255, 10, 13, 128, 1]);

beforeEach(async () => {
	const listed = await env.OS_FILES.list();
	if (listed.objects.length) await env.OS_FILES.delete(listed.objects.map((o) => o.key));
});

describe("index passthrough", () => {
	it.each(["images", "packs"])("returns index/%s.json byte for byte", async (name) => {
		await env.OS_FILES.put(`index/${name}.json`, IMAGES);
		const res = await get(`/api/${name}.json`);
		expect(res.status).toBe(200);
		expect(res.headers.get("content-type")).toBe("application/json");
		expect(res.headers.get("cache-control")).toBe("no-cache, no-transform");
		expect(res.headers.get("etag")).toBeTruthy();
		expect(res.headers.get("content-length")).toBe(String(IMAGES.length));
		expect(await res.text()).toBe(IMAGES);
	});

	it.each(["images", "packs"])("returns the %s signature byte for byte", async (name) => {
		await env.OS_FILES.put(`index/${name}.json.sig`, SIG);
		const res = await get(`/api/${name}.json.sig`);
		expect(res.status).toBe(200);
		expect(res.headers.get("content-type")).toBe("application/octet-stream");
		expect(new Uint8Array(await res.arrayBuffer())).toEqual(SIG);
	});

	it("does not make up a signature", async () => {
		await env.OS_FILES.put("index/images.json", IMAGES);
		const res = await get("/api/images.json.sig");
		expect(res.status).toBe(404);
	});

	it("passes a broken index through unchanged", async () => {
		await env.OS_FILES.put("index/images.json", "not json");
		expect(await (await get("/api/images.json")).text()).toBe("not json");
	});

	it("revalidates with the ETag", async () => {
		await env.OS_FILES.put("index/images.json", IMAGES);
		const first = await get("/api/images.json");
		await first.arrayBuffer();
		const res = await get("/api/images.json", {
			headers: { "if-none-match": first.headers.get("etag")! },
		});
		expect(res.status).toBe(304);
	});

	it("answers HEAD", async () => {
		await env.OS_FILES.put("index/images.json", IMAGES);
		const res = await get("/api/images.json", { method: "HEAD" });
		expect(res.status).toBe(200);
		expect(res.headers.get("content-length")).toBe(String(IMAGES.length));
		expect(await res.text()).toBe("");
	});

	it.each(["/api/images.json", "/api/packs.json", "/api/packs.json.sig"])(
		"404s %s when the bucket has no index",
		async (path) => {
			const res = await get(path);
			expect(res.status).toBe(404);
			expect(res.headers.get("cache-control")).toBe("no-store");
			expect(await res.json()).toEqual({ error: "not found" });
		},
	);

	it.each([
		"/api/",
		"/api/secret.json",
		"/api/images",
		"/api/images.json/extra",
		"/api/..%2findex/images.json",
	])("404s the unknown path %s", async (path) => {
		await env.OS_FILES.put("index/secret.json", "secret");
		const res = await get(path);
		expect(res.status).toBe(404);
		expect(await res.text()).not.toContain("secret");
	});

	it("is read-only", async () => {
		const res = await get("/api/images.json", { method: "POST", body: "x" });
		expect(res.status).toBe(405);
		expect(await env.OS_FILES.head("index/images.json")).toBeNull();
	});
});
