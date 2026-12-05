#!/usr/bin/env swift
// 从老 G 设计的 Suzu 像素星空铃铛主图生成：
// 1. AppIcon.icns（按 macOS 标准圆角矩形裁切透明边缘，打包全套分辨率）
// 2. suzu_menu.pdf（22x16pt 横向扁圆角矩形矢量单色模板，透明镂空同款像素三叉铃铛）

import AppKit
import CoreGraphics
import Foundation

let args = CommandLine.arguments
guard args.count >= 3 else {
    fputs("Usage: generate_icons.swift <source_app_icon_image> <output_resources_dir> [preview_png]\n", stderr)
    exit(2)
}

let srcImageURL = URL(fileURLWithPath: args[1])
let outDir = URL(fileURLWithPath: args[2], isDirectory: true)
try FileManager.default.createDirectory(at: outDir, withIntermediateDirectories: true)

guard let srcNSImage = NSImage(contentsOf: srcImageURL),
      let srcCGImage = srcNSImage.cgImage(forProposedRect: nil, context: nil, hints: nil) else {
    fputs("Failed to load source image: \(srcImageURL.path)\n", stderr)
    exit(1)
}

// MARK: 1. 生成 22x16pt 菜单栏矢量 PDF（与 ABC 同尺寸圆角胶囊 + 粗像素神乐铃与底部 45° 空心 ◇）

func addBoldPixelSuzuSubpaths(to path: CGMutablePath, in rect: CGRect) {
    // 10 x 9.3 严格无重叠几何坐标，1:1 复刻简化粗像素神乐铃 + 底部 45° 空心菱形
    let gridW: CGFloat = 10.0
    let gridH: CGFloat = 9.3
    let unit = min(rect.width / gridW, rect.height / gridH)
    let ox = rect.midX - (gridW * unit) / 2.0
    let oy = rect.midY + (gridH * unit) / 2.0 // CGContext Y 轴向上

    func pt(_ gx: CGFloat, _ gy: CGFloat) -> CGPoint {
        CGPoint(x: ox + gx * unit, y: oy - gy * unit)
    }

    func addCell(_ gx: CGFloat, _ gy: CGFloat, _ gw: CGFloat, _ gh: CGFloat) {
        path.addRect(CGRect(x: ox + gx * unit, y: oy - (gy + gh) * unit, width: gw * unit, height: gh * unit))
    }

    // 上方三叉（粗壮像素块，16pt 下极清晰）
    addCell(0.0, 0.0, 2.0, 2.0)   // 左上 2x2
    addCell(2.0, 2.0, 1.5, 1.5)   // 左斜 1.5x1.5
    addCell(4.0, 0.0, 2.0, 3.5)   // 中央粗竖柱
    addCell(6.5, 2.0, 1.5, 1.5)   // 右斜 1.5x1.5
    addCell(8.0, 0.0, 2.0, 2.0)   // 右上 2x2
    addCell(3.5, 3.5, 3.0, 1.6)   // 中下横托 [3.5..6.5, 3.5..5.1]

    // 底部 45° 空心菱形（从横托底边 y=5.1 无重叠无缝向下延伸，避免 evenOdd 重叠翻黑）
    // 外菱形中心 (5.0, 6.75)，半径 2.55 -> 左右尖 (2.45, 6.75)/(7.55, 6.75)，底尖 (5.0, 9.30)
    // 与 y=5.1 的交点：dx = 2.55 - (6.75 - 5.1) = 0.90 -> (4.10, 5.1) 与 (5.90, 5.1)
    let outerDiamond = CGMutablePath()
    outerDiamond.move(to: pt(4.10, 5.1))
    outerDiamond.addLine(to: pt(5.90, 5.1))
    outerDiamond.addLine(to: pt(7.55, 6.75))
    outerDiamond.addLine(to: pt(5.00, 9.30))
    outerDiamond.addLine(to: pt(2.45, 6.75))
    outerDiamond.closeSubpath()
    path.addPath(outerDiamond)

    // 中心 45° 实心菱形孔（evenOdd 翻转回底色，形成清晰的空心 ◇）
    let innerHole = CGMutablePath()
    innerHole.move(to: pt(5.00, 5.75))
    innerHole.addLine(to: pt(6.00, 6.75))
    innerHole.addLine(to: pt(5.00, 7.75))
    innerHole.addLine(to: pt(4.00, 6.75))
    innerHole.closeSubpath()
    path.addPath(innerHole)
}

