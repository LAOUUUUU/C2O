// getc2o.com/panic: reads a C2O kernel panic report out of the link's
// fragment, in the browser. The format is docs/modules/panic.md ("The URL
// format", version 1); tools/panic-decode.py is the reference decoder.
//
// The fragment never leaves the browser: this file sends nothing, stores
// nothing and writes text only (textContent), because anyone can make a link
// with any data in it. Every limit below comes from the spec's "Decoding
// untrusted input". Our own code, no dependencies. site.js loads it on /panic.

export class PanicError extends Error {}
const fail = (message) => {
	throw new PanicError(message);
};

export const LIMITS = { digits: 8000, record: 64 * 1024, ulebBytes: 10 };

// ---------------------------------------------------------------------------
// 1-2. The link and its digits

const SITE = "https://getc2o.com/panic#";

const LINK_IN_TEXT = /https?:\/\/getc2o\.com\/panic#1\.[\d\s]*/i;

/**
 * "#1.<digits>", "1.<digits>" or the whole URL -> { format, digits }. Text
 * that only contains the link somewhere (the kernel's "c2o: panic url: ..."
 * line, or a pasted serial log where the link may wrap) is searched for it.
 */
function splitLink(input) {
	let text = String(input ?? "").trim();
	const found = LINK_IN_TEXT.exec(text);
	if (found && found.index > 0) text = found[0].trim();
	if (/^[a-z][a-z0-9+.-]*:/i.test(text) || text.startsWith("getc2o.com")) {
		const at = text.indexOf("#");
		const base = (at < 0 ? text : text.slice(0, at)).replace(/^https?:\/\//i, "").replace(/\/$/, "");
		if (base.toLowerCase() !== "getc2o.com/panic") fail("This isn't a getc2o.com panic link.");
		text = at < 0 ? "" : text.slice(at);
	}
	if (text.startsWith("#")) text = text.slice(1);
	if (text === "") fail("There is no report in this link.");
	const dot = text.indexOf(".");
	if (dot < 0) fail("This link doesn't have the panic report format (a number, a dot, then digits).");
	const format = text.slice(0, dot);
	if (format !== "1") {
		if (/^\d{1,6}$/.test(format)) fail(`This report uses format ${format}; this page reads format 1. A newer page may read it.`);
		fail("This link doesn't have the panic report format (a number, a dot, then digits).");
	}
	// Links copied from a serial console may be wrapped.
	const digits = text.slice(dot + 1).replace(/\s+/g, "");
	if (digits === "") fail("The link has no data after “1.”.");
	return { format: 1, digits };
}

const digitsFor = (bits) => (bits <= 3 ? 1 : bits <= 6 ? 2 : bits <= 9 ? 3 : 4);

/** 13 bits per 4 digits, big-endian; the last group has 1-4 digits for 1-13 bits. */
export function digitsToBytes(digits) {
	if (digits.length > LIMITS.digits) fail("The link holds more than 8,000 digits; a real panic code holds at most 7,089.");
	if (!/^\d*$/.test(digits)) fail("The data after “1.” must be digits only.");
	if (digits === "") return new Uint8Array(0);
	const groups = Math.ceil(digits.length / 4);
	const last = digits.length - 4 * (groups - 1);
	const n = Math.floor((13 * (groups - 1) + [3, 6, 9, 13][last - 1]) / 8);
	const r = 8 * n - 13 * (groups - 1);
	if (r < 1 || r > 13 || digitsFor(r) !== last) fail("The number of digits doesn't match any report length; the link may be cut short.");
	const out = new Uint8Array(n);
	let acc = 0;
	let held = 0;
	let at = 0;
	const push = (value, width) => {
		for (let bit = width - 1; bit >= 0; bit--) {
			acc = (acc << 1) | ((value >> bit) & 1);
			if (++held === 8) {
				out[at++] = acc;
				acc = 0;
				held = 0;
			}
		}
	};
	for (let g = 0; g < groups - 1; g++) {
		const value = Number(digits.slice(4 * g, 4 * g + 4));
		if (value > 8191) fail("A group of four digits is over 8191, so the link is damaged.");
		push(value, 13);
	}
	const value = Number(digits.slice(4 * (groups - 1)));
	if (value >= 2 ** r) fail("The last group of digits is too big, so the link is damaged.");
	push(value, r);
	return out;
}

// ---------------------------------------------------------------------------
// 3. zlib (RFC 1950) around deflate (RFC 1951)

const LENGTH_BASE = [3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258];
const LENGTH_EXTRA = [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0];
const DIST_BASE = [1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577];
const DIST_EXTRA = [0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13];
const CLEN_ORDER = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15];
const CUT_SHORT = "The compressed report ends early; the link may be cut short.";

