import SwiftUI

/// 一个场景能做的事：恢复默认、另存为、重命名、删除。在属性栏“以前做的场景”的“···”里。
/// 除了删除都作用在当前场景上，所以先换到这一个
struct SceneMenuItems: View {
    let studio: SceneStudio
    let entry: SceneStudio.Entry
    @Binding var task: SceneTask?

    var body: some View {
        if entry.draftID != nil {
            Button("恢复默认") { studio.selectScene(entry.target); studio.restoreScene() }
        }
        if !entry.target.isEmpty {
            Button("另存为…") { studio.selectScene(entry.target); task = .saveAs }
        }
        if entry.canDelete {
            if !entry.id.isEmpty, SceneIdentity(entry.id).owner == .own {
                Button("重命名…") { studio.selectScene(entry.target); task = .rename }
            }
            Button("删除…", role: .destructive) { task = .delete(entry) }
        }
    }
}

/// 菜单里要再问一句的操作
enum SceneTask: Equatable { case saveAs, rename, delete(SceneStudio.Entry) }

extension View {
    /// 场景菜单要用的对话框
    func sceneTasks(_ studio: SceneStudio, _ task: Binding<SceneTask?>) -> some View { modifier(SceneTaskDialogs(studio: studio, task: task)) }
}

private struct SceneTaskDialogs: ViewModifier {
    let studio: SceneStudio
    @Binding var task: SceneTask?
    @State private var name = ""

    private func shows(_ t: SceneTask) -> Binding<Bool> { Binding(get: { task == t }, set: { if !$0, task == t { task = nil } }) }
    private var deleting: SceneStudio.Entry? { if case .delete(let e) = task { e } else { nil } }

    func body(content: Content) -> some View {
        content
            .onChange(of: task) {
                switch task {
                case .saveAs: name = studio.suggestedName
                case .rename: name = studio.sceneName
                default: break
                }
            }
            .alert("另存为", isPresented: shows(.saveAs)) {
                TextField("名称", text: $name)
                Button("保存") { studio.saveScene(as: name) }
                Button("取消", role: .cancel) {}
            }
            .alert("重命名场景", isPresented: shows(.rename)) {
                TextField("名称", text: $name)
                Button("确定") { studio.renameScene(name) }
                Button("取消", role: .cancel) {}
            }
            .confirmationDialog("删除场景“\(deleting?.name ?? "")”？", isPresented: Binding(get: { deleting != nil }, set: { if !$0 { task = nil } }),
                                presenting: deleting) { e in
                Button("删除", role: .destructive) { studio.deleteScene(e.id) }
                Button("取消", role: .cancel) {}
            } message: { _ in
                Text("删除后无法撤销。已保存的主题不受影响。")
            }
    }
}
