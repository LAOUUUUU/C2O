// Worker tests: run inside workerd with a local R2 (nothing leaves the machine).
// https://developers.cloudflare.com/workers/testing/vitest-integration/
import { cloudflareTest } from "@cloudflare/vitest-plugin";
import { defineConfig } from "vitest/config";

export default defineConfig({
	plugins: [
		cloudflareTest({
			remoteBindings: false,
			wrangler: { configPath: "./wrangler.jsonc" },
		}),
	],
	test: { include: ["test/**/*.test.ts"] },
});
