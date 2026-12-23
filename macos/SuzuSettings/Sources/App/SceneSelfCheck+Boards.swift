import AppKit

extension SceneSelfCheck {
    private typealias Material = SceneStudio.MaterialField

    /// 增删底板、点阵、描边中间色，以及折叠分组的现状
    static func boardsAndTexture(_ root: URL) throws {
        let m = try Machine(root) { $0.borderWidth = 1.5; $0.shadowMode = PanelShadowMode.none.rawValue }, vm = m.studio
        try equal(["1.5 pt", "无", "无", "无"], [vm.borderSummary, vm.shadowSummary, vm.highlightShadowSummary, vm.highlightBorderSummary])
        // 分别设置从现在的粗细起；左侧短竖条只画左边。改回来以后文件里不留多余的键
        vm.stroke(.panel).segment(true)
        try check(vm.borderSummary == "边角不同" && vm.stroke(.panel).width(.topLeft) == 1.5, "独立设置边角")
        vm.stroke(.highlight).leftBar()
        try equal([3, 0, 0, 60], [vm.stroke(.highlight).width(.left), vm.stroke(.highlight).width(.top), vm.stroke(.highlight).width(.topLeft),
                                  vm.stroke(.highlight).span(.left)])
        m.save()
        try check(m.onDisk.stroke(.highlight) == m.store.appearance.stroke(.highlight), "描边没有存下来")
        vm.stroke(.panel).segment(false)
        vm.stroke(.highlight).segment(false)
        // 预设：“完整”不改原来的粗细，“底边线”“四角”只留各自的几段
        vm.stroke(.panel).whole()
        try check(!vm.stroke(.panel).parts.segmented && m.store.appearance.borderWidth == 1.5, "完整边框改了粗细")
        vm.stroke(.highlight).bottomLine()
        try equal([2, 0, 0, 100], [vm.stroke(.highlight).width(.bottom), vm.stroke(.highlight).width(.left), vm.stroke(.highlight).width(.bottomLeft),
                                   vm.stroke(.highlight).span(.bottom)])
        vm.stroke(.highlight).cornersOnly()
        try equal([2, 0, 70], [vm.stroke(.highlight).width(.topLeft), vm.stroke(.highlight).width(.top), vm.stroke(.highlight).span(.top)])
        vm.stroke(.highlight).segment(false)
        try check(NumericField.format(3.75, step: 0.25) == "3.75" && NumericField.format(3.5, step: 0.25) == "3.5"
                  && NumericField.format(3.5, step: 0.5) == "3.5", "数值没按步长显示")
        m.store.updateAppearance { $0.highlightStrokeWidth = 0 }
        m.save()
        try check(m.onDisk.borderWidth == 1.5 && !String(decoding: try Data(contentsOf: AppearanceSettings.fileURL(in: m.dir)), as: UTF8.self)
            .contains("Segmented"), "改回统一粗细")
        vm.select(.panel)
        try check(!vm.boardsEditable, "还没有场景，不能增删底板")
        vm.newScene()
        vm.select(.panel)
        try equal(["整体背景", "无", "1.5 pt"], [vm.boardsSummary, vm.textureSummary, vm.outlineSummary])
        m.save()

        // 选“独立卡片”就有卡片；打开卡片也会换成这个排版
        vm.layoutTemplate = SceneStudio.cardGrid
        try check(vm.hasBoard(.item), "独立卡片没有卡片")
        vm.settle()
        vm.undo()
        try check(!vm.hasBoard(.item) && vm.layoutTemplate.isEmpty, "一步撤销")
        vm.setBoard(.item, true)
        try check(vm.layoutTemplate == SceneStudio.cardGrid && vm.slot == .item && vm.value(.opacity as Material) == 16 && vm.hasOwnColor, "新加的卡片")
        vm.setMaterialColor("#112233FF")
        try equal("#112233", vm.materialColor)

        // 去掉整块底板后，剩下的几块不能还是半透明的
        vm.setBoard(.header, true)
        vm.setBoard(.panel, false)
        try equal([1, 1], [vm.scene!.materialNumber(.item, "opacity"), vm.scene!.materialNumber(.header, "opacity")])
        try equal([.item, .header], vm.panelSlotsHere)
        vm.slot = .item
        try check(!vm.hasOwnColor, "没有整块底板时，卡片用配色里的底板颜色")
        vm.setBoard(.panel, true)
        try equal("整体背景、候选卡片、拼音串背景", vm.boardsSummary)

        vm.slot = .panel
        vm.hasDots = true
        vm.set(.dotSpacing, 20)
        try equal([20, 15], [vm.value(.dotSpacing), vm.value(.dotStrength)])
        vm.gradientEnabled = true
        try equal("渐变、点阵", vm.textureSummary)
        vm.setGradientColor("#FF8800")
        vm.set(.glow, 100)
        try equal("#FF8800", vm.gradient?.color)
        vm.setGradientColor("#A855F7")
        try check(vm.gradient?.color == "#A855F7" && vm.scene!.text.contains("\"color\": \"#A855F7\""), "发光的材质改的是光的颜色")
        vm.set(.glow, 0)
        try equal("#A855F7", vm.gradient?.color)
        vm.hasDots = false
        vm.gradientEnabled = false
        try check(!vm.scene!.text.contains("dots") && !vm.scene!.text.contains("gradient"), "关掉纹理")

        vm.set(.outlineWidth, 2)                 // 底板去掉又加回来，描边要重新加
        try check(!vm.outlineCanFlow, "只有一种颜色")
        for _ in 0..<3 { vm.addOutlineMiddle() }
        try check(vm.outlineMiddle.count == 2 && !vm.canAddOutlineMiddle, "中间色最多两个")
        vm.setOutlineMiddle(at: 1, "#FF0000")
        vm.set(.outlineAngle, 45)
        try check(vm.outlineCanFlow && vm.outlineMiddle == ["#FFFFFF", "#FF0000"] && vm.value(.outlineAngle) == 45, "两端相同、中间不同也能流动")
        vm.removeOutlineMiddle()
        vm.removeOutlineMiddle()
        try check(vm.outlineMiddle.isEmpty && !vm.outlineCanFlow, "移除色标")
        m.save()
        try equal(1, m.own.count)
    }
}