/**
 * Canonical Huffman code from code lengths: counts per length and symbols in
 * code order. Like zlib: over-subscribed codes are refused; an incomplete code
 * only when `partial` and it is a single code of length 1, or no codes at all.
 */
function huffman(lengths, partial = true) {
	const count = new Uint16Array(16);
	for (const len of lengths) count[len]++;
	count[0] = 0;
	let left = 1;
	for (let len = 1; len <= 15; len++) {
		left = left * 2 - count[len];
		if (left < 0) fail("The compressed report is damaged (an impossible code table).");
	}
	const codes = lengths.length - lengths.filter((len) => len === 0).length;
	if (left > 0 && codes > 0 && !(partial && codes === 1 && count[1] === 1))
		fail("The compressed report is damaged (an incomplete code table).");
	const offset = new Uint16Array(16);
	for (let len = 1; len < 15; len++) offset[len + 1] = offset[len] + count[len];
	const symbol = new Uint16Array(lengths.length);
	lengths.forEach((len, sym) => {
		if (len) symbol[offset[len]++] = sym;
	});
	return { count, symbol };
}

let FIXED = null;
function fixedCodes() {
	if (!FIXED) {
		const lit = new Array(288).fill(8, 0, 144).fill(9, 144, 256).fill(7, 256, 280).fill(8, 280, 288);
		FIXED = { lit: huffman(lit), dist: huffman(new Array(32).fill(5)) /* 30 and 31 exist but are invalid */ };
	}
	return FIXED;
}

