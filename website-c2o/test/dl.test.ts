import { env, exports } from "cloudflare:workers";
import { beforeAll, describe, expect, it } from "vitest";

const KEY = "images/0.1.0/qemu-virt/c2o-0.1.0-qemu-virt.img";
const PACK = "packs/windows-support/1.0.0/windows-support-1.0.0-arm64.c2pack";
const BODY = "0123456789abcdefghij"; // 20 bytes

const get = (path: string, init?: RequestInit) =>
	exports.default.fetch(`https://getc2o.com${path}`, init);

let etag = "";

beforeAll(async () => {
	const put = await env.OS_FILES.put(KEY, BODY);
	etag = put!.httpEtag;
	await env.OS_FILES.put(PACK, "pack");
	await env.OS_FILES.put("index/images.json", "{}");
	await env.OS_FILES.put("images/0.1.0/utm-apple-silicon/a.utm.zip", "zip");
	await env.OS_FILES.put("images/0.1.0/qemu-virt/a.iso", "iso");
	await env.OS_FILES.put("images/empty", "");
	await env.OS_FILES.put("odd/page.html", "<script>1</script>", {
		httpMetadata: { contentType: "text/html" },
	});
});

describe("GET /dl/<key>", () => {
	it("streams the whole file with its headers", async () => {
		const res = await get(`/dl/${KEY}`);
		expect(res.status).toBe(200);
		expect(await res.text()).toBe(BODY);
		expect(res.headers.get("content-type")).toBe("application/octet-stream");
		expect(res.headers.get("content-length")).toBe("20");
		expect(res.headers.get("etag")).toBe(etag);
		expect(res.headers.get("accept-ranges")).toBe("bytes");
		expect(res.headers.get("content-disposition")).toBe(
			'attachment; filename="c2o-0.1.0-qemu-virt.img"',
		);
		expect(res.headers.get("x-content-type-options")).toBe("nosniff");
	});

	it("marks versioned files immutable", async () => {
		for (const key of [KEY, PACK]) {
			const res = await get(`/dl/${key}`);
			await res.arrayBuffer();
			expect(res.headers.get("cache-control")).toBe(
				"public, max-age=31536000, immutable, no-transform",
			);
		}
	});

	it("does not mark other keys immutable", async () => {
		const res = await get("/dl/index/images.json");
		await res.arrayBuffer();
		expect(res.headers.get("cache-control")).toBe("no-cache, no-transform");
	});

	it.each([
		["images/0.1.0/utm-apple-silicon/a.utm.zip", "application/zip"],
		["images/0.1.0/qemu-virt/a.iso", "application/x-iso9660-image"],
		["index/images.json", "application/json"],
		[PACK, "application/octet-stream"],
	])("sets the Content-Type of %s", async (key, type) => {
		const res = await get(`/dl/${key}`);
		await res.arrayBuffer();
		expect(res.headers.get("content-type")).toBe(type);
	});

	it("decodes percent-encoded keys", async () => {
		await env.OS_FILES.put("odd/a b.img", "x");
		const res = await get("/dl/odd/a%20b.img");
		expect(res.status).toBe(200);
		expect(await res.text()).toBe("x");
	});

	it("answers HEAD with the headers and no body", async () => {
		const res = await get(`/dl/${KEY}`, { method: "HEAD" });
		expect(res.status).toBe(200);
		expect(res.headers.get("content-length")).toBe("20");
		expect(res.headers.get("etag")).toBe(etag);
		expect(await res.text()).toBe("");
	});

	it("refuses other methods", async () => {
		for (const method of ["POST", "PUT", "DELETE"]) {
			const res = await get(`/dl/${KEY}`, { method });
			expect(res.status).toBe(405);
			expect(res.headers.get("allow")).toBe("GET, HEAD");
		}
		expect(await env.OS_FILES.head(KEY)).not.toBeNull();
	});
});

