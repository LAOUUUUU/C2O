// Serving one R2 object: ETag conditions, single byte ranges and HEAD.
// R2 API: https://developers.cloudflare.com/r2/api/workers/workers-api-reference/
// Range example: https://developers.cloudflare.com/r2/api/workers/workers-api-usage/
import { fail, secure } from "./http";

export interface ServeOptions {
	contentType: string;
	cacheControl: string;
	/** Present for downloads: the browser saves the file instead of showing it. */
	filename?: string;
	/** Answer byte ranges. Off for the small index files. */
	ranges?: boolean;
	notFound: () => Response;
}

/**
 * One `bytes=` range, "none" if the header should be ignored (missing,
 * malformed, several ranges), or "unsatisfiable" for a zero-length suffix or a
 * start too big to count.
 */
function parseRange(header: string | null): R2Range | "none" | "unsatisfiable" {
	const match = header?.match(/^bytes=(\d*)-(\d*)$/);
	if (!match) return "none";
	const [, first, last] = match;
	// Digits alone can still be too big for a number: cap them.
	const number = (digits: string) => Math.min(Number(digits), Number.MAX_SAFE_INTEGER - 1);
	if (first === "") {
		if (last === "") return "none";
		const suffix = number(last!);
		return suffix === 0 ? "unsatisfiable" : { suffix };
	}
	const offset = number(first!);
	const end = last === "" ? undefined : number(last!);
	if (end !== undefined && end < offset) return "none";
	if (!Number.isSafeInteger(Number(first))) return "unsatisfiable";
	return end === undefined ? { offset } : { offset, length: end - offset + 1 };
}

function headersFor(object: R2Object, options: ServeOptions): Headers {
	const headers = secure(new Headers());
	headers.set("content-type", options.contentType);
	headers.set("cache-control", options.cacheControl);
	headers.set("etag", object.httpEtag);
	headers.set("last-modified", object.uploaded.toUTCString());
	if (options.ranges) headers.set("accept-ranges", "bytes");
	if (options.filename) headers.set("content-disposition", `attachment; filename="${options.filename}"`);
	return headers;
}

/** Is `etag` in the list? A weak ("W/") tag counts only for a weak comparison. */
const listed = (header: string, etag: string, weak: boolean) =>
	header.trim() === "*" ||
	header.split(",").some((tag) => (weak ? tag.trim().replace(/^W\//, "") : tag.trim()) === etag);

/** An HTTP date ("Sun, 06 Nov 1994 08:49:37 GMT") in ms, else NaN: ignored. */
const httpDate = (value: string | null) =>
	/^[A-Z][a-z]{2}, \d{2} [A-Z][a-z]{2} \d{4} \d{2}:\d{2}:\d{2} GMT$/.test(value ?? "") ? Date.parse(value!) : NaN;

/** The answer to a request whose conditions say "don't send the body", or null. */
function precondition(request: Request, object: R2Object): number | null {
	const ifMatch = request.headers.get("if-match");
	const unmodifiedSince = httpDate(request.headers.get("if-unmodified-since"));
	// HTTP dates have whole seconds.
	const uploaded = Math.floor(object.uploaded.getTime() / 1000) * 1000;
	if (ifMatch !== null ? !listed(ifMatch, object.httpEtag, false) : uploaded > unmodifiedSince) return 412;

	const ifNoneMatch = request.headers.get("if-none-match");
	if (ifNoneMatch !== null) return listed(ifNoneMatch, object.httpEtag, true) ? 304 : null;
	return uploaded <= httpDate(request.headers.get("if-modified-since")) ? 304 : null;
}

function unchanged(status: number, object: R2Object, options: ServeOptions): Response {
	if (status === 412) return fail(412, "Precondition failed");
	return new Response(null, { status, headers: headersFor(object, options) });
}

async function unsatisfiable(request: Request, bucket: R2Bucket, key: string, options: ServeOptions): Promise<Response> {
	const head = await bucket.head(key);
	if (head === null) return options.notFound();
	// Conditions come before the range.
	const status = precondition(request, head);
	if (status !== null) return unchanged(status, head, options);
	return fail(416, "Range not satisfiable", { "content-range": `bytes */${head.size}` });
}

export async function serveObject(
	request: Request,
	bucket: R2Bucket,
	key: string,
	options: ServeOptions,
): Promise<Response> {
	if (request.method === "HEAD") {
		const head = await bucket.head(key);
		if (head === null) return options.notFound();
		const status = precondition(request, head);
		if (status !== null) return unchanged(status, head, options);
		const headers = headersFor(head, options);
		headers.set("content-length", String(head.size));
		return new Response(null, { headers });
	}

	let range = options.ranges ? parseRange(request.headers.get("range")) : "none";
	// If-Range: only resume when the file is still the one the client has part
	// of. R2 does not handle this header, so check it here. A date never matches.
	const ifRange = request.headers.get("if-range");
	if (range !== "none" && ifRange !== null) {
		const head = await bucket.head(key);
		if (head === null) return options.notFound();
		if (head.httpEtag !== ifRange) range = "none";
	}
	if (range === "unsatisfiable") return unsatisfiable(request, bucket, key, options);

	let object: R2ObjectBody | R2Object | null;
	try {
		object = await bucket.get(key, { range: range === "none" ? undefined : range });
	} catch (error) {
		// 10039 = InvalidRange (https://developers.cloudflare.com/r2/api/error-codes/)
		if (error instanceof Error && error.message.endsWith("(10039)")) return unsatisfiable(request, bucket, key, options);
		throw error;
	}
	if (object === null) return options.notFound();
	if (range !== "none" && ifRange !== null && object.httpEtag !== ifRange) {
		// Replaced between the check above and this read: send the new file whole.
		if ("body" in object) await object.body.cancel();
		range = "none";
		object = await bucket.get(key);
		if (object === null) return options.notFound();
	}

	const status = precondition(request, object);
	if (status !== null) {
		if ("body" in object) await object.body.cancel();
		return unchanged(status, object, options);
	}
	if (!("body" in object)) throw new Error("R2 returned no body for an unconditional get");

	const headers = headersFor(object, options);
	if (range === "none") {
		headers.set("content-length", String(object.size));
		return new Response(object.body, { headers });
	}
	const { size } = object;
	const offset = "suffix" in range ? Math.max(0, size - range.suffix) : (range.offset ?? 0);
	if (offset >= size) {
		await object.body.cancel();
		return unsatisfiable(request, bucket, key, options);
	}
	const wanted = "suffix" in range ? size - offset : (range.length ?? size - offset);
	const end = Math.min(size, offset + wanted) - 1;
	headers.set("content-range", `bytes ${offset}-${end}/${size}`);
	headers.set("content-length", String(end - offset + 1));
	return new Response(object.body, { status: 206, headers });
}
