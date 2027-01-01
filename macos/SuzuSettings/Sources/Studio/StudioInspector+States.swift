import AppKit
import SwiftUI
import UniformTypeIdentifiers

/// 属性栏里的状态机：选一个状态改它的样子。增删状态和切换条件在 StateMachineView
extension AppearanceForm {
    @ViewBuilder func stateRows(_ id: String, _ kind: ScenePartKind) -> some View {
        let names = studio.stateNames, shown = studio.shownState
        Picker("当前状态", selection: Binding(get: { studio.shownState ?? -1 }, set: { studio.shownState = $0 < 0 ? nil : $0 })) {
            Text("自动运行").tag(-1)
            ForEach(names.indices, id: \.self) { Text($0 == 0 ? String(localized: "\(names[$0])（默认）") : names[$0]).tag($0) }
        }
        if let i = shown, names.indices.contains(i) {
            let path = ["states", "\(i)"]
            CommitField(title: String(localized: "名称"), text: names[i]) { studio.renameState(i, $0) }
            if kind == .sprite {
                CommitField(title: String(localized: "帧序列（共 \(studio.spriteFrames) 帧）"), text: studio.stateFrames(i)) { studio.setStateFrames(i, $0) }
                propRow(String(localized: "播放速度"), path + ["fps"], studio.number(["fps"], 0), 0...30, step: 0.5, unit: String(localized: "帧/秒"))
                flagRow(String(localized: "循环播放"), path + ["loop"], true)
                Button("导入帧…") { Self.pickStateArt(studio, i) }
            }
            poseRows(path, kind)
            propRow(String(localized: "过渡时长"), path + ["ease"], 0.12, 0...5, step: 0.01, unit: "s")
            Picker("缓动", selection: word(path + ["feel"], "smooth")) {
                Text("平滑").tag("smooth")
                Text("回弹").tag("bounce")
                Text("快速").tag("snappy")
            }
            advanced(in: id) { poseDetails(path, kind) }
        }
        Button("在底部工作区编辑状态机") {
            UserDefaults.standard.set(StudioPanel.Tab.states.rawValue, forKey: "studio.tab")
            UserDefaults.standard.set(true, forKey: "studio.drawerOpen")
        }
    }

    @MainActor private static func pickStateArt(_ studio: SceneStudio, _ i: Int) {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.png, .gif, .webP, .bmp, .tiff]
        panel.message = String(localized: "请选择图片或动图，超过 128×64 像素时会缩小。")
        panel.begin { response in
            guard response == .OK, let url = panel.url else { return }
            studio.importStateArt(i, url)
        }
    }
}

/// 回车或离开时才生效的输入框，没被接受时恢复原样
private struct CommitField: View {
    let title: String, text: String
    let commit: (String) -> Void
    @State private var draft = ""
    @FocusState private var focused: Bool

    var body: some View {
        LabeledContent(title) {
            TextField(title, text: $draft)
                .labelsHidden()
                .textFieldStyle(.plain)
                .focused($focused)
                .padding(.horizontal, 7)
                .frame(height: StudioLook.row)
                .studioField(focused: focused)
        }
            .onAppear { draft = text }
            .onChange(of: text) { draft = text }
            .onSubmit(finish)
            .onChange(of: focused) { if !focused { finish() } }
    }
    private func finish() {
        if draft != text { commit(draft) }
        // 改动写进去后 text 会跟着变；没变就是没收
        DispatchQueue.main.async { draft = text }
    }
}
