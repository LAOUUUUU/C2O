// Headers and small responses shared by the Worker routes. `_headers` files do
// not apply to responses made by Worker code, so the same set is repeated in
// public/_headers for static assets: change both together.
// https://developers.cloudflare.com/workers/static-assets/headers/

export const SECURITY_HEADERS: Record<string, string> = {
	"content-security-policy":
		"default-src 'none'; script-src 'self'; connect-src 'self'; style-src 'self'; img-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'",
	"x-content-type-options": "nosniff",
	"referrer-policy": "no-referrer",
};

export function secure(headers: Headers): Headers {
	for (const [name, value] of Object.entries(SECURITY_HEADERS)) headers.set(name, value);
	return headers;
}

/** An error response. Never cached, so a file uploaded later is seen at once. */
export function fail(status: number, message: string, extra: Record<string, string> = {}): Response {
	const headers = secure(new Headers({ "content-type": "text/plain; charset=utf-8", "cache-control": "no-store", ...extra }));
	return new Response(`${message}\n`, { status, headers });
}

export function readOnly(request: Request): Response | null {
	if (request.method === "GET" || request.method === "HEAD") return null;
	return fail(405, "Method not allowed", { allow: "GET, HEAD" });
}
