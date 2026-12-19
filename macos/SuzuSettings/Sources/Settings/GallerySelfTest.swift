import Foundation

// MARK: - 无窗口自检：用 App 同一套代码从画廊源下载、安装到隔离目录并核对结果

/// SuzuSettings --gallery-sync <catalog.json 地址> <隔离的用户目录>
/// 每个外观装两遍（第二遍走原地更新），输出来源、版本、本地 id 与官方标识。不写真实用户目录。
@MainActor
func runGallerySync(catalog: String, userDataDir: String) async -> Int32 {
    guard let url = URL(string: catalog) else { fputs("地址无效\n", stderr); return 2 }
    let dir = URL(fileURLWithPath: userDataDir, isDirectory: true)
    let online = OnlineGallery(catalogURL: url)
    await online.load()
    guard online.phase == .loaded else {
        fputs("索引读取失败：\(online.phase)\n", stderr)
        return 1
    }
    let library = ThemeLibraryStore(userDataDir: dir)
    var failed = 0
    for theme in online.themes {
        let before = online.status(of: theme, in: library)
        guard let first = await library.installOnline(theme, from: online) else {
            print("✗ \(theme.id) \(library.toast ?? "")")
            failed += 1
            continue
        }
        let again = await library.installOnline(theme, from: online)
        library.refresh()
        let item = library.items.first(where: { $0.meta.galleryId == theme.id })
        let official = item.map { library.isVerifiedOfficial($0) } ?? false
        let animated = item.map { ThemeMotion.isAnimated($0.settings, in: $0.folderURL) } ?? false
        let ok = item != nil && again?.id == first.id && item?.meta.source == .gallery
            && item?.meta.version == theme.version && official == (theme.signature != nil)
            && library.items.filter({ $0.meta.galleryId == theme.id }).count == 1
            && animated == theme.animated
        if !ok { failed += 1 }
        print("\(ok ? "✓" : "✗") \(theme.id) \(theme.name) 安装前=\(before) 来源=\(item?.meta.source.rawValue ?? "-") "
            + "版本=\(item?.meta.version ?? "-") 更新后同一项=\(again?.id == first.id) 官方标识=\(official) 动态=\(animated) "
            + "作者=\(item.map { library.displayAuthor(for: $0) } ?? "-") 状态=\(online.status(of: theme, in: library))")
    }
    print("\(online.themes.count - failed)/\(online.themes.count) 通过")
    for item in library.items where item.meta.galleryId == nil {
        print("  本地 \(item.meta.name) 来源=\(item.meta.source.rawValue) 官方标识=\(library.isVerifiedOfficial(item))")
    }
    failed += checkExportAndTamper(library)
    failed += checkSkinsPrune(library, dir: dir)
    return failed == 0 ? 0 : 1
}

/// 原样导出后签名仍然有效；改动本地文件后不再算官方，也不再原样导出
@MainActor
private func checkExportAndTamper(_ library: ThemeLibraryStore) -> Int {
    guard let item = library.items.first(where: { library.isVerifiedOfficial($0) }) else {
        print("✗ 导出：没有官方外观可测")
        return 1
    }
    let out = FileManager.default.temporaryDirectory.appendingPathComponent("suzu-export-\(UUID().uuidString).zip")
    defer { try? FileManager.default.removeItem(at: out) }
    var failed = 0
    do {
        try ThemeArchive.exportOriginal(from: item.folderURL, to: out, signature: item.meta.signature)
        let back = try ThemeArchive.read(out)
        let ok = back.packageDigest == item.meta.packageDigest && back.signature == item.meta.signature
            && ThemeVerification.verifySignature(back.signature ?? "", digestHex: back.packageDigest ?? "")
        if !ok { failed += 1 }
        print("\(ok ? "✓" : "✗") 原样导出 \(item.meta.name)：指纹一致=\(back.packageDigest == item.meta.packageDigest) 签名有效=\(ok)")
    } catch {
        print("✗ 原样导出失败：\(error.localizedDescription)")
        failed += 1
    }
    // 改一个图片文件的内容
    let skins = SkinImages.directory(in: item.folderURL)
    if let name = try? FileManager.default.contentsOfDirectory(atPath: skins.path).sorted().first,
       let h = try? FileHandle(forWritingTo: skins.appendingPathComponent(name)) {
        h.seekToEndOfFile(); h.write(Data([0])); try? h.close()
    }
    let fresh = ThemeLibraryStore(userDataDir: library.userDataDir)
    fresh.refresh()
    let still = fresh.items.first(where: { $0.id == item.id }).map { fresh.isVerifiedOfficial($0) } ?? true
    if still { failed += 1 }
    print("\(still ? "✗" : "✓") 改动后的 \(item.meta.name) 官方标识=\(still)")
    return failed
}

/// 在两个外观之间来回应用 50 次，skins/ 只留当前和上一次外观引用的图片
@MainActor
private func checkSkinsPrune(_ library: ThemeLibraryStore, dir: URL) -> Int {
    let target = dir.appendingPathComponent("apply-test", isDirectory: true)
    let store = SettingsStore(userDataDir: target, rimeDir: target.appendingPathComponent("rime"), notifyFeatureChange: { _ in })
    let pair = Array(library.items.prefix(2))
    guard pair.count == 2 else { print("✗ 回收：外观不足两个"); return 1 }
    do {
        for i in 0..<50 {
            let item = pair[i % 2]
            let next = try ThemeArchive.cloneImages(item.settings, from: item.folderURL, into: target)
            try next.save(to: target)
            store.previousAppearance = store.appearance
            store.appearance = next
            store.pruneSkins()
        }
    } catch {
        print("✗ 回收：应用失败 \(error.localizedDescription)")
        return 1
    }
    let skins = SkinImages.directory(in: target)
    let files = (try? FileManager.default.contentsOfDirectory(atPath: skins.path)) ?? []
    let bytes = files.reduce(0) { sum, f in
        sum + ((try? skins.appendingPathComponent(f).resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0)
    }
    var keep = ThemeArchive.referencedImages(store.appearance)
    if let prev = store.previousAppearance { keep.formUnion(ThemeArchive.referencedImages(prev)) }
    let ok = files.allSatisfy { keep.contains($0) }
        && keep.filter { !$0.hasSuffix(".svg") }.allSatisfy { files.contains($0) }
    print("\(ok ? "✓" : "✗") 来回应用 50 次后 skins/ 有 \(files.count) 个文件，共 \(bytes / 1024) KB，都是当前或上一次外观引用的")
    return ok ? 0 : 1
}