/** Inflates a zlib stream to at most `max` bytes, checking its header, Adler-32 and end. */
export function inflateZlib(input, max = LIMITS.record) {
	const data = input instanceof Uint8Array ? input : new Uint8Array(input);
	if (data.length < 2) fail(CUT_SHORT);
	const cmf = data[0];
	const flg = data[1];
	if ((cmf & 15) !== 8 || cmf >> 4 > 7 || ((cmf << 8) | flg) % 31 !== 0) fail("The data isn't a zlib stream (bad header).");
	if (flg & 0x20) fail("The compressed report asks for a preset dictionary, which reports never use.");

	let pos = 2;
	let bitBuf = 0;
	let bitCount = 0;
	const bits = (n) => {
		while (bitCount < n) {
			if (pos >= data.length) fail(CUT_SHORT);
			bitBuf |= data[pos++] << bitCount;
			bitCount += 8;
		}
		const value = bitBuf & ((1 << n) - 1);
		bitBuf >>>= n;
		bitCount -= n;
		return value;
	};
	const decode = ({ count, symbol }) => {
		let code = 0;
		let first = 0;
		let index = 0;
		for (let len = 1; len <= 15; len++) {
			code |= bits(1);
			const n = count[len];
			if (code - first < n) return symbol[index + code - first];
			index += n;
			first = (first + n) * 2;
			code *= 2;
		}
		return fail("The compressed report is damaged (an unknown code).");
	};

	let out = new Uint8Array(4096);
	let size = 0;
	const room = (n) => {
		if (size + n > max) fail(`The report inflates to more than ${max / 1024} KiB; a real one is under 20 KiB.`);
		if (size + n > out.length) {
			const grown = new Uint8Array(Math.min(max, Math.max(out.length * 2, size + n)));
			grown.set(out.subarray(0, size));
			out = grown;
		}
	};

	let final = 0;
	while (!final) {
		final = bits(1);
		const type = bits(2);
		if (type === 0) {
			bitBuf = 0;
			bitCount = 0;
			if (pos + 4 > data.length) fail(CUT_SHORT);
			const len = data[pos] | (data[pos + 1] << 8);
			const nlen = data[pos + 2] | (data[pos + 3] << 8);
			pos += 4;
			if (len !== (~nlen & 0xffff)) fail("The compressed report is damaged (a stored block's length).");
			if (pos + len > data.length) fail(CUT_SHORT);
			room(len);
			out.set(data.subarray(pos, pos + len), size);
			size += len;
			pos += len;
			continue;
		}
		let codes;
		if (type === 1) codes = fixedCodes();
		else if (type === 2) {
			const nlit = bits(5) + 257;
			const ndist = bits(5) + 1;
			const nclen = bits(4) + 4;
			if (nlit > 286 || ndist > 30) fail("The compressed report is damaged (too many codes).");
			const clen = new Array(19).fill(0);
			for (let i = 0; i < nclen; i++) clen[CLEN_ORDER[i]] = bits(3);
			const lencode = huffman(clen, false);
			const lengths = [];
			while (lengths.length < nlit + ndist) {
				const sym = decode(lencode);
				if (sym < 16) lengths.push(sym);
				else {
					let repeat;
					let value = 0;
					if (sym === 16) {
						if (lengths.length === 0) fail("The compressed report is damaged (a repeat with nothing before it).");
						value = lengths[lengths.length - 1];
						repeat = 3 + bits(2);
					} else repeat = sym === 17 ? 3 + bits(3) : 11 + bits(7);
					if (lengths.length + repeat > nlit + ndist) fail("The compressed report is damaged (too many code lengths).");
					for (let i = 0; i < repeat; i++) lengths.push(value);
				}
			}
			if (lengths[256] === 0) fail("The compressed report is damaged (no end-of-block code).");
			codes = { lit: huffman(lengths.slice(0, nlit)), dist: huffman(lengths.slice(nlit)) };
		} else fail("The compressed report is damaged (an unknown block type).");

		for (;;) {
			const sym = decode(codes.lit);
			if (sym < 256) {
				room(1);
				out[size++] = sym;
			} else if (sym === 256) break;
			else {
				const l = sym - 257;
				if (l >= 29) fail("The compressed report is damaged (a bad length code).");
				const length = LENGTH_BASE[l] + bits(LENGTH_EXTRA[l]);
				const d = decode(codes.dist);
				if (d >= 30) fail("The compressed report is damaged (a bad distance code).");
				const distance = DIST_BASE[d] + bits(DIST_EXTRA[d]);
				if (distance > size) fail("The compressed report is damaged (it refers back before its start).");
				room(length);
				for (let i = 0; i < length; i++, size++) out[size] = out[size - distance];
			}
		}
	}

	if (pos + 4 > data.length) fail(CUT_SHORT);
	const stored = ((data[pos] << 24) | (data[pos + 1] << 16) | (data[pos + 2] << 8) | data[pos + 3]) >>> 0;
	pos += 4;
	let a = 1;
	let b = 0;
	for (let i = 0; i < size; i++) {
		a = (a + out[i]) % 65521;
		b = (b + a) % 65521;
	}
	if ((((b << 16) | a) >>> 0) !== stored) fail("The report fails its checksum, so the link is damaged.");
	if (pos !== data.length) fail("There are bytes after the compressed report, so the link is damaged.");
	return out.slice(0, size);
}

// ---------------------------------------------------------------------------
// 4. The record

const KINDS = ["sync", "irq", "fiq", "serror"];
const SOURCES = ["EL1t", "EL1h", "EL0 (AArch64)", "EL0 (AArch32)"];
export const FRAME = [...Array.from({ length: 31 }, (_, i) => `x${i}`), "sp_el0", "elr", "spsr", "esr", "far"];
// ignoreBOM keeps a leading U+FEFF, as the reference decoder does: the text is any bytes.
const utf8 = new TextDecoder("utf-8", { ignoreBOM: true });

function uleb(bytes, start) {
	let value = 0n;
	for (let k = 0; k < LIMITS.ulebBytes; k++) {
		if (start + k >= bytes.length) fail("The report ends inside a number.");
		const byte = bytes[start + k];
		value |= BigInt(byte & 0x7f) << BigInt(7 * k);
		if (!(byte & 0x80)) {
			if (value >= 1n << 64n) fail("A number in the report is over 64 bits.");
			return [value, start + k + 1];
		}
	}
	return fail("A number in the report is too long.");
}

