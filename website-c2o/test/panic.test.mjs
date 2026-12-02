// The /panic decoder: public/assets/panic.mjs, checked against the kernel's
// reference decoder (tools/panic-decode.py on the panic QR branch), Node's
// zlib, and hostile input. Format: docs/modules/panic.md, "The URL format".
import { readFileSync } from "node:fs";
import { constants, deflateSync } from "node:zlib";
import { describe, expect, it } from "vitest";
import {
	PanicError,
	decodePanic,
	digitsToBytes,
	explainEsr,
	explainSpsr,
	faultWords,
	inflateZlib,
	parseRecord,
	reportText,
	shown,
} from "../public/assets/panic.mjs";

const fixture = (name) => new URL(`./fixtures/panic/${name}`, import.meta.url);
const expected = JSON.parse(readFileSync(fixture("expected.json"), "utf8"));
const fragmentOf = (url) => url.slice(url.indexOf("#"));
const hex = (n) => n.toString(16).padStart(16, "0");

/** The kernel's packing, written independently from the spec: 13 bits per 4 digits. */
function bytesToDigits(bytes) {
	let bits = "";
	for (const b of bytes) bits += b.toString(2).padStart(8, "0");
	let out = "";
	for (let i = 0; i < bits.length; i += 13) {
		const group = bits.slice(i, i + 13);
		const r = group.length;
		const width = r === 13 ? 4 : r <= 3 ? 1 : r <= 6 ? 2 : r <= 9 ? 3 : 4;
		out += Number.parseInt(group, 2).toString().padStart(width, "0");
	}
	return out;
}

/** A record built by hand: [tag, value bytes] pairs. */
function record(fields) {
	const out = [];
	for (const [tag, value] of fields) {
		out.push(tag);
		let n = value.length;
		do {
			out.push((n & 0x7f) | (n > 0x7f ? 0x80 : 0));
			n >>>= 7;
		} while (n > 0);
		out.push(...value);
	}
	return Uint8Array.from(out);
}
const text = (s) => [...new TextEncoder().encode(s)];
const uleb = (v) => {
	const out = [];
	let n = BigInt(v);
	do {
		const low = Number(n & 0x7fn);
		n >>= 7n;
		out.push(low | (n > 0n ? 0x80 : 0));
	} while (n > 0n);
	return out;
};
const fragmentFor = (rec) => `#1.${bytesToDigits(deflateSync(rec))}`;

/** Deflate bits, least significant first; Huffman codes most significant first (RFC 1951 3.1.1). */
class Bits {
	bits = [];
	put(value, n) {
		for (let i = 0; i < n; i++) this.bits.push((value >> i) & 1);
		return this;
	}
	code(value, n) {
		for (let i = n - 1; i >= 0; i--) this.bits.push((value >> i) & 1);
		return this;
	}
	align() {
		while (this.bits.length % 8) this.bits.push(0);
		return this;
	}
	bytes() {
		this.align();
		return Array.from({ length: this.bits.length / 8 }, (_, i) => this.bits.slice(8 * i, 8 * i + 8).reduce((a, b, k) => a | (b << k), 0));
	}
}
const zlibOf = (raw) => Uint8Array.from([0x78, 0x01, ...raw, 0, 0, 0, 1]);
const fixedBlock = () => new Bits().put(1, 1).put(1, 2);
const lit = (b, byte) => b.code(0x30 + byte, 8);
/** A final dynamic block's header with the given code-length code lengths (in the RFC's order). */
function dynamicBlock(nlit, ndist, clen) {
	const b = new Bits().put(1, 1).put(2, 2).put(nlit - 257, 5).put(ndist - 1, 5).put(clen.length - 4, 4);
	for (const len of clen) b.put(len, 3);
	return b;
}

function expectPanicError(fn, pattern) {
	let thrown;
	try {
		fn();
	} catch (error) {
		thrown = error;
	}
	expect(thrown, "should have refused").toBeInstanceOf(PanicError);
	if (pattern) expect(thrown.message).toMatch(pattern);
}

