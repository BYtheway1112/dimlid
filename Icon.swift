import AppKit

let folder = URL(fileURLWithPath: CommandLine.arguments[1])
try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)

func color(_ hex: Int, alpha: CGFloat = 1) -> NSColor {
    NSColor(srgbRed: CGFloat(hex >> 16) / 255, green: CGFloat((hex >> 8) & 255) / 255,
            blue: CGFloat(hex & 255) / 255, alpha: alpha)
}

func disc(_ center: CGPoint, radius: CGFloat) -> NSBezierPath {
    NSBezierPath(ovalIn: CGRect(x: center.x - radius, y: center.y - radius, width: 2 * radius, height: 2 * radius))
}

func drawIcon(size: Int) {
    let box = CGRect(x: 100, y: 100, width: 824, height: 824)
    let plate = NSBezierPath(roundedRect: box, xRadius: 185, yRadius: 185)
    let shadow = NSShadow()
    shadow.shadowOffset = CGSize(width: 0, height: -12)
    shadow.shadowBlurRadius = CGFloat(size) * 0.022
    shadow.shadowColor = color(0x000000, alpha: 0.32)
    NSGraphicsContext.saveGraphicsState()
    shadow.set()
    color(0x141519).setFill()
    plate.fill()
    NSGraphicsContext.restoreGraphicsState()

    plate.addClip()
    NSGradient(colors: [color(0x0a0b0e), color(0x15161a), color(0x303237)])!.draw(in: plate, angle: 54)
    let light = CGPoint(x: 476, y: 558)
    NSGradient(colors: [color(0xc4ddfb, alpha: 0.34), color(0xb4d4ff, alpha: 0.055),
                        color(0xaec5ff, alpha: 0)])!.draw(fromCenter: light, radius: 211,
                                                         toCenter: light, radius: 405, options: [])
    NSGraphicsContext.saveGraphicsState()
    plate.lineWidth = 5
    color(0xffffff, alpha: 0.19).setStroke()
    plate.stroke()
    NSGraphicsContext.restoreGraphicsState()

    let center = CGPoint(x: 512, y: 512)
    let outer = disc(center, radius: 268)
    let rim = NSGradient(colorsAndLocations:
        (color(0x9aa5b2), 0), (color(0xf5f8ff), 0.14), (color(0xb9c2cc), 0.29),
        (color(0xf9f6f1), 0.56), (color(0xffffff), 0.69), (color(0xd1d8e0), 0.86),
        (color(0x828e9d), 1))!
    rim.draw(in: outer, angle: 28)
    color(0xffffff, alpha: 0.5).setStroke()
    outer.lineWidth = 2
    outer.stroke()
    let offset: CGFloat = size < 64 ? 39 : 29
    let inner = disc(CGPoint(x: center.x + offset, y: center.y - offset), radius: 268 - offset * 1.414 - 8)
    NSGradient(colors: [color(0x08090b), color(0x121316), color(0x292c32)])!.draw(in: inner, angle: 125)
    color(0xffffff, alpha: 0.28).setStroke()
    inner.lineWidth = 2
    inner.stroke()
}

for base in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let size = base * scale
        let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: size, pixelsHigh: size,
                                      bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true,
                                      isPlanar: false, colorSpaceName: .deviceRGB,
                                      bytesPerRow: 0, bitsPerPixel: 0)!
        NSGraphicsContext.saveGraphicsState()
        let context = NSGraphicsContext(bitmapImageRep: bitmap)!
        NSGraphicsContext.current = context
        context.cgContext.scaleBy(x: CGFloat(size) / 1024, y: CGFloat(size) / 1024)
        drawIcon(size: size)
        NSGraphicsContext.restoreGraphicsState()
        let suffix = scale == 1 ? "" : "@2x"
        let file = folder.appendingPathComponent("icon_\(base)x\(base)\(suffix).png")
        try bitmap.representation(using: .png, properties: [:])!.write(to: file)
    }
}