/** The record's fields. Numbers are BigInt: registers and uptime pass 2^53. */
export function parseRecord(rec) {
	const report = { unknownTags: [] };
	let i = 0;
	while (i < rec.length) {
		const tag = rec[i];
		const [length, start] = uleb(rec, i + 1);
		if (BigInt(start) + length > BigInt(rec.length)) fail("A field runs past the end of the report.");
		const value = rec.subarray(start, start + Number(length));
		i = start + Number(length);
		switch (tag) {
			case 1: report.message = utf8.decode(value); break;
			case 2: report.flags = uleb(value, 0)[0]; break;
			case 3: report.build = utf8.decode(value); break;
			case 4: report.cpu = uleb(value, 0)[0]; break;
			case 5: report.uptimeMs = uleb(value, 0)[0]; break;
			case 6: report.thread = utf8.decode(value); break;
			case 7: {
				if (value.length !== 1 + 8 * FRAME.length) fail("The fault field has the wrong size.");
				const view = new DataView(value.buffer, value.byteOffset, value.byteLength);
				const regs = {};
				FRAME.forEach((name, k) => {
					regs[name] = view.getBigUint64(1 + 8 * k, true);
				});
				report.fault = { vector: value[0], kind: KINDS[value[0] & 3], source: SOURCES[(value[0] >> 2) & 3], regs };
				break;
			}
			case 8: report.log = utf8.decode(value); break;
			default: report.unknownTags.push(tag);
		}
	}
	if (report.message === undefined) fail("The report has no message.");
	return report;
}

/** The whole job: link text -> { report, sizes }. Throws PanicError with a readable reason. */
export function decodePanic(input) {
	const { digits } = splitLink(input);
	const bytes = digitsToBytes(digits);
	const rec = inflateZlib(bytes);
	return { report: parseRecord(rec), sizes: { digits: digits.length, compressed: bytes.length, record: rec.length } };
}

// ---------------------------------------------------------------------------
// Plain words (Arm Architecture Reference Manual, ESR_ELx and SPSR_EL1)

const hex = (n, width = 16) => `0x${n.toString(16).padStart(width, "0")}`;
const field = (n, lo, width) => Number((n >> BigInt(lo)) & ((1n << BigInt(width)) - 1n));

function faultStatus(code) {
	const level = code & 3;
	switch (code >> 2) {
		case 0: return `address size fault, level ${level}`;
		case 1: return `translation fault, level ${level}`;
		case 2: return `access flag fault, level ${level}`;
		case 3: return `permission fault, level ${level}`;
	}
	if (code === 0x10) return "synchronous external abort";
	if (code >= 0x14 && code <= 0x17) return `synchronous external abort on a table walk, level ${code & 3}`;
	if (code === 0x18) return "parity or ECC error";
	if (code >= 0x1c && code <= 0x1f) return `parity or ECC error on a table walk, level ${code & 3}`;
	if (code === 0x21) return "alignment fault";
	if (code === 0x30) return "TLB conflict";
	return `fault status 0x${code.toString(16)}`;
}

/** ESR_EL1 in a few words: the exception class and, for aborts, why. */
export function explainEsr(esr) {
	const ec = field(esr, 26, 6);
	const iss = field(esr, 0, 25);
	const where = (lower) => (lower ? "from user code" : "in the kernel");
	switch (ec) {
		case 0x00: return "Unknown reason (often an illegal or undefined instruction)";
		case 0x01: return "WFI or WFE trapped";
		case 0x07: return "FP/SIMD access trapped";
		case 0x0e: return "Illegal execution state";
		case 0x15: return `SVC #0x${(iss & 0xffff).toString(16)} (system call from AArch64)`;
		case 0x18: return "MSR, MRS or system instruction trapped";
		case 0x20:
		case 0x21: return `Instruction abort ${where(ec === 0x20)}: ${faultStatus(iss & 0x3f)}`;
		case 0x22: return "PC alignment fault";
		case 0x24:
		case 0x25: {
			// CM: a cache maintenance instruction, which reports itself as a write.
			const access = iss & 0x100 ? "during cache maintenance" : `on a ${iss & 0x40 ? "write" : "read"}`;
			return `Data abort ${where(ec === 0x24)}: ${faultStatus(iss & 0x3f)}, ${access}`;
		}
		case 0x26: return "SP alignment fault";
		case 0x2c: return "Floating-point exception";
		case 0x2f: return "SError interrupt";
		case 0x30:
		case 0x31: return `Breakpoint ${where(ec === 0x30)}`;
		case 0x32:
		case 0x33: return `Software step ${where(ec === 0x32)}`;
		case 0x34:
		case 0x35: return `Watchpoint ${where(ec === 0x34)}`;
		case 0x3c: return `BRK #0x${(iss & 0xffff).toString(16)} instruction`;
		default: return `Exception class EC 0x${ec.toString(16)}`;
	}
}