describe("digits to bytes", () => {
	it("follows the spec's example", () => {
		expect([...digitsToBytes("81917")]).toEqual([0xff, 0xff]);
	});

	it("reads back every length the kernel can write", () => {
		for (let n = 0; n <= 64; n++) {
			const bytes = Uint8Array.from({ length: n }, (_, i) => (i * 167 + n * 31) & 0xff);
			expect([...digitsToBytes(bytesToDigits(bytes))], `${n} bytes`).toEqual([...bytes]);
		}
		const zeros = new Uint8Array(40);
		expect([...digitsToBytes(bytesToDigits(zeros))]).toEqual([...zeros]);
	});

	it("refuses digit strings no byte string makes", () => {
		expectPanicError(() => digitsToBytes("12a4"), /digits/);
		// Two groups of 4 digits are 3 bytes (13 + 11 bits): the first is over 8191.
		expectPanicError(() => digitsToBytes("81920000"), /8191/);
		expectPanicError(() => digitsToBytes("81919"), /last group/); // 2 bytes: the last group has 3 bits, so at most 7
		// Some digit counts match no byte count at all (8 digits can be 3 bytes, 4 can't be anything).
		expectPanicError(() => digitsToBytes("8192"), /number of digits/);
		const invalid = [];
		for (let d = 1; d <= 40; d++) {
			try {
				digitsToBytes("0".repeat(d));
			} catch (error) {
				if (error instanceof PanicError) invalid.push(d);
			}
		}
		expect(invalid.length).toBeGreaterThan(0);
		expectPanicError(() => digitsToBytes("1".repeat(8001)), /8,000|8000/);
	});
});

describe("inflate", () => {
	const samples = [
		new Uint8Array(0),
		new TextEncoder().encode("c2o: pmm ok\n".repeat(200)),
		Uint8Array.from({ length: 5000 }, (_, i) => (i * 7919) % 251),
		Uint8Array.from({ length: 3000 }, (_, i) => (i % 3 ? 0 : i & 0xff)),
	];

	it("matches Node's zlib for stored, fixed and dynamic blocks", () => {
		for (const input of samples) {
			for (const options of [{ level: 0 }, { level: 1 }, { level: 9 }, { strategy: constants.Z_FIXED }, { strategy: constants.Z_HUFFMAN_ONLY }, { strategy: constants.Z_RLE }]) {
				const out = inflateZlib(deflateSync(input, options));
				expect(Buffer.from(out).equals(Buffer.from(input)), JSON.stringify(options)).toBe(true);
			}
		}
	});

	it("matches Node's zlib on random data, in many small blocks", () => {
		let seed = 7;
		const random = () => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) & 0xff;
		for (let n = 0; n < 40; n++) {
			const input = Uint8Array.from({ length: 50 + n * 97 }, () => (n % 2 ? random() : random() & 7));
			const out = inflateZlib(deflateSync(input, { level: n % 10, memLevel: 1 + (n % 9) }));
			expect(Buffer.from(out).equals(Buffer.from(input))).toBe(true);
		}
	});

	it("refuses a stream that is cut short, fails its checksum or has bytes after it", () => {
		const good = deflateSync(samples[1]);
		for (const cut of [0, 1, 2, 5, good.length - 5, good.length - 1]) expectPanicError(() => inflateZlib(good.subarray(0, cut)));
		const bad = Buffer.from(good);
		bad[bad.length - 1] ^= 1;
		expectPanicError(() => inflateZlib(bad), /checksum/);
		expectPanicError(() => inflateZlib(Buffer.concat([good, Buffer.from([0])])), /after/);
	});

	it("refuses a bad header or a preset dictionary", () => {
		const good = deflateSync(samples[1]);
		const wrongMethod = Buffer.from(good);
		wrongMethod[0] = 0x77;
		expectPanicError(() => inflateZlib(wrongMethod), /header/);
		expectPanicError(() => inflateZlib(Buffer.concat([Buffer.from([0x78, 0x20 | 0x1b]), good.subarray(2)])), /header|dictionary/);
		const dict = deflateSync(samples[1], { dictionary: Buffer.from("c2o: pmm") });
		expectPanicError(() => inflateZlib(dict), /dictionary/);
	});

	it("refuses each kind of damaged block", () => {
		const cases = [
			// Fixed blocks: a length code past 285, a distance code past 29, a distance before the start.
			[lit(fixedBlock(), 65).code(0xc6, 8), /length code/],
			[lit(fixedBlock(), 65).code(1, 7).code(30, 5), /distance code/],
			[lit(fixedBlock(), 65).code(1, 7).code(1, 5), /before its start/],
			// A stored block whose NLEN isn't the complement of LEN.
			[new Bits().put(1, 1).put(0, 2).align().put(1, 16).put(0, 16).put(65, 8), /stored/],
			// Dynamic: 287 literal codes; four length-1 codes (over-subscribed); one length-2 code (incomplete).
			[new Bits().put(1, 1).put(2, 2).put(30, 5).put(0, 5).put(0, 4), /too many codes/],
			[dynamicBlock(257, 1, [1, 1, 1, 1]), /impossible/],
			[dynamicBlock(257, 1, [0, 0, 0, 2]), /incomplete/],
			// Code-length codes for 16 and 0 (order 16, 17, 18, 0): 16 first repeats nothing.
			[dynamicBlock(257, 1, [1, 0, 0, 1]).code(1, 1), /nothing before/],
			// Codes for 18 and 0: 138 + 138 zeros overflow 258 lengths.
			[dynamicBlock(257, 1, [0, 0, 1, 1]).code(1, 1).put(127, 7).code(1, 1).put(127, 7), /too many code lengths/],
			// 138 + 120 zeros: every length is 0, so there is no end-of-block code.
			[dynamicBlock(257, 1, [0, 0, 1, 1]).code(1, 1).put(127, 7).code(1, 1).put(109, 7), /end-of-block/],
		];
		for (const [bits, pattern] of cases) expectPanicError(() => inflateZlib(zlibOf(bits.bytes())), pattern);
		// Found by the review's fuzzing: an incomplete literal code that zlib refuses.
		const incomplete = Buffer.from("edc12101000000c320f9fe8dd7e20e18000000007017", "hex");
		expectPanicError(() => inflateZlib(zlibOf([...incomplete])), /incomplete/);
		// A window over 32 KiB (CINFO 8) is not zlib.
		expectPanicError(() => inflateZlib(Uint8Array.from([0x88, 0x1c, 3, 0, 0, 0, 0, 1])), /header/);
	});

	it("accepts what zlib accepts at the edges of a code", () => {
		// Literal-only blocks: an unused distance code and a near-empty literal code.
		expect([...inflateZlib(deflateSync(Buffer.from("a")))]).toEqual([97]);
		expect([...inflateZlib(deflateSync(Buffer.from("a"), { strategy: constants.Z_HUFFMAN_ONLY }))]).toEqual([97]);
		expect([...inflateZlib(deflateSync(Buffer.alloc(0), { strategy: constants.Z_HUFFMAN_ONLY }))]).toEqual([]);
	});

	it("stops a record that inflates past 64 KiB", () => {
		const bomb = deflateSync(new Uint8Array(10 * 1024 * 1024));
		expect(bomb.length).toBeLessThan(20000);
		const started = Date.now();
		expectPanicError(() => inflateZlib(bomb), /64 KiB/);
		expect(Date.now() - started).toBeLessThan(5000);
		expect(inflateZlib(deflateSync(new Uint8Array(65536))).length).toBe(65536);
		expectPanicError(() => inflateZlib(deflateSync(new Uint8Array(65537))), /64 KiB/);
		expectPanicError(() => inflateZlib(deflateSync(new Uint8Array(65537), { level: 0 })), /64 KiB/);
	});
});

