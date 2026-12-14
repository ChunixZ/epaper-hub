import CoreImage
import CoreImage.CIFilterBuiltins
import UIKit

enum DitherAlgorithm: String, CaseIterable, Identifiable {
    case atkinson = "Atkinson"
    case floydSteinberg = "Floyd"
    case threshold = "漫画"

    var id: String { rawValue }
}

enum ImageDitherer {
    static let width = 200
    static let height = 200

    /// Center-crops any UIImage to 200x200 grayscale, applies contrast, optional inversion, and 1-bit dithering.
    /// Returns both the 5000-byte Waveshare EPD framebuffer (bit 1 = white, bit 0 = black) and a crisp preview UIImage.
    static func convert(_ image: UIImage, contrast: Double = 1.18, algorithm: DitherAlgorithm = .atkinson, invert: Bool = false) -> (epdBytes: Data, preview: UIImage)? {
        guard let cg = normalizeOrientation(image).cgImage else { return nil }
        let side = min(cg.width, cg.height)
        let cropRect = CGRect(
            x: (cg.width - side) / 2,
            y: (cg.height - side) / 2,
            width: side,
            height: side
        )
        guard let cropped = cg.cropping(to: cropRect) else { return nil }

        var gray = [UInt8](repeating: 255, count: width * height)
        let cs = CGColorSpaceCreateDeviceGray()
        guard let ctx = CGContext(
            data: &gray,
            width: width,
            height: height,
            bitsPerComponent: 8,
            bytesPerRow: width,
            space: cs,
            bitmapInfo: CGImageAlphaInfo.none.rawValue
        ) else { return nil }
        ctx.interpolationQuality = .high
        ctx.draw(cropped, in: CGRect(x: 0, y: 0, width: width, height: height))

        var buf = [Double](repeating: 0, count: width * height)
        for i in 0..<(width * height) {
            let raw = invert ? (255.0 - Double(gray[i])) : Double(gray[i])
            let v = (raw - 128.0) * contrast + 128.0
            buf[i] = min(255.0, max(0.0, v))
        }

        var epd = [UInt8](repeating: 0xFF, count: (width * height) / 8)
        var previewPix = [UInt8](repeating: 255, count: width * height)

        for y in 0..<height {
            for x in 0..<width {
                let idx = y * width + x
                let oldVal = buf[idx]
                let newVal: Double = oldVal < 128.0 ? 0.0 : 255.0
                let err = oldVal - newVal

                if newVal == 0.0 {
                    epd[y * 25 + (x >> 3)] &= ~(UInt8(0x80) >> (x & 7))
                    previewPix[idx] = 18
                } else {
                    previewPix[idx] = 248
                }

                switch algorithm {
                case .atkinson:
                    let q = err / 8.0
                    let offsets = [(1, 0), (2, 0), (-1, 1), (0, 1), (1, 1), (0, 2)]
                    for (dx, dy) in offsets {
                        let nx = x + dx, ny = y + dy
                        if nx >= 0 && nx < width && ny >= 0 && ny < height {
                            buf[ny * width + nx] += q
                        }
                    }
                case .floydSteinberg:
                    let offsets: [(Int, Int, Double)] = [(1, 0, 7.0/16.0), (-1, 1, 3.0/16.0), (0, 1, 5.0/16.0), (1, 1, 1.0/16.0)]
                    for (dx, dy, w) in offsets {
                        let nx = x + dx, ny = y + dy
                        if nx >= 0 && nx < width && ny >= 0 && ny < height {
                            buf[ny * width + nx] += err * w
                        }
                    }
                case .threshold:
                    break
                }
            }
        }

        guard let pvCtx = CGContext(
            data: &previewPix,
            width: width,
            height: height,
            bitsPerComponent: 8,
            bytesPerRow: width,
            space: cs,
            bitmapInfo: CGImageAlphaInfo.none.rawValue
        ), let pvCG = pvCtx.makeImage() else { return nil }

        return (Data(epd), UIImage(cgImage: pvCG))
    }

    /// Generate a razor-sharp 200x200 1-bit QR code card (for Guest Wi-Fi or URL/Contact sharing)
    static func generateQR(payload: String, caption: String) -> (epdBytes: Data, preview: UIImage)? {
        guard !payload.isEmpty else { return nil }
        let filter = CIFilter.qrCodeGenerator()
        filter.setValue(Data(payload.utf8), forKey: "inputMessage")
        filter.setValue("M", forKey: "inputCorrectionLevel")
        guard let output = filter.outputImage else { return nil }
        let ciCtx = CIContext()
        let qrSize: CGFloat = 152
        let sx = qrSize / output.extent.width
        let sy = qrSize / output.extent.height
        let scaled = output.transformed(by: CGAffineTransform(scaleX: sx, y: sy))
        guard let qrCG = ciCtx.createCGImage(scaled, from: scaled.extent) else { return nil }

        let fmt = UIGraphicsImageRendererFormat()
        fmt.scale = 1.0
        let renderer = UIGraphicsImageRenderer(size: CGSize(width: 200, height: 200), format: fmt)
        let card = renderer.image { ctx in
            UIColor.white.setFill()
            ctx.fill(CGRect(x: 0, y: 0, width: 200, height: 200))
            ctx.cgContext.interpolationQuality = .none
            UIImage(cgImage: qrCG).draw(in: CGRect(x: 24, y: 10, width: 152, height: 152))

            let label = caption.isEmpty ? "扫码连接 / Scan QR" : caption
            let para = NSMutableParagraphStyle()
            para.alignment = .center
            let attrs: [NSAttributedString.Key: Any] = [
                .font: UIFont.boldSystemFont(ofSize: 15),
                .foregroundColor: UIColor.black,
                .paragraphStyle: para,
            ]
            (label as NSString).draw(in: CGRect(x: 6, y: 170, width: 188, height: 24), withAttributes: attrs)
        }
        return convert(card, contrast: 1.5, algorithm: .threshold, invert: false)
    }

    private static func normalizeOrientation(_ img: UIImage) -> UIImage {
        if img.imageOrientation == .up { return img }
        let renderer = UIGraphicsImageRenderer(size: img.size)
        return renderer.image { _ in img.draw(in: CGRect(origin: .zero, size: img.size)) }
    }
}
