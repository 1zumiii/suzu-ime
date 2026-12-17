import AppKit
import UniformTypeIdentifiers

/// 候选框背景图与挂件的导入、重新处理和移除。文件都在 skins/ 下，外观只记文件名；换掉或移除时删除旧文件。
extension SettingsStore {
    var skinsDir: URL { SkinImages.directory(in: userDataDir) }

    /// 设置页预览用：读当前外观引用的图片
    func reloadSkinPreview() {
        skinBackground = SkinImages.url(appearance.backgroundImage, in: userDataDir)
            .flatMap { SkinImages.load($0, maxFrames: 1) }?.frames.first
        skinWidget = SkinImages.url(appearance.widgetImage, in: userDataDir).flatMap { SkinImages.load($0) }
    }

    func chooseSkinImage(_ completion: @escaping (URL) -> Void) {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.image]
        panel.allowsMultipleSelection = false
        panel.canChooseDirectories = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        completion(url)
    }

    /// 原图另存一份，切换“还原像素画”时从原图重新处理
    func importBackground(from url: URL) {
        do {
            let ext = url.pathExtension.isEmpty ? "img" : url.pathExtension.lowercased()
            let source = "background-source-\(Self.skinID()).\(ext)"
            try FileManager.default.createDirectory(at: skinsDir, withIntermediateDirectories: true)
            try FileManager.default.copyItem(at: url, to: skinsDir.appendingPathComponent(source))
            processBackground(source: source, replacingSource: appearance.backgroundSource)
        } catch {
            appearanceToast = String(localized: "无法读取这张图片")
        }
    }

    func reprocessBackground() {
        guard !appearance.backgroundSource.isEmpty else { return }
        processBackground(source: appearance.backgroundSource, replacingSource: nil)
    }

    func clearBackground() {
        let old = [appearance.backgroundImage, appearance.backgroundSource]
        appearance.backgroundImage = ""
        appearance.backgroundSource = ""
        appearance.backgroundPixelated = false
        saveAppearanceImmediately()
        old.forEach(removeSkinFile)
        reloadSkinPreview()
    }

    private func processBackground(source: String, replacingSource oldSource: String?) {
        guard let srcURL = SkinImages.url(source, in: userDataDir) else { return }
        let restorePixels = appearance.backgroundRestorePixels
        skinBusy = true
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let result: Result<(image: CGImage, pixelArt: Bool), Error> = Result {
                guard let first = SkinImages.load(srcURL, maxFrames: 1)?.frames.first else { throw SkinImport.Failure.unreadable }
                return try SkinImport.background(first, restorePixels: restorePixels)
            }
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                self.skinBusy = false
                switch result {
                case .failure:
                    self.appearanceToast = String(localized: "无法读取这张图片")
                    if oldSource != nil { self.removeSkinFile(source) }
                case .success(let bg):
                    do {
                        let name = "background-\(Self.skinID()).png"
                        try SkinImages.writePNG(SkinAnimation(frames: [bg.image], delays: [0.1]),
                                                to: self.skinsDir.appendingPathComponent(name))
                        let oldImage = self.appearance.backgroundImage
                        self.appearance.backgroundImage = name
                        self.appearance.backgroundSource = source
                        self.appearance.backgroundPixelated = bg.pixelArt
                        self.saveAppearanceImmediately()
                        self.removeSkinFile(oldImage)
                        if let oldSource, oldSource != source { self.removeSkinFile(oldSource) }
                        self.reloadSkinPreview()
                    } catch {
                        self.appearanceToast = String(localized: "保存图片失败：\(error.localizedDescription)")
                    }
                }
            }
        }
    }

    /// 原图另存一份，之后改“去掉纯色背景”“还原像素画”时从原图重新处理
    func importWidget(from url: URL) {
        do {
            let ext = url.pathExtension.isEmpty ? "img" : url.pathExtension.lowercased()
            let source = "widget-source-\(Self.skinID()).\(ext)"
            try FileManager.default.createDirectory(at: skinsDir, withIntermediateDirectories: true)
            try FileManager.default.copyItem(at: url, to: skinsDir.appendingPathComponent(source))
            processWidget(source: source, replacingSource: appearance.widgetSource)
        } catch {
            appearanceToast = String(localized: "无法读取这张图片")
        }
    }

    func reprocessWidget() {
        guard !appearance.widgetSource.isEmpty else { return }
        processWidget(source: appearance.widgetSource, replacingSource: nil)
    }

    func clearWidget() {
        let old = [appearance.widgetImage, appearance.widgetSource, Self.svgName(appearance.widgetImage)]
        appearance.widgetImage = ""
        appearance.widgetSource = ""
        appearance.widgetPixelated = false
        saveAppearanceImmediately()
        old.forEach(removeSkinFile)
        reloadSkinPreview()
    }

    /// 像素画挂件导出 SVG（每格一个方块）
    func exportWidgetSVG() {
        guard let src = SkinImages.url(Self.svgName(appearance.widgetImage), in: userDataDir),
              FileManager.default.fileExists(atPath: src.path) else { return }
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.svg]
        panel.nameFieldStringValue = "suzu-widget.svg"
        guard panel.runModal() == .OK, let dest = panel.url else { return }
        do {
            if FileManager.default.fileExists(atPath: dest.path) { try FileManager.default.removeItem(at: dest) }
            try FileManager.default.copyItem(at: src, to: dest)
        } catch {
            appearanceToast = String(localized: "导出失败：\(error.localizedDescription)")
        }
    }

    func widgetHasSVG(_ image: String) -> Bool {
        SkinImages.url(Self.svgName(image), in: userDataDir)
            .map { FileManager.default.fileExists(atPath: $0.path) } ?? false
    }

    private func processWidget(source: String, replacingSource oldSource: String?) {
        guard let srcURL = SkinImages.url(source, in: userDataDir) else { return }
        let removeBackground = appearance.widgetRemoveBackground
        let restorePixels = appearance.widgetRestorePixels
        skinBusy = true
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let result: Result<SkinImport.Widget, Error> = Result {
                guard let anim = SkinImages.load(srcURL) else { throw SkinImport.Failure.unreadable }
                return try SkinImport.widget(anim, removeBackground: removeBackground, restorePixels: restorePixels)
            }
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                self.skinBusy = false
                switch result {
                case .failure(let error):
                    self.appearanceToast = error as? SkinImport.Failure == .empty
                        ? String(localized: "图片处理后是空的，请换一张图片或关闭“去除纯色背景”")
                        : String(localized: "无法读取这张图片")
                    if oldSource != nil { self.removeSkinFile(source) }
                case .success(let widget):
                    self.saveWidget(widget, source: source, replacingSource: oldSource)
                }
            }
        }
    }

    private func saveWidget(_ widget: SkinImport.Widget, source: String, replacingSource oldSource: String?) {
        do {
            let name = "widget-\(Self.skinID()).png"
            try SkinImages.writePNG(widget.anim, to: skinsDir.appendingPathComponent(name))
            if let svg = widget.svg {
                try svg.write(to: skinsDir.appendingPathComponent(Self.svgName(name)), atomically: true, encoding: .utf8)
            }
            let oldImage = appearance.widgetImage
            appearance.widgetImage = name
            appearance.widgetSource = source
            appearance.widgetPixelated = widget.pixelArt
            saveAppearanceImmediately()
            removeSkinFile(oldImage)
            removeSkinFile(Self.svgName(oldImage))
            if let oldSource, oldSource != source { removeSkinFile(oldSource) }
            reloadSkinPreview()
        } catch {
            appearanceToast = String(localized: "保存图片失败：\(error.localizedDescription)")
        }
    }

    private func removeSkinFile(_ name: String) {
        guard let url = SkinImages.url(name, in: userDataDir) else { return }
        try? FileManager.default.removeItem(at: url)
    }

    private static func skinID() -> String { String(UUID().uuidString.prefix(8)).lowercased() }

    static func svgName(_ image: String) -> String {
        image.isEmpty ? "" : (image as NSString).deletingPathExtension + ".svg"
    }
}
