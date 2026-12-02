// screen-qr IMAGE.png: decode the QR code in a screenshot (the panic
// screen, G4) with CoreImage, the way a phone camera would read the
// screen. Prints "ok text=<text>" or "fail <why>" (exit 1). Our own code,
// written from Apple's public CoreImage documentation (CIImage,
// CIDetector, CIQRCodeFeature). macOS only.
import CoreImage
import Foundation

let args = CommandLine.arguments
guard args.count == 2, let img = CIImage(contentsOf: URL(fileURLWithPath: args[1])) else {
    print("fail usage: screen-qr IMAGE.png (or the image can't be read)")
    exit(1)
}
let det = CIDetector(ofType: CIDetectorTypeQRCode, context: nil,
                     options: [CIDetectorAccuracy: CIDetectorAccuracyHigh])
let codes = (det?.features(in: img) ?? []).compactMap { $0 as? CIQRCodeFeature }
guard codes.count == 1, let text = codes[0].messageString else {
    print("fail \(codes.count) QR codes found")
    exit(1)
}
print("ok text=\(text)")
