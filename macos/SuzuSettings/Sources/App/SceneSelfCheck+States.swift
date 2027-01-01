import AppKit

/// 部件的状态机：增删改名、切换条件和给状态导入画面，改完引擎都要收
extension SceneSelfCheck {
    static func partStates(_ root: URL) throws {
        let m = try Machine(root), vm = m.studio
        vm.newScene()
        func sound(_ what: String) throws {
            do { _ = try SceneTheme.load(vm.scene?.data ?? Data()) { _ in nil } } catch let e as SceneTheme.LoadError { throw Failure(detail: "\(what)：\(e.reason)", line: #line) }
        }
        vm.addSprite(nil)
        guard let addOn = vm.addOns.first(where: { $0.id == "states" }) else { throw Failure(detail: "贴图没有状态机", line: #line) }
        vm.setAddOn(addOn, true)
        try check(vm.states.count == 2 && vm.stateMoves.count == 2 && vm.stateHold == nil, "加上状态机")
        try sound("初值")
        try check(vm.scene?.minAppVersion == "3.7.0", "写出最低版本")

        vm.shownState = 1
        try check(vm.stateHold == StateHold(part: vm.part!, state: 1), "画布停在选中的状态")
        vm.setNumber(["states", "1", "move"], index: 0, 5, [0, 0])
        vm.setNumber(["states", "1", "glow", "intensity"], 1.5)
        vm.setNumber(["states", "1", "ease"], 0.3)
        try check(vm.prop(["states", "1", "move"])?.items.compactMap(\.double) == [5, -6] && vm.number(["states", "1", "glow", "intensity"], 0) == 1.5, "改状态的样子")
        try check(vm.prop(["states", "0", "move"]) == nil, "别的状态不受影响")
        vm.addState()
        try check(vm.states.count == 3 && vm.shownState == 2 && Set(vm.stateNames).count == 3 && vm.number(["states", "2", "ease"], 0) == 0.3, "照着当前状态添加")
        let old = vm.stateNames[1]
        vm.renameState(1, "跳")
        try check(vm.stateNames[1] == "跳" && !vm.stateMoves.contains { $0["from"]?.string == old || $0["to"]?.string == old }, "改名时切换一起改")
        vm.renameState(1, vm.stateNames[0])
        try check(Set(vm.stateNames).count == 3, "重名时换一个")
        vm.renameState(1, "跳")

        vm.addStateMove()
        for cue in vm.stateCues.map(\.id) {
            vm.setMoveCue(2, cue)
            try check(vm.moveCue(2) == cue, "切换条件 \(cue)")
            try sound("切换条件 \(cue)")
        }
        vm.setNumber(["next", "2", "after"], 8)
        vm.setMoveEnd(2, "from", "")
        try check(vm.number(["next", "2", "after"], 0) == 8 && vm.stateMoves[2]["from"] == nil, "任意状态过 8 秒")
        vm.raiseStateMove(2)
        try check(vm.moveCue(1) == "after", "上移一条")
        vm.startWithState(2)
        try check(vm.shownState == 0 && vm.states.count == 3, "设为起始")
        try sound("调过顺序")
        if let i = vm.stateNames.firstIndex(of: "跳") { vm.removeState(i) }
        try check(vm.states.count == 2 && !vm.stateMoves.contains { $0["from"]?.string == "跳" || $0["to"]?.string == "跳" }, "删除状态时去掉相关的切换")
        try sound("删除之后")

        try check(SceneStudio.frameList("1-3, 2，5", most: 5) == [1, 2, 3, 2, 5] && SceneStudio.frameList("3-1", most: 3) == [3, 2, 1], "读画面序号")
        for bad in ["", "0", "6", "a", "1-", "-2"] { try check(SceneStudio.frameList(bad, most: 5) == nil, "不收的画面序号 \(bad)") }
        try check(SceneStudio.frameText([1, 2, 3, 2, 5, 6]) == "1-3, 2, 5, 6", "写画面序号")

        // 比原来宽的图：原来的画面不挪位置，颜色并成一套
        let image = m.dir.appendingPathComponent("nap.png")
        guard let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 10, pixelsHigh: 2, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                                         colorSpaceName: .deviceRGB, bytesPerRow: 40, bitsPerPixel: 32), let raw = rep.bitmapData else { throw Failure(detail: "画不出图片", line: #line) }
        for i in 0..<20 { for (k, v) in ([0, 0, 255, 255] as [UInt8]).enumerated() { raw[i * 4 + k] = v } }
        try rep.representation(using: .png, properties: [:])!.write(to: image)
        let before = vm.prop(["rows"])?.items.compactMap(\.string) ?? []
        vm.importStateArt(1, image)
        let frames = vm.prop(["frames"])?.items.map { $0.items.compactMap(\.string) } ?? []
        try check(frames.count == 2 && vm.prop(["states", "0", "frames"])?.items.compactMap(\.double) == [0] && vm.prop(["states", "1", "frames"])?.items.compactMap(\.double) == [1], "新画面只给这个状态")
        try check(frames.allSatisfy { $0.count == before.count && $0.allSatisfy { $0.count == 11 } } && frames[0].map { String($0.dropFirst(2).dropLast(2)) } == before, "原来的画面居中不动")
        try sound("导入画面")

        vm.setAddOn(addOn, false)
        try check(vm.prop(["states"]) == nil && vm.prop(["next"]) == nil, "移除状态机")
        try sound("移除之后")

        // 五种部件都有动作和状态，灯光不能每个候选各挂一盏
        for kind in ScenePartKind.allCases {
            vm.newScene()
            kind == .model ? vm.addModel(file: "crystal.glb", name: "m") : vm.addPart(kind)
            try check(vm.part?.kind == kind, "添加\(kind.title)")
            vm.anchor = kind.perCandidate ? "item" : "selected"
            for e in vm.partPropAddOns {
                vm.setAddOn(e, true)
                try check(vm.hasAddOn(e), "\(kind.title)加上 \(e.id)")
                if kind != .model { try sound("\(kind.title)加上 \(e.id)") }
            }
            if kind == .light || kind == .ring { try check(vm.scene?.minAppVersion == "4.1.1", "\(kind.title)的最低版本") }
        }
        m.save()
    }
}
