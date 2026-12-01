// R2 object keys accepted from a URL or an index. R2 keys are flat strings of
// at most 1024 bytes (https://developers.cloudflare.com/r2/api/error-codes/),
// so ".." can't escape anything, but we refuse it and other odd shapes anyway.

export function isSafeKey(key: string): boolean {
	if (key === "" || new TextEncoder().encode(key).length > 1024) return false;
	if (key.includes("..") || key.includes("\\") || key.includes("//") || key.startsWith("/")) return false;
	// A lone surrogate is not valid UTF-8 and can't be put in a URL.
	if (!key.isWellFormed()) return false;
	// Control characters.
	return !/[\u0000-\u001f\u007f]/.test(key);
}