describe("the record", () => {
	it("reads every field and skips unknown tags", () => {
		const frame = [4, ...new Array(36 * 8).fill(0)];
		frame[1 + 8 * 34] = 0x04; // esr low byte
		frame[1 + 8 * 34 + 3] = 0x96;
		const r = parseRecord(
			record([
				[1, text("oops")],
				[2, uleb(3)],
				[3, text("0123456789ab")],
				[4, uleb(2)],
				[5, uleb(2n ** 63n + 5n)],
				[6, text("idle1")],
				[7, frame],
				[8, text("line one\nline two")],
				[42, [1, 2, 3]],
			]),
		);
		expect(r.message).toBe("oops");
		expect(r.flags).toBe(3n);
		expect(r.build).toBe("0123456789ab");
		expect(r.cpu).toBe(2n);
		expect(r.uptimeMs).toBe(2n ** 63n + 5n);
		expect(r.thread).toBe("idle1");
		expect(r.fault.kind).toBe("sync");
		expect(r.fault.source).toBe("EL1h");
		expect(r.fault.regs.esr).toBe(0x96000004n);
		expect(r.log).toBe("line one\nline two");
		expect(r.unknownTags).toEqual([42]);
	});

	it("takes the largest 64-bit number and refuses anything longer", () => {
		expect(parseRecord(record([[1, []], [5, uleb(2n ** 64n - 1n)]])).uptimeMs).toBe(2n ** 64n - 1n);
		expectPanicError(() => parseRecord(record([[1, []], [5, uleb(2n ** 64n)]])), /64 bits/);
		expectPanicError(() => parseRecord(record([[1, []], [5, [0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0]]])), /too long/);
		expectPanicError(() => parseRecord(Uint8Array.from([1, 0x80])), /inside a number/);
	});

	it("refuses a field past the end, a wrong-size fault and a missing message", () => {
		expectPanicError(() => parseRecord(Uint8Array.from([1, 5, 65, 66])), /past the end/);
		expectPanicError(() => parseRecord(record([[1, []], [7, [0, 1, 2]]])), /fault/);
		expectPanicError(() => parseRecord(record([[3, text("abc")]])), /message/);
	});

	it("keeps any bytes, shown with replacement characters", () => {
		const r = parseRecord(record([[1, [0x66, 0xff, 0x6f]], [8, [0x61, 0, 0x1b, 0x5b, 0x6d, 0x0a]]]));
		expect(r.message).toBe("f�o");
		expect(r.log).toBe("a\u0000\u001b[m\n");
		// On screen, control bytes become visible symbols; new lines and tabs stay.
		expect(shown(r.log)).toBe("a␀␛[m\n");
	});

	it("keeps a byte order mark, and shows invisible and direction characters", () => {
		const r = parseRecord(record([[1, [0xef, 0xbb, 0xbf, 0x68, 0x69]]]));
		expect(r.message).toBe("\ufeffhi");
		expect(shown("a\u202eb\u200bc\u0085d\u2028e\ufeff")).toBe("a\u27e8U+202E\u27e9b\u27e8U+200B\u27e9c\u27e8U+0085\u27e9d\u27e8U+2028\u27e9e\u27e8U+FEFF\u27e9");
	});
});

