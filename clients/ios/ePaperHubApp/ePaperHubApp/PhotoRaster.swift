import CoreGraphics
import Foundation
import ImageIO

/// Source pixels, with the same top-left origin as CGImage.cropping(to:).
struct PhotoCrop: Equatable {
    static let zoomRange: ClosedRange<CGFloat> = 1...4
    let source: CGSize
    let zoom: CGFloat
    let rect: CGRect
    private let focus: CGPoint

    init(source: CGSize, zoom: CGFloat = 1, center: CGPoint? = nil) {
        self.source = source
        self.zoom = min(Self.zoomRange.upperBound, max(1, zoom))
        let side = max(1, (min(source.width, source.height) / self.zoom).rounded())
        let center = center ?? CGPoint(x: source.width / 2, y: source.height / 2)
        // Preserve fractional focus across slider updates. Round only the final pixel window.
        focus = CGPoint(x: min(source.width - side / 2, max(side / 2, center.x)),
                        y: min(source.height - side / 2, max(side / 2, center.y)))
        rect = CGRect(x: floor(focus.x - side / 2), y: floor(focus.y - side / 2), width: side, height: side)
    }

    func adjusted(zoom: CGFloat, drag: CGSize = .zero, viewport: CGFloat = 1) -> Self {
        let scale = rect.width / max(1, viewport)
        let center = CGPoint(x: focus.x - drag.width * scale, y: focus.y - drag.height * scale)
        return Self(source: source, zoom: zoom, center: center)
    }
}

enum DitherAlgorithm: String, CaseIterable, Identifiable {
    case atkinson = "Atkinson"
    case floydSteinberg = "Floyd"
    case threshold = "漫画"

    var id: String { rawValue }
}

struct PhotoRaster {
    static let width = 200
    static let height = 200

    let epdBytes: Data
    let preview: CGImage

    static func decode(_ data: Data) -> CGImage? {
        guard let file = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
        let options: [CFString: Any] = [kCGImageSourceCreateThumbnailFromImageAlways: true,
                                       kCGImageSourceCreateThumbnailWithTransform: true,
                                       kCGImageSourceThumbnailMaxPixelSize: 4096]
        return CGImageSourceCreateThumbnailAtIndex(file, 0, options as CFDictionary)
    }

    static func render(_ cg: CGImage, crop: PhotoCrop, contrast: Double, algorithm: DitherAlgorithm, invert: Bool) -> Self? {
        guard crop.source == CGSize(width: cg.width, height: cg.height),
              let cropped = cg.cropping(to: crop.rect) else { return nil }
        let cs = CGColorSpaceCreateDeviceGray()
        guard let ctx = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8,
                                  bytesPerRow: width, space: cs, bitmapInfo: CGImageAlphaInfo.none.rawValue),
              let gray = ctx.data?.assumingMemoryBound(to: UInt8.self) else { return nil }
        ctx.interpolationQuality = .high
        let bounds = CGRect(x: 0, y: 0, width: width, height: height)
        ctx.setFillColor(gray: 1, alpha: 1)
        ctx.fill(bounds)
        ctx.draw(cropped, in: bounds)
        var buf = [Double](repeating: 0, count: width * height)
        withExtendedLifetime(ctx) {
            for i in buf.indices {
                let raw = invert ? (255.0 - Double(gray[i])) : Double(gray[i])
                let v = (raw - 128.0) * contrast + 128.0
                buf[i] = min(255.0, max(0.0, v))
            }
        }

        var epd = [UInt8](repeating: 0xFF, count: (width * height) / 8)

        for y in 0..<height {
            if Task.isCancelled { return nil }
            for x in 0..<width {
                let idx = y * width + x
                let oldVal = buf[idx]
                let newVal: Double = oldVal < 128.0 ? 0.0 : 255.0
                let err = oldVal - newVal

                if newVal == 0.0 {
                    epd[y * (width / 8) + (x >> 3)] &= ~(UInt8(0x80) >> (x & 7))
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

        // The preview reads the exact same MSB-first 1-bit pixels sent over BLE.
        let bytes = Data(epd)
        guard let provider = CGDataProvider(data: bytes as CFData),
              let preview = CGImage(width: width, height: height, bitsPerComponent: 1,
                                    bitsPerPixel: 1, bytesPerRow: width / 8, space: cs,
                                    bitmapInfo: [], provider: provider, decode: nil,
                                    shouldInterpolate: false, intent: .defaultIntent) else { return nil }
        return Self(epdBytes: bytes, preview: preview)
    }
}