const MODES = { 0: "EL0t", 4: "EL1t", 5: "EL1h", 8: "EL2t", 9: "EL2h" };

/**
 * SPSR_EL1: the mode it came from, the condition flags and the masked
 * exceptions. From AArch32 there is no D bit: bit 9 is E, bit 5 is T.
 */
export function explainSpsr(spsr) {
	const parts = [];
	const aarch32 = field(spsr, 4, 1) === 1;
	if (aarch32) parts.push(`AArch32 mode 0x${field(spsr, 0, 5).toString(16)}${field(spsr, 5, 1) ? ", Thumb" : ""}`);
	else parts.push(MODES[field(spsr, 0, 4)] ?? `mode 0x${field(spsr, 0, 4).toString(16)}`);
	const flags = ["N", "Z", "C", "V"].filter((_, i) => field(spsr, 31 - i, 1));
	if (flags.length) parts.push(`flags ${flags.join(" ")}`);
	if (aarch32 && field(spsr, 9, 1)) parts.push("big-endian");
	const masked = (aarch32 ? ["A", "I", "F"] : ["D", "A", "I", "F"]).filter((_, i) => field(spsr, (aarch32 ? 8 : 9) - i, 1));
	parts.push(masked.length ? `masked: ${masked.join(", ")}` : "nothing masked");
	return parts.join("; ");
}

// Characters that are invisible or change the reading order: shown as ⟨U+XXXX⟩,
// so a crafted report can't look different from its copied text.
const HIDDEN = /[\u0080-\u009f\u00ad\u061c\u200b-\u200f\u2028-\u202e\u2060-\u2069\ufeff]/g;

/** Control characters as visible symbols (U+2400 block); new lines and tabs stay. */
export const shown = (text) =>
	text
		.replace(/[\u0000-\u0008\u000b-\u001f\u007f]/g, (c) => String.fromCharCode(c === "\u007f" ? 0x2421 : 0x2400 + c.charCodeAt(0)))
		.replace(HIDDEN, (c) => `\u27e8U+${c.charCodeAt(0).toString(16).toUpperCase().padStart(4, "0")}\u27e9`);

// ESR is only set for synchronous exceptions and SErrors; FAR only for these classes.
const FAR_CLASSES = new Set([0x20, 0x21, 0x22, 0x24, 0x25, 0x34, 0x35]);
/** Whether ESR and FAR mean anything for this fault: { esr: words or null, far: boolean }. */
export function faultWords(fault) {
	if (fault.kind !== "sync" && fault.kind !== "serror") return { esr: null, far: false };
	return { esr: explainEsr(fault.regs.esr), far: fault.kind === "sync" && FAR_CLASSES.has(field(fault.regs.esr, 26, 6)) };
}
const NO_ESR = "ESR and FAR aren't set for this kind of exception, so their values below are left over";

export function uptime(ms) {
	const seconds = ms / 1000n;
	const rest = `${seconds}.${(ms % 1000n).toString().padStart(3, "0")} s`;
	if (seconds < 60n) return rest;
	const h = seconds / 3600n;
	const m = (seconds / 60n) % 60n;
	const s = seconds % 60n;
	return `${rest} (${h ? `${h} h ` : ""}${m} min ${s} s)`;
}