describe("whole URLs", () => {
	it.each(expected.map((c, i) => [i, c]))("decodes sample %i like the reference decoder", (_, c) => {
		const { report: r } = decodePanic(fragmentOf(c.url));
		expect(r.message).toBe(c.message);
		expect(r.unknownTags).toEqual(c.unknown_tags);
		for (const [mine, theirs] of [["build", "build"], ["thread", "thread"], ["log", "log"]]) expect(r[mine]).toBe(c[theirs]);
		for (const [mine, theirs] of [["flags", "flags"], ["cpu", "cpu"], ["uptimeMs", "uptime_ms"]])
			expect(r[mine]?.toString()).toBe(c[theirs]);
		if (c.fault) {
			expect(r.fault.vector).toBe(c.fault.vector);
			for (const [name, value] of Object.entries(c.fault)) if (name !== "vector") expect(hex(r.fault.regs[name]), name).toBe(value);
		} else {
			expect(r.fault).toBeUndefined();
		}
	});

	it("reads the real kernel fault: a null read in the kernel", () => {
		const fault = expected.find((c) => c.fault && c.message === "unhandled exception");
		const { report: r } = decodePanic(fragmentOf(fault.url));
		expect(r.fault.kind).toBe("sync");
		expect(r.fault.source).toBe("EL1h");
		expect(explainEsr(r.fault.regs.esr)).toMatch(/data abort.*kernel.*translation fault.*level 0.*read/i);
		expect(reportText(r)).toContain("C2O PANIC: unhandled exception");
		expect(reportText(r)).toContain(`ELR 0x${hex(r.fault.regs.elr)}`);
	});

	it("takes the fragment with or without #, or the whole URL", () => {
		const url = expected[0].url;
		const a = decodePanic(fragmentOf(url)).report.message;
		expect(decodePanic(fragmentOf(url).slice(1)).report.message).toBe(a);
		expect(decodePanic(url).report.message).toBe(a);
		expect(decodePanic(`  ${url}\n`).report.message).toBe(a);
	});

	it("finds the link in the kernel's line or a pasted serial log", () => {
		const url = expected[0].url;
		const want = decodePanic(url).report.message;
		expect(decodePanic(`c2o: panic url: ${url}`).report.message).toBe(want);
		const digits = fragmentOf(url).slice(3);
		const log = `c2o: test: panic\nC2O PANIC: x\nc2o: panic url: https://getc2o.com/panic#1.${digits.slice(0, 50)}\n${digits.slice(50)}\nc2o: halted\n`;
		expect(decodePanic(log).report.message).toBe(want);
		// A bare link is read strictly: junk after the digits is an error.
		expectPanicError(() => decodePanic(`${url}x`), /digits/);
	});

	it("refuses other formats and empty data", () => {
		expectPanicError(() => decodePanic(""), /no report/i);
		expectPanicError(() => decodePanic("#"), /no report/i);
		expectPanicError(() => decodePanic("#2.123"), /format 2/);
		expectPanicError(() => decodePanic("#1"), /format/);
		expectPanicError(() => decodePanic("#1."), /no data|empty/);
		expectPanicError(() => decodePanic("https://example.com/panic#1.81917"), /getc2o/);
	});

	it("builds a record by hand into a URL and back", () => {
		const fragment = fragmentFor(record([[1, text("hand made")], [4, uleb(1)]]));
		const { report, sizes } = decodePanic(fragment);
		expect(report.message).toBe("hand made");
		expect(report.cpu).toBe(1n);
		expect(sizes.digits).toBe(fragment.length - 3);
	});

	it("never throws anything but a PanicError on mangled links, and stays fast", () => {
		let seed = 99;
		const random = (n) => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) % n;
		const started = Date.now();
		let refused = 0;
		for (let i = 0; i < 3000; i++) {
			const digits = fragmentOf(expected[i % expected.length].url).slice(3);
			let d = digits;
			switch (i % 6) {
				case 0: d = d.slice(0, random(d.length)); break;
				case 1: { const at = random(d.length); d = d.slice(0, at) + String(random(10)) + d.slice(at + 1); break; }
				case 2: d = d + String(random(10000)); break;
				case 3: d = Array.from({ length: random(200) }, () => random(10)).join(""); break;
				case 4: { const at = random(d.length); d = d.slice(0, at) + d.slice(at + 4); break; }
				case 5: d = d.slice(random(40)); break;
			}
			try {
				decodePanic(`#1.${d}`);
			} catch (error) {
				expect(error, `case ${i}`).toBeInstanceOf(PanicError);
				refused++;
			}
		}
		expect(refused).toBeGreaterThan(2000);
		expect(Date.now() - started).toBeLessThan(30000);
	});
});

