// getc2o.com. Static pages come from public/ without running this code; the
// Worker runs for /dl/*, /api/*, /download (see run_worker_first in
// wrangler.jsonc) and for paths that match no file.
import { api } from "./api";
import { download } from "./dl";
import { downloadPage } from "./download-page";

export default {
	async fetch(request, env): Promise<Response> {
		const { pathname } = new URL(request.url);
		if (pathname.startsWith("/dl/")) return download(request, env, pathname);
		if (pathname.startsWith("/api/")) return api(request, env, pathname);
		if (pathname === "/download") return downloadPage(request, env);
		return env.ASSETS.fetch(request);
	},
} satisfies ExportedHandler<Env>;
