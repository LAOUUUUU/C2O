// qr-oracle: an independent QR decoder (and encoder) for C2O's tests, using
// only what macOS already has (CoreImage). Our own code, written from
// Apple's public CoreImage documentation (CIDetector, CIQRCodeFeature,
// CIQRCodeDescriptor, CIQRCodeGenerator).
//
//   qr-oracle matrix FILE...  each FILE: one row per line, '#' or '1' = dark,
//                             anything else light (no quiet zone needed)
//   qr-oracle serial FILE     a captured serial log: decodes every QR block
//                             printed between "c2o: panic qr:" and
//                             "c2o: panic qr end" (half blocks, ANSI or plain)
//   qr-oracle generate L|M TEXT
//                             CoreImage's own encoder: prints its matrix
//
// For each code it prints:  ok v=<version> ecc=<L|M|Q|H> mask=<0-7> text=<text>
// or "fail <why>" (exit 1).
import CoreImage
import Foundation

func fail(_ s: String) -> Never { print("fail \(s)"); exit(1) }

func image(_ rows: [[Bool]], scale: Int = 6, quiet: Int = 4) -> CGImage {
    let n = rows.count, w = rows.map { $0.count }.max() ?? 0
    let W = (w + 2 * quiet) * scale, H = (n + 2 * quiet) * scale
    guard let ctx = CGContext(data: nil, width: W, height: H, bitsPerComponent: 8, bytesPerRow: W,
                              space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue)
    else { fail("no CGContext") }
    ctx.setFillColor(gray: 1, alpha: 1)
    ctx.fill(CGRect(x: 0, y: 0, width: W, height: H))
    ctx.setFillColor(gray: 0, alpha: 1)
    for (r, row) in rows.enumerated() {
        for (c, dark) in row.enumerated() where dark {
            // CoreGraphics' origin is bottom-left.
            ctx.fill(CGRect(x: (c + quiet) * scale, y: H - (r + quiet + 1) * scale, width: scale, height: scale))
        }
    }
    guard let img = ctx.makeImage() else { fail("no image") }
    return img
}

func decode(_ rows: [[Bool]]) -> Bool {
    let ci = CIImage(cgImage: image(rows))
    let det = CIDetector(ofType: CIDetectorTypeQRCode, context: nil,
                         options: [CIDetectorAccuracy: CIDetectorAccuracyHigh])
    let feats = det?.features(in: ci) ?? []
    guard let f = feats.first as? CIQRCodeFeature else { print("fail no QR code found"); return false }
    let text = f.messageString ?? "<no text>"
    var v = 0, mask = -1, ecc = "?"
    if let d = f.symbolDescriptor {
        v = d.symbolVersion
        mask = Int(d.maskPattern)
        switch d.errorCorrectionLevel {
        case .levelL: ecc = "L"
        case .levelM: ecc = "M"
        case .levelQ: ecc = "Q"
        case .levelH: ecc = "H"
        @unknown default: ecc = "?"
        }
    }
    print("ok v=\(v) ecc=\(ecc) mask=\(mask) text=\(text)")
    return true
}

func readMatrix(_ path: String) -> [[Bool]] {
    guard let s = try? String(contentsOfFile: path, encoding: .utf8) else { fail("can't read \(path)") }
    return s.split(separator: "\n", omittingEmptySubsequences: true).map { line in
        line.map { $0 == "#" || $0 == "1" }
    }
}

// Strip ANSI escapes (ESC [ ... letter) and carriage returns.
func plainText(_ line: Substring) -> (String, Bool) {
    var out = "", sawColour = false
    var it = line.unicodeScalars.makeIterator()
    while let u = it.next() {
        if u == "\u{1b}" {
            sawColour = true
            while let v = it.next() { if (v.value >= 0x40 && v.value <= 0x7e) && v != "[" { break } }
            continue
        }
        if u == "\r" { continue }
        out.unicodeScalars.append(u)
    }
    return (out, sawColour)
}

// Two module rows per text line: '█' both dark, '▀' top, '▄' bottom, ' ' none.
// Plain mode (no colours) draws the light modules instead.
func blocks(_ lines: [String], inverted: Bool) -> [[Bool]] {
    var rows: [[Bool]] = []
    for l in lines {
        var top: [Bool] = [], bot: [Bool] = []
        for ch in l {
            var t = false, b = false
            switch ch {
            case "█": t = true; b = true
            case "▀": t = true
            case "▄": b = true
            default: break
            }
            if inverted { t.toggle(); b.toggle() }
            top.append(t); bot.append(b)
        }
        rows.append(top); rows.append(bot)
    }
    return rows
}

let args = CommandLine.arguments
guard args.count >= 3 else { fail("usage: qr-oracle matrix|serial|generate ...") }
switch args[1] {
case "matrix":
    var good = true
    for p in args[2...] { good = decode(readMatrix(p)) && good }
    exit(good ? 0 : 1)
case "serial":
    guard let file = try? String(contentsOfFile: args[2], encoding: .utf8) else { fail("can't read \(args[2])") }
    // Serial lines end in "\r\n", which Swift sees as one Character: drop the "\r"s first.
    let s = file.replacingOccurrences(of: "\r", with: "")
    var inside = false, colour = false, block: [String] = [], found = 0, good = true
    for raw in s.split(separator: "\n", omittingEmptySubsequences: false) {
        let (line, c) = plainText(raw)
        if line.contains("c2o: panic qr end") {
            if inside {
                // The block includes its quiet zone; decode() adds more.
                found += 1
                good = decode(blocks(block, inverted: !colour)) && good
            }
            inside = false
            continue
        }
        if inside { block.append(line); colour = colour || c; continue }
        if line.contains("c2o: panic qr:") { inside = true; block = []; colour = false }
    }
    if found == 0 { fail("no QR block in \(args[2])") }
    exit(good ? 0 : 1)
case "generate":
    guard args.count == 4, let data = args[3].data(using: .isoLatin1) else { fail("usage: generate L|M TEXT") }
    guard let filter = CIFilter(name: "CIQRCodeGenerator") else { fail("no CIQRCodeGenerator") }
    filter.setValue(data, forKey: "inputMessage")
    filter.setValue(args[2], forKey: "inputCorrectionLevel")
    guard let out = filter.outputImage else { fail("generator gave nothing") }
    let ctx = CIContext()
    let ext = out.extent
    let w = Int(ext.width), h = Int(ext.height)
    var px = [UInt8](repeating: 0, count: w * h)
    ctx.render(out, toBitmap: &px, rowBytes: w, bounds: ext, format: .L8, colorSpace: CGColorSpaceCreateDeviceGray())
    // The generator adds a 1-module quiet zone; rows top-down.
    for r in 1..<(h - 1) {
        var line = ""
        for c in 1..<(w - 1) { line += px[r * w + c] < 128 ? "#" : "." }
        print(line)
    }
default:
    fail("unknown command \(args[1])")
}