describe("plain words for the registers", () => {
	it("explains common exception syndromes", () => {
		expect(explainEsr(0x96000004n)).toMatch(/data abort.*kernel.*translation fault, level 0.*read/i);
		expect(explainEsr(0x96000045n)).toMatch(/data abort.*translation fault, level 1.*write/i);
		expect(explainEsr(0x9200004fn)).toMatch(/data abort.*user.*permission fault, level 3.*write/i);
		expect(explainEsr(0x86000006n)).toMatch(/instruction abort.*kernel.*translation fault, level 2/i);
		expect(explainEsr(0xf2000001n)).toMatch(/BRK.*#0x1/);
		expect(explainEsr(0x56000000n)).toMatch(/SVC.*#0x0/);
		expect(explainEsr(0x02000000n)).toMatch(/illegal|unknown/i);
		expect(explainEsr(0xfc000000n)).toMatch(/EC 0x3f/);
	});

	it("explains the saved processor state", () => {
		expect(explainSpsr(0x345n)).toBe("EL1h; masked: D, A, F");
		expect(explainSpsr(0x3c5n)).toBe("EL1h; masked: D, A, I, F");
		expect(explainSpsr(0x0n)).toBe("EL0t; nothing masked");
		expect(explainSpsr(0x60000000n | 0x5n)).toBe("EL1h; flags Z C; nothing masked");
		expect(explainSpsr(0x10n)).toMatch(/AArch32/);
		// AArch32 has no D bit: bit 9 is E (big-endian data), bit 5 is T (Thumb).
		expect(explainSpsr(0x210n)).toBe("AArch32 mode 0x10; big-endian; nothing masked");
		expect(explainSpsr(0x1f0n)).toBe("AArch32 mode 0x10, Thumb; masked: A, I, F");
	});

	it("says when ESR and FAR mean nothing", () => {
		expect(faultWords({ kind: "fiq", regs: { esr: 0x96000004n, far: 0n } })).toEqual({ esr: null, far: false });
		expect(faultWords({ kind: "sync", regs: { esr: 0x96000004n, far: 0n } }).far).toBe(true);
		expect(faultWords({ kind: "sync", regs: { esr: 0xf2000001n, far: 0n } }).far).toBe(false);
		expect(faultWords({ kind: "serror", regs: { esr: 0xbe000000n, far: 0n } }).esr).toMatch(/SError/);
		expect(explainEsr(0x96000144n)).toMatch(/cache maintenance/);
		expect(explainEsr(0x96000015n)).toMatch(/external abort on a table walk, level 1/);
	});
});

describe("panic.mjs", () => {
	const source = readFileSync(new URL("../public/assets/panic.mjs", import.meta.url), "utf8");

	it("never writes HTML from strings and never sends anything", () => {
		expect(source).not.toMatch(/innerHTML|outerHTML|insertAdjacentHTML|document\.write|setHTML/);
		expect(source).not.toMatch(/fetch\(|XMLHttpRequest|sendBeacon|WebSocket|EventSource|navigator\.share|localStorage|sessionStorage|indexedDB|document\.cookie|\.open\(|new Image|history\.|location\.(href|assign|replace)|\.src\s*=|postMessage|import\(/);
	});
});
