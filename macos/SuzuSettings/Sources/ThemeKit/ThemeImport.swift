import Foundation

/// 把本机的图片、动图和 .glb 放进工作间的主题，和绘境里的导入是同一套检查与换算
extension ThemeWorkshop {
    /// part 是已有贴图的序号，省略时新建；state 是给这个贴图的哪个状态换画面；slot 是把 .glb 里的贴图铺到哪块底板。返回一句说明
    func importFile(_ draft: inout Draft, _ path: String, name: String?, part: Int?, state: String?, slot: String? = nil) throws -> String {
        var url = URL(fileURLWithPath: (path as NSString).expandingTildeInPath)
        url.removeAllCachedResourceValues()
        guard path.hasPrefix("/") || path.hasPrefix("~"), let size = try? url.resourceValues(forKeys: [.fileSizeKey, .isRegularFileKey]), size.isRegularFile == true else {
            throw Failure("没有这个文件，file 要写完整路径：\(path)")
        }
        let title = String((name ?? url.deletingPathExtension().lastPathComponent).trimmingCharacters(in: .whitespaces).prefix(40))
        var doc = draft.scene
        guard slot == nil || url.pathExtension.lowercased() == "glb" else { throw Failure("底板的贴图也放在 .glb 里：做一个平面，材质带上贴图，导出后再导入") }
        if url.pathExtension.lowercased() == "glb" {
            guard part == nil, state == nil else { throw Failure("模型只能新建，part 和 state 用于贴图") }
            guard (size.fileSize ?? .max) <= SceneFiles.maxModelBytes else { throw Failure("模型超过 \(SceneFiles.maxModelBytes >> 20) MB") }
            let data = try Data(contentsOf: url)
            if let why = SceneModels.check(data) { throw Failure(SceneModels.explain(why)) }
            let file = try SceneModels.save(data, in: SceneFiles.directory(in: draft.folder))
            let look = SceneModels.glass(data) ?? .init()
            if let slot {
                guard look.textured else { throw Failure(SceneModels.explain("has no textures")) }
                guard let to = SceneSlot(rawValue: slot), doc.hasSlot(to) else { throw Failure("没有这块底板：\(slot)。先用 slot.enable 打开") }
                doc.setMap(to, file: file)
                try replace(&draft, with: doc.text)
                return "已给 \(slot) 铺上贴图，文件名 \(file)。铺多大、多深用 material.map 的 size 和 relief 调"
            }
            guard let p = doc.addModel(file: file, name: title, look: look) else { throw Failure("模型放不进场景，数量可能已到上限") }
            try replace(&draft, with: doc.text)
            return "已导入模型“\(title)”，编号 [2, \(p.index)]，文件名 \(file)\(look.transmits ? "，已按文件里的透光材质启用 refract" : "")\(look.textured ? "，已启用贴图" : "")"
        }
        let art = try SpriteArt(url)
        if let state {
            guard let part, let p = sprite(doc, part) else { throw Failure("state 要和 part 一起给，part 是贴图的序号") }
            let list = doc.prop(p, ["states"])?.items ?? []
            guard let i = list.firstIndex(where: { $0["name"]?.string == state }) else { throw Failure("这个贴图没有叫“\(state)”的状态，先用 part.put 写好 states") }
            guard try art.give(to: i, of: p, in: &doc) else { throw Failure("这个贴图没有配色，接不上") }
            try replace(&draft, with: doc.text)
            return "已把 \(art.frames.count) 帧给了状态“\(state)”"
        }
        guard let p = part.map({ sprite(doc, $0) }) ?? doc.add(.sprite) else { throw Failure(part == nil ? "贴图放不进场景，数量可能已到上限" : "没有这个序号的贴图") }
        if part != nil, doc.prop(p, ["states"]) != nil { throw Failure("这个贴图有状态机，换画面要给出 state") }
        art.replace(p, in: &doc)
        if part == nil || name != nil { doc.set(p, "name", title) }
        try replace(&draft, with: doc.text)
        return "已导入贴图“\(doc.name(of: p))”，编号 [5, \(p.index)]，\(art.frames.count) 帧"
    }

    private func sprite(_ doc: SceneDocument, _ i: Int) -> ScenePartID? {
        doc.parts.first { $0.kind == .sprite && $0.index == i }
    }
}
