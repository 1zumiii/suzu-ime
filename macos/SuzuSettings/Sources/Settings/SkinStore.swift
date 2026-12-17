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
        reloadFramePreview()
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

// MARK: - 图片边框

extension SettingsStore {
    func reloadFramePreview() {
        skinFrame = appearance.hasFrame ? SkinFrame.load(appearance, from: userDataDir) : [:]
    }

    /// 整张图：另存原图，处理后自动找切线
    func importFrame(from url: URL) {
        guard let source = copySkinSource(url, prefix: "frame-source") else { return }
        processFrame(source: source, replacingSource: appearance.frameSource, resetSlices: true)
    }

    func reprocessFrame() {
        guard !appearance.frameSource.isEmpty else { return }
        processFrame(source: appearance.frameSource, replacingSource: nil, resetSlices: true)
    }

    func autoFrameSlices() {
        guard let url = SkinImages.url(appearance.frameImage, in: userDataDir),
              let image = SkinImages.load(url, maxFrames: 1)?.frames.first else { return }
        let s = SkinImport.autoSlices(image)
        updateAppearance {
            ($0.frameSliceTop, $0.frameSliceRight, $0.frameSliceBottom, $0.frameSliceLeft)
                = (Double(s.top), Double(s.right), Double(s.bottom), Double(s.left))
        }
        reloadFramePreview()
    }

    func setFrameSlice(_ kp: WritableKeyPath<AppearanceSettings, Double>, _ v: Double) {
        updateAppearance { $0[keyPath: kp] = max(0, v.rounded()) }
        reloadFramePreview()
    }

    func clearFrame() {
        let old = [appearance.frameImage, appearance.frameSource]
        appearance.frameImage = ""
        appearance.frameSource = ""
        saveAppearanceImmediately()
        old.forEach(removeSkinFileNamed)
        reloadFramePreview()
    }

    /// 分块：一块一块导入，每块单独处理，像素画状态以所有块都是像素画为准
    func importFramePiece(_ piece: FramePiece, from url: URL) {
        guard let source = copySkinSource(url, prefix: "frame-\(piece.rawValue)-source") else { return }
        let removeBackground = appearance.frameRemoveBackground, restorePixels = appearance.frameRestorePixels
        skinBusy = true
        runSkinJob({
            guard let image = SkinImages.load(url, maxFrames: 1)?.frames.first else { throw SkinImport.Failure.unreadable }
            return try SkinImport.frame(image, removeBackground: removeBackground, restorePixels: restorePixels)
        }) { [weak self] result in
            guard let self else { return }
            switch result {
            case .failure:
                self.appearanceToast = String(localized: "无法读取这张图片")
                self.removeSkinFileNamed(source)
            case .success(let out):
                self.storeFramePiece(piece, image: out.image, pixelArt: out.pixelArt, source: source)
            }
        }
    }

    /// 切换去背景、还原像素画后，所有分块从原图重新处理
    func reprocessFramePieces() {
        let sources = appearance.framePieceSources
        let removeBackground = appearance.frameRemoveBackground, restorePixels = appearance.frameRestorePixels
        let dir = userDataDir
        skinBusy = true
        runSkinJob({
            var out: [(FramePiece, CGImage, Bool, String)] = []
            for (key, name) in sources {
                guard let piece = FramePiece(rawValue: key), let url = SkinImages.url(name, in: dir),
                      let image = SkinImages.load(url, maxFrames: 1)?.frames.first else { continue }
                let r = try SkinImport.frame(image, removeBackground: removeBackground, restorePixels: restorePixels)
                out.append((piece, r.image, r.pixelArt, name))
            }
            return out
        }) { [weak self] result in
            guard let self, case .success(let pieces) = result else {
                self?.appearanceToast = String(localized: "无法读取这张图片")
                return
            }
            for (piece, image, pixelArt, source) in pieces {
                self.storeFramePiece(piece, image: image, pixelArt: pixelArt, source: source)
            }
        }
    }

    func clearFramePiece(_ piece: FramePiece) {
        let old = [appearance.framePieces[piece.rawValue], appearance.framePieceSources[piece.rawValue]]
        appearance.framePieces[piece.rawValue] = nil
        appearance.framePieceSources[piece.rawValue] = nil
        refreshFramePixelated()
        saveAppearanceImmediately()
        old.compactMap { $0 }.forEach(removeSkinFileNamed)
        reloadFramePreview()
    }