func generateMenuBarPDF(to url: URL) throws {
    var mediaBox = CGRect(x: 0, y: 0, width: 22, height: 16)
    guard let ctx = CGContext(url as CFURL, mediaBox: &mediaBox, nil) else {
        throw NSError(domain: "SuzuIcon", code: 1)
    }
    ctx.beginPDFPage(nil)

    // 铺满 22x16pt 横向胶囊（与 ABC 像素级同宽同高同圆角）
    let box = CGRect(x: 0.0, y: 0.0, width: 22.0, height: 16.0)
    let combined = CGMutablePath()
    combined.addPath(CGPath(roundedRect: box, cornerWidth: 4.2, cornerHeight: 4.2, transform: nil))
    addBoldPixelSuzuSubpaths(to: combined, in: box.insetBy(dx: 3.4, dy: 2.0))

    ctx.setFillColor(NSColor.black.cgColor)
    ctx.addPath(combined)
    ctx.fillPath(using: .evenOdd)

    ctx.endPDFPage()
    ctx.closePDF()
}

// MARK: 2. 从主图裁切标准 macOS 透明圆角矩形 -> AppIcon.icns

func renderAppIconPNG(size px: Int, to url: URL) throws {
    let s = CGFloat(px)
    let rep = NSBitmapImageRep(
        bitmapDataPlanes: nil,
        pixelsWide: px,
        pixelsHigh: px,
        bitsPerSample: 8,
        samplesPerPixel: 4,
        hasAlpha: true,
        isPlanar: false,
        colorSpaceName: .deviceRGB,
        bytesPerRow: 0,
        bitsPerPixel: 0
    )!
    rep.size = NSSize(width: s, height: s)

    NSGraphicsContext.saveGraphicsState()
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
    let ctx = NSGraphicsContext.current!.cgContext
    ctx.interpolationQuality = .high

    // macOS 标准图标边距（约 9.8% 四周留白，确保 Dock 中大小与系统图标一致）
    let inset = s * 0.098
    let iconRect = CGRect(x: inset, y: inset, width: s - 2 * inset, height: s - 2 * inset)
    let corner = iconRect.width * 0.225
    let squircle = CGPath(roundedRect: iconRect, cornerWidth: corner, cornerHeight: corner, transform: nil)

    // 柔和外投影
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -s * 0.012), blur: s * 0.028, color: NSColor.black.withAlphaComponent(0.28).cgColor)
    NSColor(srgbRed: 0.12, green: 0.09, blue: 0.28, alpha: 1).setFill()
    ctx.addPath(squircle)
    ctx.fillPath()
    ctx.restoreGState()

    // 裁切到圆角矩形并放大约 14% 铺满，彻底去掉源 JPG 四角的纯黑底边
    ctx.saveGState()
    ctx.addPath(squircle)
    ctx.clip()
    let bleed = iconRect.width * 0.075
    let drawRect = iconRect.insetBy(dx: -bleed, dy: -bleed)
    ctx.draw(srcCGImage, in: drawRect)
    ctx.restoreGState()

    NSGraphicsContext.restoreGraphicsState()
    guard let data = rep.representation(using: .png, properties: [:]) else {
        throw NSError(domain: "SuzuIcon", code: 2)
    }
    try data.write(to: url)
}

let pdfURL = outDir.appendingPathComponent("suzu_menu.pdf")
try generateMenuBarPDF(to: pdfURL)

let iconsetURL = URL(fileURLWithPath: NSTemporaryDirectory()).appendingPathComponent("SuzuAppIcon-\(UUID().uuidString).iconset", isDirectory: true)
try FileManager.default.createDirectory(at: iconsetURL, withIntermediateDirectories: true)
defer { try? FileManager.default.removeItem(at: iconsetURL) }

let sizes: [(String, Int)] = [
    ("icon_16x16.png", 16),
    ("icon_16x16@2x.png", 32),
    ("icon_32x32.png", 32),
    ("icon_32x32@2x.png", 64),
    ("icon_128x128.png", 128),
    ("icon_128x128@2x.png", 256),
    ("icon_256x256.png", 256),
    ("icon_256x256@2x.png", 512),
    ("icon_512x512.png", 512),
    ("icon_512x512@2x.png", 1024),
]
for (name, px) in sizes {
    try renderAppIconPNG(size: px, to: iconsetURL.appendingPathComponent(name))
}

let icnsURL = outDir.appendingPathComponent("AppIcon.icns")
let proc = Process()
proc.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
proc.arguments = ["-c", "icns", iconsetURL.path, "-o", icnsURL.path]
try proc.run()
proc.waitUntilExit()
guard proc.terminationStatus == 0 else {
    throw NSError(domain: "SuzuIcon", code: Int(proc.terminationStatus))
}

print("Generated \(pdfURL.path) and \(icnsURL.path)")
