import Foundation
import CoreGraphics
import ImageIO

func testPhotoCrop() {
    let crop = PhotoCrop(source: CGSize(width: 600, height: 400))
    precondition(crop.rect == CGRect(x: 100, y: 0, width: 400, height: 400))
    let zoom = crop.adjusted(zoom: 2)
    precondition(zoom.rect == CGRect(x: 200, y: 100, width: 200, height: 200))
    var gradual = crop
    for step in 1...100 { gradual = gradual.adjusted(zoom: 1 + CGFloat(step) / 100) }
    precondition(gradual.rect == zoom.rect)
    let top = zoom.adjusted(zoom: 2, drag: CGSize(width: 900, height: 140), viewport: 200)
    precondition(top.rect.origin == .zero)
    let bottom = zoom.adjusted(zoom: 2, drag: CGSize(width: -900, height: -900), viewport: 200)
    precondition(bottom.rect.maxX == 600 && bottom.rect.maxY == 400)
    precondition(bottom.adjusted(zoom: 0.5).rect == CGRect(x: 200, y: 0, width: 400, height: 400))
    precondition(zoom.adjusted(zoom: 9).zoom == 4)
    let portrait = PhotoCrop(source: CGSize(width: 411, height: 820))
    precondition(portrait.rect.minY == 204 && portrait.rect.maxY == 615)
    // A black top-left, white bottom-right, and a non-symmetric gray ramp.
    var pixels = Data(repeating: 255, count: 600 * 400)
    for y in 0..<400 {
        for x in 0..<400 {
            pixels[y * 600 + x] = x < 200 && y < 200 ? 0 : UInt8((x + y * 3) % 256)
        }
    }
    let cs = CGColorSpaceCreateDeviceGray()
    let source = CGImage(width: 600, height: 400, bitsPerComponent: 8, bitsPerPixel: 8, bytesPerRow: 600,
                         space: cs, bitmapInfo: [], provider: CGDataProvider(data: pixels as CFData)!,
                         decode: nil, shouldInterpolate: false, intent: .defaultIntent)!
    let jpeg = NSMutableData()
    let dest = CGImageDestinationCreateWithData(jpeg, "public.jpeg" as CFString, 1, nil)!
    CGImageDestinationAddImage(dest, source, [kCGImagePropertyOrientation: 6] as CFDictionary)
    precondition(CGImageDestinationFinalize(dest))
    let upright = PhotoRaster.decode(jpeg as Data)!
    precondition(upright.height == 600 && upright.width == 400)
    let rotated = PhotoCrop(source: CGSize(width: 400, height: 600), zoom: 2, center: CGPoint(x: 300, y: 100))
    let corner = PhotoRaster.render(upright, crop: rotated, contrast: 1, algorithm: .threshold, invert: false)!
    precondition(corner.epdBytes.allSatisfy { $0 == 0 })
    precondition(PhotoRaster.decode(Data()) == nil)
    for algorithm in DitherAlgorithm.allCases {
        for invert in [false, true] {
            for selection in [top, bottom, zoom, crop] {
                let raster = PhotoRaster.render(source, crop: selection, contrast: 1.18, algorithm: algorithm, invert: invert)!
                let bytes = raster.epdBytes
                precondition(bytes.count == 5000)
                if selection == top { precondition(bytes.allSatisfy { $0 == (invert ? 255 : 0) }) }
                if selection == bottom { precondition(bytes.allSatisfy { $0 == (invert ? 0 : 255) }) }
                if selection == crop {
                    precondition((bytes[0] & 0x80 != 0) == invert)
                    precondition((bytes[24] & 1 != 0) != invert)
                }
                let ctx = CGContext(data: nil, width: 200, height: 200, bitsPerComponent: 8, bytesPerRow: 200,
                                    space: cs, bitmapInfo: CGImageAlphaInfo.none.rawValue)!
                ctx.draw(raster.preview, in: CGRect(x: 0, y: 0, width: 200, height: 200))
                withExtendedLifetime(ctx) {
                    let gray = ctx.data!.assumingMemoryBound(to: UInt8.self)
                    for i in 0..<40000 {
                        let white = bytes[i / 8] & (0x80 >> (i % 8)) != 0
                        precondition(gray[i] == (white ? 255 : 0))
                    }
                }
            }
        }
    }
}

@MainActor
func testBookLibrary() async throws {
    let data = Data(#"{"ok":true,"book":{"id":"abc","title":"示例","orig_ext":"TXT","size_bytes":2480,"chapters":7}}"#.utf8)
    let book = try GatewayBook.confirmedUpload(data)
    precondition(book.id == "abc" && book.details.contains("7 章") && book.details.contains("TXT"))
    for reply in [#"{"ok":false}"#, #"{"ok":true}"#, #"{"ok":true,"book":{"id":"","title":"empty"}}"#] {
        precondition((try? GatewayBook.confirmedUpload(Data(reply.utf8))) == nil)
    }
    let library = BookLibrary()
    library.selectGateway("A")
    await library.refresh { [book] }
    await library.refresh { throw GatewayError.httpError(401, "") }
    precondition(library.failure == "网关鉴权失败" && library.books.first?.id == "abc")
    var continuation: CheckedContinuation<[GatewayBook], Never>?
    let late = Task { await library.refresh { await withCheckedContinuation { continuation = $0 } } }
    while continuation == nil { await Task.yield() }
    library.selectGateway("B")
    continuation?.resume(returning: [book])
    await late.value
    precondition(library.books.isEmpty && library.failure == nil && !library.loading)
    let now = ContinuousClock.now, device = UUID()
    let sync = ResourceSync(gateway: "A", device: device, started: now, phase: .applied)
    precondition(sync.matches(gateway: "A", device: device, after: nil))
    precondition(!sync.matches(gateway: "B", device: device, after: nil))
    precondition(!sync.matches(gateway: "A", device: UUID(), after: nil))
    precondition(!sync.matches(gateway: "A", device: device, after: now.advanced(by: .seconds(1))))
    for percent: UInt8 in [0, 25, 100] {
        let position = ReadingPosition(Data([percent]) + Data("item_ab".utf8))
        precondition(position?.id == "item_ab" && position?.percent == Int(percent))
    }
    for invalid in [Data(), Data([0]), Data([255, 65]), Data([1, 0]), Data([1, 255]), Data(repeating: 42, count: 65)] {
        precondition(ReadingPosition(invalid) == nil)
    }
}