describe("range requests", () => {
	it.each([
		["bytes=0-4", "01234", "bytes 0-4/20"],
		["bytes=5-9", "56789", "bytes 5-9/20"],
		["bytes=15-", "fghij", "bytes 15-19/20"],
		["bytes=-3", "hij", "bytes 17-19/20"],
		["bytes=18-999", "ij", "bytes 18-19/20"],
		["bytes=-999", BODY, "bytes 0-19/20"],
		["bytes=0-", BODY, "bytes 0-19/20"],
		["bytes=19-19", "j", "bytes 19-19/20"],
	])("serves %s as 206", async (range, body, contentRange) => {
		const res = await get(`/dl/${KEY}`, { headers: { range } });
		expect(res.status).toBe(206);
		expect(await res.text()).toBe(body);
		expect(res.headers.get("content-range")).toBe(contentRange);
		expect(res.headers.get("content-length")).toBe(String(body.length));
		expect(res.headers.get("etag")).toBe(etag);
	});

	it.each(["bytes=20-", "bytes=100-200", "bytes=-0"])(
		"answers 416 for %s",
		async (range) => {
			const res = await get(`/dl/${KEY}`, { headers: { range } });
			expect(res.status).toBe(416);
			expect(res.headers.get("content-range")).toBe("bytes */20");
			expect(res.headers.get("cache-control")).toBe("no-store");
		},
	);

	it("answers 416 for any range of an empty file", async () => {
		const res = await get("/dl/images/empty", { headers: { range: "bytes=0-" } });
		expect(res.status).toBe(416);
		expect(res.headers.get("content-range")).toBe("bytes */0");
	});

	it.each(["bytes=0-1,4-5", "bytes=5-2", "items=0-1", "bytes=abc", "bytes=-"])(
		"ignores %s and serves the whole file",
		async (range) => {
			const res = await get(`/dl/${KEY}`, { headers: { range } });
			expect(res.status).toBe(200);
			expect(await res.text()).toBe(BODY);
			expect(res.headers.get("content-range")).toBeNull();
		},
	);

	const huge = "9".repeat(400);

	it.each([`bytes=${huge}-${huge}`, `bytes=${huge}-`, "bytes=99999999999999999999-"])(
		"answers 416 to a start too big to count (%#)",
		async (range) => {
			const res = await get(`/dl/${KEY}`, { headers: { range } });
			expect(res.status).toBe(416);
		},
	);

	it.each([`bytes=0-${huge}`, `bytes=-${huge}`, "bytes=0-99999999999999999999"])(
		"serves the whole file for an end too big to count (%#)",
		async (range) => {
			const res = await get(`/dl/${KEY}`, { headers: { range } });
			expect(res.status).toBe(206);
			expect(res.headers.get("content-range")).toBe("bytes 0-19/20");
			expect(await res.text()).toBe(BODY);
		},
	);

	it("404s a range request for a missing key", async () => {
		const res = await get("/dl/images/nope.img", { headers: { range: "bytes=0-1" } });
		expect(res.status).toBe(404);
	});

	it("honours If-Range when the ETag matches", async () => {
		const res = await get(`/dl/${KEY}`, {
			headers: { range: "bytes=10-", "if-range": etag },
		});
		expect(res.status).toBe(206);
		expect(await res.text()).toBe("abcdefghij");
	});

	it("ignores a stale If-Range even when the range is past the end", async () => {
		const res = await get(`/dl/${KEY}`, {
			headers: { range: "bytes=100-", "if-range": '"stale"' },
		});
		expect(res.status).toBe(200);
		expect(await res.text()).toBe(BODY);
	});

	it.each(['"stale"', "Mon, 30 Nov 2026 00:00:00 GMT"])(
		"sends the whole file when If-Range is %s",
		async (value) => {
			const res = await get(`/dl/${KEY}`, {
				headers: { range: "bytes=10-", "if-range": value },
			});
			expect(res.status).toBe(200);
			expect(await res.text()).toBe(BODY);
		},
	);
});

describe("conditional requests", () => {
	it.each(["GET", "HEAD"])("answers 304 to a matching If-None-Match (%s)", async (method) => {
		const res = await get(`/dl/${KEY}`, { method, headers: { "if-none-match": etag } });
		expect(res.status).toBe(304);
		expect(res.headers.get("etag")).toBe(etag);
		expect(await res.text()).toBe("");
	});

	it("sends the file when If-None-Match differs", async () => {
		const res = await get(`/dl/${KEY}`, { headers: { "if-none-match": '"old"' } });
		expect(res.status).toBe(200);
		expect(await res.text()).toBe(BODY);
	});

	it.each(["GET", "HEAD"])("answers 412 when If-Match fails (%s)", async (method) => {
		const res = await get(`/dl/${KEY}`, { method, headers: { "if-match": '"old"' } });
		expect(res.status).toBe(412);
	});
});