    private func storeFramePiece(_ piece: FramePiece, image: CGImage, pixelArt: Bool, source: String) {
        do {
            let name = "frame-\(piece.rawValue)-\(Self.newSkinID()).png"
            try SkinImages.writePNG(SkinAnimation(frames: [image], delays: [0.1]), to: skinsDir.appendingPathComponent(name))
            let oldImage = appearance.framePieces[piece.rawValue]
            let oldSource = appearance.framePieceSources[piece.rawValue]
            let wasEmpty = appearance.framePieces.isEmpty
            appearance.framePieces[piece.rawValue] = name
            appearance.framePieceSources[piece.rawValue] = source
            framePiecePixelArt[piece.rawValue] = pixelArt
            refreshFramePixelated()
            if wasEmpty { appearance.frameScale = appearance.framePixelated ? 2 : 0.5 }
            saveAppearanceImmediately()
            if let oldImage { removeSkinFileNamed(oldImage) }
            if let oldSource, oldSource != source { removeSkinFileNamed(oldSource) }
            reloadFramePreview()
        } catch {
            appearanceToast = String(localized: "保存图片失败：\(error.localizedDescription)")
        }
    }

    /// 所有分块都识别成像素画时才按像素画画（最近邻、整数倍），否则按普通图片
    private func refreshFramePixelated() {
        let keys = appearance.framePieces.keys
        appearance.framePixelated = !keys.isEmpty && keys.allSatisfy { framePiecePixelArt[$0] ?? appearance.framePixelated }
    }

    private func processFrame(source: String, replacingSource oldSource: String?, resetSlices: Bool) {
        guard let srcURL = SkinImages.url(source, in: userDataDir) else { return }
        let removeBackground = appearance.frameRemoveBackground, restorePixels = appearance.frameRestorePixels
        skinBusy = true
        runSkinJob({
            guard let image = SkinImages.load(srcURL, maxFrames: 1)?.frames.first else { throw SkinImport.Failure.unreadable }
            let r = try SkinImport.frame(image, removeBackground: removeBackground, restorePixels: restorePixels)
            return (r.image, r.pixelArt, SkinImport.autoSlices(r.image))
        }) { [weak self] result in
            guard let self else { return }
            switch result {
            case .failure:
                self.appearanceToast = String(localized: "无法读取这张图片")
                if oldSource != nil { self.removeSkinFileNamed(source) }
            case .success(let (image, pixelArt, slices)):
                do {
                    let name = "frame-\(Self.newSkinID()).png"
                    try SkinImages.writePNG(SkinAnimation(frames: [image], delays: [0.1]),
                                            to: self.skinsDir.appendingPathComponent(name))
                    let oldImage = self.appearance.frameImage
                    let first = oldImage.isEmpty
                    self.appearance.frameImage = name
                    self.appearance.frameSource = source
                    self.appearance.framePixelated = pixelArt
                    if resetSlices {
                        (self.appearance.frameSliceTop, self.appearance.frameSliceRight,
                         self.appearance.frameSliceBottom, self.appearance.frameSliceLeft)
                            = (Double(slices.top), Double(slices.right), Double(slices.bottom), Double(slices.left))
                    }
                    if first { self.appearance.frameScale = pixelArt ? 2 : 0.5 }
                    self.saveAppearanceImmediately()
                    self.removeSkinFileNamed(oldImage)
                    if let oldSource, oldSource != source { self.removeSkinFileNamed(oldSource) }
                    self.reloadFramePreview()
                } catch {
                    self.appearanceToast = String(localized: "保存图片失败：\(error.localizedDescription)")
                }
            }
        }
    }

    private func copySkinSource(_ url: URL, prefix: String) -> String? {
        do {
            let ext = url.pathExtension.isEmpty ? "img" : url.pathExtension.lowercased()
            let source = "\(prefix)-\(Self.newSkinID()).\(ext)"
            try FileManager.default.createDirectory(at: skinsDir, withIntermediateDirectories: true)
            try FileManager.default.copyItem(at: url, to: skinsDir.appendingPathComponent(source))
            return source
        } catch {
            appearanceToast = String(localized: "无法读取这张图片")
            return nil
        }
    }

    /// 后台处理图片，完成后回到主线程
    private func runSkinJob<T>(_ work: @escaping @Sendable () throws -> T,
                               done: @escaping @MainActor (Result<T, Error>) -> Void) {
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let result = Result { try work() }
            nonisolated(unsafe) let r = result
            DispatchQueue.main.async { [weak self] in
                self?.skinBusy = false
                MainActor.assumeIsolated { done(r) }
            }
        }
    }

    private func removeSkinFileNamed(_ name: String) {
        guard let url = SkinImages.url(name, in: userDataDir) else { return }
        try? FileManager.default.removeItem(at: url)
    }

    private static func newSkinID() -> String { String(UUID().uuidString.prefix(8)).lowercased() }
}
