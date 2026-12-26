import CoreImage
import CoreImage.CIFilterBuiltins
import UIKit

enum ImageDitherer {
    private static let ciContext = CIContext()

    static func convert(_ image: UIImage, contrast: Double = 1.18, algorithm: DitherAlgorithm = .atkinson, invert: Bool = false) -> (epdBytes: Data, preview: UIImage)? {
        guard let cg = normalizeOrientation(image).cgImage,
              let raster = PhotoRaster.render(cg, crop: PhotoCrop(source: CGSize(width: cg.width, height: cg.height)),
                                              contrast: contrast, algorithm: algorithm, invert: invert) else { return nil }
        return (raster.epdBytes, UIImage(cgImage: raster.preview))
    }

    /// Generate a razor-sharp 200x200 1-bit QR code card (for Guest Wi-Fi or URL/Contact sharing)
    static func generateQR(payload: String, caption: String) -> (epdBytes: Data, preview: UIImage)? {
        guard !payload.isEmpty else { return nil }
        let filter = CIFilter.qrCodeGenerator()
        filter.setValue(Data(payload.utf8), forKey: "inputMessage")
        filter.setValue("M", forKey: "inputCorrectionLevel")
        guard let output = filter.outputImage else { return nil }
        let qrSize: CGFloat = 152
        let sx = qrSize / output.extent.width
        let sy = qrSize / output.extent.height
        let scaled = output.transformed(by: CGAffineTransform(scaleX: sx, y: sy))
        guard let qrCG = ciContext.createCGImage(scaled, from: scaled.extent) else { return nil }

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
        let fmt = UIGraphicsImageRendererFormat()
        fmt.scale = img.scale
        let renderer = UIGraphicsImageRenderer(size: img.size, format: fmt)
        return renderer.image { _ in img.draw(in: CGRect(origin: .zero, size: img.size)) }
    }
}
