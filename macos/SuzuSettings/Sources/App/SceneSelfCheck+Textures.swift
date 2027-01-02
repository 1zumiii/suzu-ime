import AppKit

/// 带贴图的模型和底板：导入、打包、装到另一台，文件都跟着走
extension SceneSelfCheck {
    /// 一张正方形薄片，材质带一张底色贴图，当作建模软件导出的石墙
    nonisolated static func texturedModel(in dir: URL) throws -> URL {
        guard let image = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 16, pixelsHigh: 16, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 64, bitsPerPixel: 32),
              let pixels = image.bitmapData else { throw Failure(detail: "画不出贴图", line: #line) }
        for i in 0..<256 { for c in 0..<4 { pixels[i * 4 + c] = c == 3 ? 255 : UInt8(i) } }
        guard let png = image.representation(using: .png, properties: [:]) else { throw Failure(detail: "存不下贴图", line: #line) }
        func raw<T>(_ list: [T]) -> Data { list.withUnsafeBytes { Data($0) } }
        func padded(_ data: Data, _ with: UInt8) -> Data { data + Data(repeating: with, count: (4 - data.count % 4) % 4) }
        let points: [Float] = [-1, 1, 0, -1, -1, 0, 1, -1, 0, 1, 1, 0], coords: [Float] = [0, 0, 0, 1, 1, 1, 1, 0], order: [UInt32] = [0, 1, 2, 0, 2, 3]
        let bin = padded(raw(points) + raw(coords) + raw(order) + png, 0)
        let json = padded(Data("""
            {"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"buffers":[{"byteLength":\(bin.count)}],
             "meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0}]}],
             "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0}}],"textures":[{"source":0}],"images":[{"mimeType":"image/png","bufferView":3}],
             "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5126,"count":4,"type":"VEC2"},{"bufferView":2,"componentType":5125,"count":6,"type":"SCALAR"}],
             "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":32},{"buffer":0,"byteOffset":80,"byteLength":24},{"buffer":0,"byteOffset":104,"byteLength":\(png.count)}]}
            """.utf8), 0x20)
        let file = dir.appendingPathComponent("wall.glb")
        let head: [UInt32] = [0x4654_6C67, 2, UInt32(28 + json.count + bin.count), UInt32(json.count), 0x4E4F_534A], next: [UInt32] = [UInt32(bin.count), 0x004E_4942]
        try (raw(head) + json + raw(next) + bin).write(to: file)
        return file
    }

    @MainActor static func textures(_ root: URL) throws {
        let m = try Machine(root), vm = m.studio, wall = try texturedModel(in: root)
        vm.newScene()
        m.importModel(wall) { SceneModels.check($0) }
        try check(vm.partName == "wall" && vm.prop(["texture"]) != nil && vm.prop(["refract"]) == nil && vm.scene?.minAppVersion == "4.2.0", "导入时按文件启用贴图")

        // 只铺在底板上、没有模型用到的文件，也要打进包、装得下来、清理时留着
        let night = ##"{"version":1,"name":"石","materials":{"a":{"base":"#ffffff","texture":{"file":"wall.glb","size":80}}},"slots":{"panel":{"material":"a"},"selected":{"material":"a"}}}"##
        let a = try Machine(root, scene: ("my-stone-000001", night)), zip = root.appendingPathComponent("stone.zip")
        try FileManager.default.copyItem(at: wall, to: a.scenes.appendingPathComponent("wall.glb"))
        try a.export(to: zip)
        let b = try Machine(root)
        try b.use(zip)
        let files = b.files(".glb")
        try check(files.count == 1 && files[0].hasPrefix("model-") && b.studio.scene?.modelFiles == files && b.studio.scene?.minAppVersion == "4.2.0", "底板的贴图随主题包安装：\(files)")
        do { _ = try SceneTheme.load(b.studio.scene?.data ?? Data()) { SceneFiles.find($0, in: SceneFiles.directories(b.dir)).flatMap { try? Data(contentsOf: $0) } } } catch let e as SceneTheme.LoadError { throw Failure(detail: e.reason, line: #line) }
        SceneModels.prune(in: b.scenes, unsaved: [])
        try equal(files, b.files(".glb"))
        m.save()
    }
}
