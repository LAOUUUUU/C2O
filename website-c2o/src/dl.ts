// GET /dl/<key>: stream a file from R2. No listing: only exact keys answer.
import { serveObject } from "./files";
import { fail, readOnly } from "./http";
import { isSafeKey } from "./keys";

const TYPES: Record<string, string> = {
	iso: "application/x-iso9660-image",
	zip: "application/zip",
	json: "application/json",
	img: "application/octet-stream",
	c2pack: "application/octet-stream",
	sig: "application/octet-stream",
};

const IMMUTABLE = "public, max-age=31536000, immutable, no-transform";
const REVALIDATE = "no-cache, no-transform";

const notFound = () => fail(404, "Not found");

export async function download(request: Request, env: Env, pathname: string): Promise<Response> {
	const refused = readOnly(request);
	if (refused) return refused;

	let key: string;
	try {
		key = decodeURIComponent(pathname.slice("/dl/".length));
	} catch {
		return fail(400, "Bad request");
	}
	if (key === "") return notFound();
	if (!isSafeKey(key)) return fail(400, "Bad request");

	const name = key.slice(key.lastIndexOf("/") + 1);
	const extension = name.slice(name.lastIndexOf(".") + 1).toLowerCase();
	// Files under a version number never change; anything else may.
	const versioned = key.startsWith("images/") || key.startsWith("packs/");

	return serveObject(request, env.OS_FILES, key, {
		// By extension only: stored metadata can't turn a download into a page.
		contentType: (Object.hasOwn(TYPES, extension) && TYPES[extension]) || "application/octet-stream",
		cacheControl: versioned ? IMMUTABLE : REVALIDATE,
		filename: name.replace(/[^A-Za-z0-9._+-]/g, "_") || "download",
		ranges: true,
		notFound,
	});
}
