// The Hub API: the indexes and their detached signatures, exactly as stored.
// The Worker never signs, rewrites or re-serialises them: signing happens
// offline and the signature covers the stored bytes.
import { serveObject } from "./files";
import { fail, readOnly } from "./http";

const FILES: Record<string, string> = {
	"/api/images.json": "application/json",
	"/api/images.json.sig": "application/octet-stream",
	"/api/packs.json": "application/json",
	"/api/packs.json.sig": "application/octet-stream",
};

const notFound = () =>
	fail(404, JSON.stringify({ error: "not found" }), { "content-type": "application/json" });

export async function api(request: Request, env: Env, pathname: string): Promise<Response> {
	const contentType = FILES[pathname]; // pathname starts with /api/
	if (contentType === undefined) return notFound();
	const refused = readOnly(request);
	if (refused) return refused;

	return serveObject(request, env.OS_FILES, pathname.replace("/api/", "index/"), {
		contentType,
		cacheControl: "no-cache, no-transform",
		notFound,
	});
}
