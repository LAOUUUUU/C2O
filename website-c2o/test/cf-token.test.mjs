// scripts/cf-token.sh, run with stand-ins for `security` and `npx`: no real
// Keychain, network or token.
import { spawnSync } from "node:child_process";
import { chmodSync, mkdtempSync, readFileSync, rmSync, writeFileSync, existsSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { afterEach, beforeEach, describe, expect, it } from "vitest";

const script = fileURLToPath(new URL("../scripts/cf-token.sh", import.meta.url));
const TOKEN = "fake-token-for-tests-0123456789abcdef";
let dir;

const fake = (name, body) => {
	writeFileSync(join(dir, name), `#!/bin/sh\n${body}\n`);
	chmodSync(join(dir, name), 0o755);
};
const run = (...args) =>
	spawnSync("sh", [script, ...args], { encoding: "utf8", env: { PATH: `${dir}:/usr/bin:/bin`, HOME: dir, USER: "tester" } });
const log = (name) => (existsSync(join(dir, name)) ? readFileSync(join(dir, name), "utf8") : "");

beforeEach(() => {
	dir = mkdtempSync(join(tmpdir(), "c2o-token-"));
	// A one-item Keychain kept in a file.
	fake(
		"security",
		`echo "$*" >> "$HOME/security.log"
case "$1" in
add-generic-password) printf '%s' '${TOKEN}' > "$HOME/item" ;;
find-generic-password) [ -f "$HOME/item" ] || exit 44; case "$*" in *-w*) cat "$HOME/item" ;; esac ;;
delete-generic-password) [ -f "$HOME/item" ] || exit 44; rm "$HOME/item" ;;
esac`,
	);
	fake("npx", `echo "$*" >> "$HOME/npx.log"; printf '%s' "$CLOUDFLARE_API_TOKEN" > "$HOME/seen-token"`);
});
afterEach(() => rmSync(dir, { recursive: true, force: true }));

describe("cf-token.sh", () => {
	it("stores the token through the Keychain prompt, never as an argument", () => {
		const result = run("set");
		expect(result.status).toBe(0);
		const add = log("security.log").split("\n").find((l) => l.startsWith("add-generic-password"));
		expect(add).toMatch(/-s c2o-cloudflare-api-token .*-w$/);
		expect(log("security.log")).not.toContain(TOKEN);
		expect(result.stdout + result.stderr).not.toContain(TOKEN);
		expect(log("npx.log")).toContain("wrangler whoami");
	});

	it("runs wrangler with the token in its environment only", () => {
		run("set");
		const result = run("wrangler", "r2", "bucket", "list");
		expect(result.status).toBe(0);
		expect(log("seen-token")).toBe(TOKEN);
		expect(log("npx.log")).toContain("--no-install wrangler r2 bucket list");
		expect(log("npx.log")).not.toContain(TOKEN);
		expect(result.stdout + result.stderr).not.toContain(TOKEN);
	});

	it.each([
		["auth", "token"],
		["auth", "token", "--json"],
		["--config", "wrangler.jsonc", "auth", "token"],
	])("refuses wrangler commands that print the token (%s %s)", (...args) => {
		run("set");
		writeFileSync(join(dir, "npx.log"), "");
		const result = run("wrangler", ...args.filter(Boolean));
		expect(result.status).not.toBe(0);
		expect(result.stderr).toContain("would print the token");
		expect(log("npx.log")).toBe("");
	});

	it("keeps wrangler's log sanitising on", () => {
		fake("npx", `printf '%s' "$WRANGLER_LOG_SANITIZE" > "$HOME/sanitize"`);
		run("set");
		spawnSync("sh", [script, "wrangler", "whoami"], {
			env: { PATH: `${dir}:/usr/bin:/bin`, HOME: dir, USER: "tester", WRANGLER_LOG_SANITIZE: "false" },
		});
		expect(log("sanitize")).toBe("true");
	});

	it("stops when the stored token is empty", () => {
		writeFileSync(join(dir, "item"), "");
		const result = run("wrangler", "whoami");
		expect(result.status).not.toBe(0);
		expect(result.stderr).toContain("empty");
		expect(log("npx.log")).toBe("");
	});

	it("says that the macOS 'password data' prompt wants the token", () => {
		const out = run("set").stdout;
		expect(out).toContain("password data");
		expect(out).toMatch(/paste the token/i);
	});

	it.each([
		["nothing", ""],
		["something too short", "abc"],
	])("keeps no entry when %s was entered", (_label, entered) => {
		fake(
			"security",
			`case "$1" in
add-generic-password) printf '%s' '${entered}' > "$HOME/item" ;;
find-generic-password) [ -f "$HOME/item" ] || exit 44; case "$*" in *-w*) cat "$HOME/item" ;; esac ;;
delete-generic-password) rm "$HOME/item" ;;
esac`,
		);
		const result = run("set");
		expect(result.status).not.toBe(0);
		expect(result.stderr).toContain("Nothing was saved");
		expect(existsSync(join(dir, "item"))).toBe(false);
		expect(log("npx.log")).toBe("");
	});

	it("stops when no token is stored", () => {
		const result = run("wrangler", "whoami");
		expect(result.status).not.toBe(0);
		expect(result.stderr).toContain("cf-token.sh set");
		expect(log("npx.log")).toBe("");
	});

	it("reports whether a token is stored without showing it", () => {
		expect(run("status").stdout).toContain("No token stored");
		run("set");
		const result = run("status");
		expect(result.stdout).toContain("A token is stored");
		expect(result.stdout).not.toContain(TOKEN);
	});

	it("removes the token", () => {
		run("set");
		expect(run("remove").status).toBe(0);
		expect(existsSync(join(dir, "item"))).toBe(false);
	});

	it.each([[], ["print"], ["run", "env"]])("shows usage for %j", (...args) => {
		const result = run(...args.flat());
		expect(result.status).toBe(2);
		expect(result.stderr).toContain("Usage");
	});
});