const FLAG_WORDS = [
	[1n, "older log lines were cut"],
	[2n, "the message was cut to fit"],
];
export function flagWords(flags = 0n) {
	const words = FLAG_WORDS.filter(([bit]) => flags & bit).map(([, word]) => word);
	const other = flags & ~3n;
	if (other) words.push(`other flags ${hex(other, 1)}`);
	return words;
}

/** The report as plain text, close to the kernel's serial report. */
export function reportText(r) {
	const lines = [`C2O PANIC: ${shown(r.message)}`];
	const flags = flagWords(r.flags);
	if (flags.length) lines.push(`flags: ${flags.join("; ")}`);
	lines.push(
		`build ${r.build === undefined ? "?" : shown(r.build)}, cpu ${r.cpu ?? "?"}, uptime ${r.uptimeMs === undefined ? "?" : uptime(r.uptimeMs)}` +
			(r.thread === undefined ? "" : `, thread '${shown(r.thread)}'`),
	);
	const f = r.fault;
	if (f) {
		lines.push(`exception: ${f.kind} from ${f.source}`);
		lines.push(`  ${faultWords(f).esr ?? NO_ESR}`);
		lines.push(`  ESR ${hex(f.regs.esr)} ELR ${hex(f.regs.elr)} FAR ${hex(f.regs.far)} SPSR ${hex(f.regs.spsr, 1)} (${explainSpsr(f.regs.spsr)})`);
		for (let i = 0; i < 30; i += 2) lines.push(`  x${String(i).padEnd(2)} ${hex(f.regs[`x${i}`])}  x${String(i + 1).padEnd(2)} ${hex(f.regs[`x${i + 1}`])}`);
		lines.push(`  x30 ${hex(f.regs.x30)}  sp_el0 ${hex(f.regs.sp_el0)}`);
	}
	if (r.log !== undefined) {
		lines.push(`--- log before the panic${r.flags && r.flags & 1n ? " (older lines cut)" : ""} ---`);
		lines.push(shown(r.log).replace(/\n$/, ""));
	}
	return lines.join("\n");
}

// ---------------------------------------------------------------------------
// The page (pages/panic.html): text only, built with createElement.

function el(doc, tag, className, text) {
	const node = doc.createElement(tag);
	if (className) node.className = className;
	if (text !== undefined) node.textContent = text;
	return node;
}

function facts(doc, rows) {
	const list = el(doc, "dl", "panic-facts");
	for (const [term, value, mono] of rows) {
		const item = el(doc, "div");
		item.append(el(doc, "dt", "", term), el(doc, "dd", mono ? "mono" : "", value));
		list.append(item);
	}
	return list;
}

