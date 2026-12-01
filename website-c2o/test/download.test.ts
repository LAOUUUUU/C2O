import { env, exports } from "cloudflare:workers";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

const get = (path = "/download", init?: RequestInit) =>
	exports.default.fetch(`https://getc2o.com${path}`, init);

const image = (over: Record<string, unknown> = {}) => ({
	name: "C2O",
	version: "0.1.0",
	device: "qemu-virt",
	size: 3 * 1024 * 1024,
	sha256: "ab".repeat(32),
	key: "images/0.1.0/qemu-virt/c2o-0.1.0-qemu-virt.img",
	...over,
});
const putIndex = (images: unknown) =>
	env.OS_FILES.put("index/images.json", JSON.stringify({ schema: 1, images }));

afterEach(() => {
	vi.restoreAllMocks();
});

beforeEach(async () => {
	await env.OS_FILES.delete("index/images.json");
});

describe("/download", () => {
	it("says there are no downloads when the index is missing", async () => {
		const res = await get();
		expect(res.status).toBe(200);
		expect(res.headers.get("content-type")).toContain("text/html");
		expect(res.headers.get("cache-control")).toBe("no-cache, no-transform");
		expect(res.headers.get("etag")).toBeNull();
		expect(res.headers.get("content-security-policy")).toContain("default-src 'none'");
		const html = await res.text();
		expect(html).toContain("No downloads yet");
		expect(html).toContain("<title>");
	});

	it("says there are no downloads when the index is empty", async () => {
		await putIndex([]);
		expect(await (await get()).text()).toContain("No downloads yet");
	});

	it("lists images per device with size and sha256", async () => {
		await putIndex([
			image(),
			image({
				device: "apple-m1",
				size: 1536,
				sha256: "cd".repeat(32),
				key: "images/0.1.0/apple-m1/c2o-0.1.0-apple-m1.img",
			}),
		]);
		const html = await (await get()).text();
		expect(html).not.toContain("No downloads yet");
		expect(html).toContain("qemu-virt");
		expect(html).toContain("apple-m1");
		expect(html).toContain("3.0 MiB");
		expect(html).toContain("1.5 KiB");
		expect(html).toContain("3145728 bytes");
		expect(html).toContain("ab".repeat(32));
		expect(html).toContain("cd".repeat(32));
		expect(html).toContain('href="/dl/images/0.1.0/qemu-virt/c2o-0.1.0-qemu-virt.img"');
		expect(html.indexOf("qemu-virt")).toBeLessThan(html.indexOf("apple-m1"));
	});

	it("puts the newest version first", async () => {
		await putIndex([
			image({ version: "0.2.0", key: "images/0.2.0/qemu-virt/a.img" }),
			image({ version: "0.10.0", key: "images/0.10.0/qemu-virt/a.img" }),
		]);
		const html = await (await get()).text();
		expect(html.indexOf("0.10.0")).toBeLessThan(html.indexOf("0.2.0"));
	});

	it("puts a release above its pre-releases", async () => {
		const at = (version: string) => image({ version, key: `images/${version}/qemu-virt/a.img` });
		await putIndex([at("0.1.0-preview.2"), at("0.1.0"), at("0.1.0-preview.10"), at("0.0.9")]);
		const html = await (await get()).text();
		const order = [...html.matchAll(/<strong>C2O ([^<]+)<\/strong>/g)].map((m) => m[1]);
		expect(order).toEqual(["0.1.0", "0.1.0-preview.10", "0.1.0-preview.2", "0.0.9"]);
	});

	it("leaves out a key that can't be put in a URL", async () => {
		await putIndex([
			image({ key: "images/\ud800.img" }),
			image({ version: "9.9.9", key: "images/9.9.9/qemu-virt/ok.img" }),
		]);
		const res = await get();
		expect(res.status).toBe(200);
		expect(await res.text()).toContain("9.9.9");
	});

	it("keeps the page up when the bucket can't be read", async () => {
		vi.spyOn(env.OS_FILES, "get").mockRejectedValue(new Error("get: internal error (10001)"));
		const res = await get();
		expect(res.status).toBe(200);
		expect(await res.text()).toContain("can&#39;t be read");
	});

	it("escapes everything that comes from the index", async () => {
		await putIndex([
			image({
				name: '<script>alert("n")</script>',
				version: '"><img src=x>',
				device: "<b>dev</b>",
				key: 'images/a"onmouseover="x/b.img',
			}),
		]);
		const html = await (await get()).text();
		expect(html).not.toContain("<script>alert");
		expect(html).not.toContain("<img src=x>");
		expect(html).not.toContain("<b>dev</b>");
		expect(html).not.toContain('"onmouseover="');
		expect(html).toContain("&lt;script&gt;");
	});

	it.each([
		["a key outside images/", { key: "index/images.json" }],
		["a key with ..", { key: "images/../index/images.json" }],
		["an off-site key", { key: "https://example.com/x.img" }],
		["a bad hash", { sha256: "nope" }],
		["a negative size", { size: -1 }],
		["a text size", { size: "12" }],
		["a missing name", { name: undefined }],
	])("leaves out an entry with %s", async (_label, over) => {
		await putIndex([image(over), image({ version: "9.9.9", key: "images/9.9.9/qemu-virt/ok.img" })]);
		const html = await (await get()).text();
		expect(html).toContain("9.9.9");
		expect(html).not.toContain("0.1.0");
	});

	it.each(["not json", "[]", '{"images":5}', '{"images":[{"bad":true}]}', "null"])(
		"says the list can't be read for %s",
		async (body) => {
			await env.OS_FILES.put("index/images.json", body);
			const res = await get();
			expect(res.status).toBe(200);
			const html = await res.text();
			expect(html).toContain("can&#39;t be read");
			expect(html).not.toContain("No downloads yet");
		},
	);

	it("ignores the browser's cache validators", async () => {
		const res = await get("/download", { headers: { "if-none-match": "*" } });
		expect(res.status).toBe(200);
		expect(await res.text()).toContain("No downloads yet");
	});

	it("answers HEAD and refuses POST", async () => {
		const head = await get("/download", { method: "HEAD" });
		expect(head.status).toBe(200);
		expect(await head.text()).toBe("");
		expect((await get("/download", { method: "POST" })).status).toBe(405);
	});
});