describe("condition edge cases", () => {
	it("applies conditions before refusing a range", async () => {
		const fresh = await get(`/dl/${KEY}`, { headers: { range: "bytes=100-", "if-none-match": etag } });
		expect(fresh.status).toBe(304);
		const stale = await get(`/dl/${KEY}`, { headers: { range: "bytes=100-", "if-match": '"old"' } });
		expect(stale.status).toBe(412);
	});

	it.each(["0", "2099", "tomorrow"])("ignores the invalid date %s", async (date) => {
		for (const name of ["if-modified-since", "if-unmodified-since"]) {
			const res = await get(`/dl/${KEY}`, { headers: { [name]: date } });
			expect(res.status, name).toBe(200);
			await res.arrayBuffer();
		}
	});

	it("honours real HTTP dates", async () => {
		const later = "Fri, 01 Jan 2100 00:00:00 GMT";
		const earlier = "Sat, 01 Jan 2000 00:00:00 GMT";
		expect((await get(`/dl/${KEY}`, { headers: { "if-modified-since": later } })).status).toBe(304);
		expect((await get(`/dl/${KEY}`, { headers: { "if-unmodified-since": earlier } })).status).toBe(412);
	});

	it("needs a strong match for If-Match, a weak one for If-None-Match", async () => {
		const weak = `W/${etag}`;
		expect((await get(`/dl/${KEY}`, { headers: { "if-match": weak } })).status).toBe(412);
		expect((await get(`/dl/${KEY}`, { headers: { "if-none-match": weak } })).status).toBe(304);
	});

	it("does not take a Content-Type from an extension like .constructor", async () => {
		await env.OS_FILES.put("odd/a.constructor", "x");
		const res = await get("/dl/odd/a.constructor");
		await res.arrayBuffer();
		expect(res.headers.get("content-type")).toBe("application/octet-stream");
	});
});

describe("missing keys and bad keys", () => {
	it.each(["/dl/images/nope.img", "/dl/", "/dl", "/dl/images/", "/dl/images", "/dl/packs/windows-support/"])(
		"404s %s without listing anything",
		async (path) => {
			const res = await get(path);
			expect(res.status).toBe(404);
			const text = await res.text();
			expect(text).not.toContain("c2o-0.1.0");
			expect(text).not.toContain("c2pack");
		},
	);

	it("never lets a 404 be cached", async () => {
		const res = await get("/dl/images/nope.img");
		expect(res.headers.get("cache-control")).toBe("no-store");
	});

	it.each([
		"/dl/..%2findex/images.json",
		"/dl/images/%2e%2e%2f%2e%2e%2findex/images.json",
		"/dl/images%2F..%2Findex/images.json",
		"/dl/images/a..b",
		"/dl/images/%2E%2E%5Cindex",
		"/dl/images%5Cfile",
		"/dl/%2Fetc/passwd",
		"/dl//images/x",
		"/dl/images//x",
		"/dl/images/x%00",
		"/dl/images/x%0a",
		"/dl/%",
		"/dl/%ff",
		`/dl/${"a".repeat(1025)}`,
	])("rejects %s", async (path) => {
		const res = await get(path);
		expect(res.status).toBe(400);
		expect(res.headers.get("cache-control")).toBe("no-store");
	});

	it("rejects '..' even when such an object exists", async () => {
		await env.OS_FILES.put("odd/x..y", "secret");
		const res = await get("/dl/odd/x..y");
		expect(res.status).toBe(400);
		expect(await res.text()).not.toContain("secret");
	});

	it("serves stored files only as downloads, never as a page", async () => {
		const res = await get("/dl/odd/page.html");
		await res.arrayBuffer();
		expect(res.headers.get("content-disposition")).toMatch(/^attachment/);
		expect(res.headers.get("content-type")).toBe("application/octet-stream");
		expect(res.headers.get("content-security-policy")).toContain("default-src 'none'");
	});
});
