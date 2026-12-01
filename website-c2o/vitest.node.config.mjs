// Plain Node tests: asset routing (createTestHarness) and the build script.
import { defineConfig } from "vitest/config";

export default defineConfig({
	test: { include: ["test/**/*.test.mjs"], testTimeout: 30000, hookTimeout: 60000 },
});