/** Builds the report's DOM. */
export function renderReport(doc, { report: r, sizes }, copy = () => Promise.reject(new Error("no clipboard"))) {
	const out = el(doc, "div", "panic-out");
	out.append(el(doc, "p", "panic-kicker", "C2O PANIC"), el(doc, "p", "panic-message", shown(r.message)));
	const rows = [
		["Build", r.build === undefined ? "not given" : shown(r.build), true],
		["CPU", r.cpu === undefined ? "not given" : r.cpu === 0n ? "0 (the boot CPU)" : String(r.cpu), false],
		["Thread", r.thread === undefined ? "none yet" : shown(r.thread), true],
		["Uptime", r.uptimeMs === undefined ? "not given" : uptime(r.uptimeMs), false],
	];
	const flags = flagWords(r.flags);
	if (flags.length) rows.push(["Notes", flags.join("; "), false]);
	out.append(facts(doc, rows));

	const f = r.fault;
	if (f) {
		out.append(el(doc, "h2", "", "Exception"));
		const words = faultWords(f);
		out.append(el(doc, "p", "panic-explain", `${words.esr ?? NO_ESR}. A ${f.kind} exception taken from ${f.source}.`));
		out.append(
			facts(doc, [
				["ESR", `${hex(f.regs.esr)}`, true],
				["FAR", `${hex(f.regs.far)}${words.far && f.regs.far === 0n ? " (null)" : ""}`, true],
				["ELR", `${hex(f.regs.elr)} (where it happened)`, true],
				["SPSR", `${hex(f.regs.spsr, 1)}: ${explainSpsr(f.regs.spsr)}`, true],
			]),
		);
		const grid = el(doc, "dl", "panic-regs");
		for (const name of [...FRAME.slice(0, 31), "sp_el0"]) {
			const item = el(doc, "div");
			item.append(el(doc, "dt", "", name), el(doc, "dd", "", hex(f.regs[name])));
			grid.append(item);
		}
		out.append(el(doc, "h3", "", "Registers"), grid);
	}

	if (r.log !== undefined) {
		out.append(el(doc, "h2", "", "Log before the panic"));
		if (r.flags && r.flags & 1n) out.append(el(doc, "p", "panic-note", "Older lines didn't fit in the code and were cut."));
		const pre = el(doc, "pre", "panic-log");
		pre.tabIndex = 0;
		pre.setAttribute("aria-label", "Log before the panic");
		pre.append(el(doc, "code", "", shown(r.log)));
		out.append(pre);
	}

	if (r.unknownTags.length)
		out.append(el(doc, "p", "panic-note", `This report has ${r.unknownTags.length} field${r.unknownTags.length === 1 ? "" : "s"} this page doesn't know (from a newer kernel); they were skipped.`));
	out.append(
		el(doc, "p", "panic-note", `${sizes.digits.toLocaleString("en")} digits, ${sizes.compressed.toLocaleString("en")} bytes compressed, ${sizes.record.toLocaleString("en")} bytes of report.`),
	);

	const actions = el(doc, "div", "panic-actions");
	{
		const button = el(doc, "button", "button plain", "Copy as text");
		button.type = "button";
		const status = el(doc, "span", "panic-copied");
		status.setAttribute("role", "status");
		actions.append(button, status);
		// Where the browser won't let a page copy, the text appears selected instead.
		const fallback = el(doc, "textarea", "panic-text");
		fallback.readOnly = true;
		fallback.rows = 8;
		fallback.setAttribute("aria-label", "The report as text");
		button.addEventListener("click", () =>
			copy(reportText(r)).then(
				() => {
					status.textContent = "Copied.";
				},
				() => {
					status.textContent = "This browser doesn't let the page copy. The text is selected below: copy it with Ctrl+C or Cmd+C.";
					fallback.value = reportText(r);
					if (!fallback.isConnected) actions.after(fallback);
					fallback.focus();
					fallback.select();
				},
			),
		);
	}
	out.append(actions);
	const report = el(doc, "p", "panic-report-hint", "Found a bug? Open an issue at ");
	const link = el(doc, "a", "", "github.com/LAOUUUUU/C2O/issues");
	link.href = "https://github.com/LAOUUUUU/C2O/issues";
	report.append(link, " and paste the text. Nothing is filled in for you, so you see everything you share.");
	out.append(report);
	return out;
}

function renderError(doc, error) {
	const box = el(doc, "div", "notice");
	box.append(
		el(doc, "p", "notice-title", "This link doesn’t hold a report this page can read"),
		el(doc, "p", "", error instanceof PanicError ? error.message : "Something went wrong while reading it."),
		el(doc, "p", "", "Scan the code again, or copy the whole link from the serial console and paste it below."),
	);
	return box;
}

/** Wires up /panic: the link's fragment first, then anything pasted. */
export function start(doc, win) {
	const target = doc.getElementById("_panic-report");
	const input = doc.getElementById("_panic-input");
	if (!target) return;
	// Without the clipboard API, "Copy as text" goes straight to the selected text.
	const copy =
		win.navigator.clipboard && win.isSecureContext
			? (text) => win.navigator.clipboard.writeText(text)
			: () => Promise.reject(new Error("no clipboard"));
	const show = (text) => {
		target.replaceChildren();
		if (text.replace(/^#/, "").trim() === "") return;
		try {
			target.append(renderReport(doc, decodePanic(text), copy));
		} catch (error) {
			if (!(error instanceof PanicError)) win.console.error(error);
			target.append(renderError(doc, error));
		}
	};
	// An empty paste box shows the link's own report again.
	const current = () => (input && input.value.trim() !== "" ? input.value : win.location.hash);
	show(current());
	win.addEventListener("hashchange", () => show(current()));
	input?.addEventListener("input", () => show(current()));
}
