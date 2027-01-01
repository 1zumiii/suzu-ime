import SwiftUI

/// 设置程序统一的浮动通知：窗口底部居中的胶囊，几秒后自动淡出。
/// 用于操作结果这类一次性的提示（已保存、已导出、同步完成、某操作失败）；
/// 表单里需要一直看得到的问题（读取失败、输入不合法）仍然就地显示。
@MainActor
final class AppToast: ObservableObject {
    static let shared = AppToast()

    enum Style {
        case info, success, error
        /// 进行中：不自动消失，等结果提示替换
        case progress
    }

    struct Item: Equatable {
        let id = UUID()
        let text: String
        let style: Style
        var action: Action?

        static func == (a: Item, b: Item) -> Bool { a.id == b.id }
    }

    /// 提示上的按钮，如“撤销”
    struct Action {
        let title: String
        let run: @MainActor () -> Void
    }

    @Published private(set) var current: Item?
    private var dismissTask: Task<Void, Never>?

    func show(_ text: String, _ style: Style = .info, action: Action? = nil) {
        let text = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return }
        // 同一条提示连着来（两处都报了同一件事）：只重新计时。带按钮的每次都换新，按钮对应的是这一次操作
        let same = current.flatMap { $0.text == text && $0.style == style && $0.action == nil && action == nil ? $0 : nil }
        let item = same ?? Item(text: text, style: style, action: action)
        if current != item { withAnimation(.easeOut(duration: 0.2)) { current = item } }
        dismissTask?.cancel()
        guard style != .progress else { return }
        // 字多的多留一会儿：2.5 秒起，每多 20 个字加 1 秒，最多 6 秒。带按钮的固定 6 秒
        let seconds = action == nil ? min(6, 2.5 + Double(text.count) / 20) : 6
        dismissTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(seconds))
            guard !Task.isCancelled, let self, self.current?.id == item.id else { return }
            withAnimation(.easeIn(duration: 0.25)) { self.current = nil }
        }
    }

    /// 按下提示上的按钮：收起提示，再执行
    func perform(_ item: Item) {
        guard current == item, let action = item.action else { return }
        dismissTask?.cancel()
        withAnimation(.easeIn(duration: 0.2)) { current = nil }
        action.run()
    }

    /// 结束进行中的提示（操作被取消、没有结果要报时）
    func dismissProgress() {
        guard current?.style == .progress else { return }
        withAnimation(.easeIn(duration: 0.2)) { current = nil }
    }
}

/// 挂在详情栏底部的通知层
struct AppToastHost: View {
    @ObservedObject var toast = AppToast.shared
    /// 页面底部有按钮栏时由页面报上来（见 appToastClearance），通知抬到按钮栏上方
    var clearance: CGFloat = 0

    var body: some View {
        ZStack {
            if let item = toast.current {
                HStack(spacing: 9) {
                    icon(item.style)
                    Text(item.text)
                        .font(.pageCallout.weight(.medium))
                        .foregroundStyle(.primary)
                        .lineLimit(3)
                        .multilineTextAlignment(.leading)
                        .accessibilityAddTraits(.isStaticText)
                    if let action = item.action {
                        Button(action.title) { toast.perform(item) }
                            .buttonStyle(.link)
                            .font(.pageCallout.weight(.semibold))
                            .padding(.leading, 5)
                    }
                }
                .padding(.horizontal, 20)
                .padding(.vertical, 12)
                .background(.ultraThinMaterial, in: Capsule())
                .overlay(Capsule().strokeBorder(Color.primary.opacity(0.12), lineWidth: 1))
                .shadow(color: .black.opacity(0.25), radius: 12, y: 4)
                .frame(maxWidth: 560)
                .padding(.bottom, max(40, clearance + 16))
                .transition(.opacity.combined(with: .move(edge: .bottom)))
                .id(item.id)
                .accessibilityElement(children: item.action == nil ? .combine : .contain)
                .allowsHitTesting(item.action != nil)   // 没有按钮时不挡下面的内容
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottom)
    }

    @ViewBuilder
    private func icon(_ style: AppToast.Style) -> some View {
        switch style {
        case .info: EmptyView()
        case .success:
            Image(systemName: "checkmark.circle.fill").font(.pageBody).foregroundStyle(.green)
        case .error:
            Image(systemName: "exclamationmark.triangle.fill").font(.pageBody).foregroundStyle(.orange)
        case .progress:
            ProgressView().controlSize(.small)
        }
    }
}

/// 页面底部按钮栏的高度，浮动通知据此避开
struct AppToastClearanceKey: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value = max(value, nextValue()) }
}

extension View {
    /// 页面底部有固定按钮栏时调用，浮动通知会显示在按钮栏上方
    func appToastClearance(_ height: CGFloat) -> some View {
        preference(key: AppToastClearanceKey.self, value: height)
    }
}
