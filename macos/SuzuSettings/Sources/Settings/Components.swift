// 各设置页共用的小组件。
import AppKit
import QuartzCore
import SwiftUI

struct NoInitialFocus<Trigger: Equatable>: NSViewRepresentable {
    let trigger: Trigger

    func makeNSView(context: Context) -> NSView {
        let view = NSView()
        clear(from: view)
        return view
    }

    func updateNSView(_ view: NSView, context: Context) {
        guard context.coordinator.last != trigger else { return }
        context.coordinator.last = trigger
        clear(from: view)
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    final class Coordinator {
        var last: Trigger?
    }

    private func clear(from view: NSView) {
        // 等这一轮布局里 AppKit 选好初始焦点之后再清掉。
        DispatchQueue.main.async {
            guard let window = view.window, window.firstResponder is NSText || window.firstResponder is NSTextField
            else { return }
            window.makeFirstResponder(nil)
        }
    }
}

private struct SyzygyActiveKey: EnvironmentKey {
    static let defaultValue: Bool = false
}

extension EnvironmentValues {
    var syzygyActive: Bool {
        get { self[SyzygyActiveKey.self] }
        set { self[SyzygyActiveKey.self] = newValue }
    }
}

enum SyzygyTheme {
    private static func dynamicColor(
        light: (CGFloat, CGFloat, CGFloat, CGFloat),
        dark: @escaping () -> NSColor
    ) -> Color {
        Color(nsColor: dynamicNSColor(light: light, dark: dark))
    }

    private static func dynamicNSColor(
        light: (CGFloat, CGFloat, CGFloat, CGFloat),
        dark: @escaping () -> NSColor
    ) -> NSColor {
        NSColor(name: nil) { appearance in
            if appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua {
                return dark()
            }
            return NSColor(srgbRed: light.0, green: light.1, blue: light.2, alpha: light.3)
        }
    }

    /// Syzygy 联合推理模式主题色：浅色 #4F80CF（与官网暖纸亮色一致），深色 #9B7BF7
    static let accent = dynamicColor(
        light: (0x4F / 255.0, 0x80 / 255.0, 0xCF / 255.0, 1.0),
        dark: { NSColor(srgbRed: 0x9B / 255.0, green: 0x7B / 255.0, blue: 0xF7 / 255.0, alpha: 1.0) }
    )

    /// 胶囊渐变深色端：浅色 #3D6CB8，深色 #613BC7
    static let accentDeep = dynamicColor(
        light: (0x3D / 255.0, 0x6C / 255.0, 0xB8 / 255.0, 1.0),
        dark: { NSColor(srgbRed: 0x61 / 255.0, green: 0x3B / 255.0, blue: 0xC7 / 255.0, alpha: 1.0) }
    )

    /// 浅色暖纸详情底色 #F6F4EF；深色沿用系统窗口底色
    static let detailBase = dynamicColor(
        light: (0xF6 / 255.0, 0xF4 / 255.0, 0xEF / 255.0, 1.0),
        dark: { .windowBackgroundColor }
    )

    /// 窗口与标题栏底色：浅色暖米 #F0EEE8，深色沿用系统窗口底色
    static let windowBackgroundNSColor = dynamicNSColor(
        light: (0xF0 / 255.0, 0xEE / 255.0, 0xE8 / 255.0, 1.0),
        dark: { .windowBackgroundColor }
    )

    /// 浅色侧栏纵向暖石渐变 #F1EFE9 -> #EBE8E0
    static let sidebarTop = Color(red: 0xF1 / 255.0, green: 0xEF / 255.0, blue: 0xE9 / 255.0)
    static let sidebarBottom = Color(red: 0xEB / 255.0, green: 0xE8 / 255.0, blue: 0xE0 / 255.0)

    /// 预览槽底色：浅色暖米灰 #E8E5DD，深色沿用暗炭灰
    static let previewWell = dynamicColor(
        light: (0xE8 / 255.0, 0xE5 / 255.0, 0xDD / 255.0, 1.0),
        dark: { NSColor(srgbRed: 0.14, green: 0.14, blue: 0.16, alpha: 1.0) }
    )

    /// 亮色候选框预览槽底色（供固定浅色预览模式使用）
    static let lightPreviewWell = Color(red: 0xE8 / 255.0, green: 0xE5 / 255.0, blue: 0xDD / 255.0)

    /// 原生分组表单和自绘卡片共用底色，压低正文下方的星图对比度。
    static func cardSurface(syzygyActive: Bool) -> Color {
        guard syzygyActive else { return Color(nsColor: .controlBackgroundColor) }
        return dynamicColor(
            light: (0xFF / 255.0, 0xFE / 255.0, 0xFB / 255.0, 0.84),
            dark: { NSColor.controlBackgroundColor.withAlphaComponent(0.64) }
        )
    }

    /// 画廊卡片底色：浅色为暖白卡片，深色保持半透明微亮
    static func galleryCardSurface(hovered: Bool) -> Color {
        dynamicColor(
            light: (0xFF / 255.0, 0xFE / 255.0, 0xFB / 255.0, hovered ? 0.94 : 0.84),
            dark: { NSColor.labelColor.withAlphaComponent(hovered ? 0.055 : 0.035) }
        )
    }

    /// 画廊卡片常规描边：浅色为暖灰细线，深色保持原有弱描边
    static func galleryCardBorder(hovered: Bool) -> Color {
        dynamicColor(
            light: (88 / 255.0, 82 / 255.0, 74 / 255.0, hovered ? 0.22 : 0.12),
            dark: { NSColor.labelColor.withAlphaComponent(hovered ? 0.16 : 0.09) }
        )
    }

    @MainActor
    static func applyAppAppearance(mode: String) {
        let target: NSAppearance? = {
            switch mode {
            case "dark": return NSAppearance(named: .darkAqua)
            case "light": return NSAppearance(named: .aqua)
            default: return nil
            }
        }()
        if NSApp.appearance?.name != target?.name {
            NSApp.appearance = target
        }
    }
}

/// 仅用于星图上方的设置主页面。普通模式保留系统默认行背景。
struct SettingsForm<Content: View>: View {
    @Environment(\.syzygyActive) private var syzygyActive
    @ViewBuilder var content: Content

    var body: some View {
        Form {
            content.listRowBackground(syzygyActive ? SyzygyTheme.cardSurface(syzygyActive: true) : nil)
        }
        .formStyle(.grouped)
    }
}

/// 可以折叠的表单分组：收起时仍是一张卡片，只留标题行；展开后设置项接在标题行下面。
/// 收起时标题行右侧显示当前设置的摘要。展开状态按 id 记住；locked 只锁住组内设置项，标题行仍可点击。
struct FoldSection<Content: View, Footer: View>: View {
    let title: LocalizedStringKey
    let summary: String?
    let locked: Bool
    @AppStorage private var expanded: Bool
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    private let content: Content
    private let footer: Footer

    init(_ title: LocalizedStringKey, id: String, summary: String? = nil, expanded: Bool = false, locked: Bool = false,
         @ViewBuilder content: () -> Content, @ViewBuilder footer: () -> Footer) {
        self.title = title
        self.summary = summary
        self.locked = locked
        _expanded = AppStorage(wrappedValue: expanded, "settings.fold.\(id)")
        self.content = content()
        self.footer = footer()
    }

    var body: some View {
        Section {
            Button {
                if reduceMotion {
                    expanded.toggle()
                } else {
                    withAnimation(.snappy(duration: 0.22)) { expanded.toggle() }
                }
            } label: {
                HStack(spacing: 10) {
                    Text(title)
                        .font(.body.weight(.semibold))
                        .foregroundStyle(.primary)
                    Spacer(minLength: 12)
                    if !expanded, let summary, !summary.isEmpty {
                        Text(summary)
                            .foregroundStyle(.secondary)
                            .lineLimit(1)
                            .truncationMode(.middle)
                    }
                    Image(systemName: "chevron.right")
                        .font(.footnote.weight(.semibold))
                        .foregroundStyle(.secondary)
                        .rotationEffect(.degrees(expanded ? 90 : 0))
                        .accessibilityHidden(true)
                }
                .padding(.vertical, 3)
                .frame(maxWidth: .infinity, alignment: .leading)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(Text(title))
            .accessibilityValue(expanded ? Text("已展开") : Text("已收起"))
            .accessibilityHint(Text("展开或收起这一组设置"))
            if expanded { content.disabled(locked) }
        } footer: {
            if expanded { footer }
        }
    }
}

extension FoldSection where Footer == EmptyView {
    init(_ title: LocalizedStringKey, id: String, summary: String? = nil, expanded: Bool = false, locked: Bool = false,
         @ViewBuilder content: () -> Content) {
        self.init(title, id: id, summary: summary, expanded: expanded, locked: locked, content: content,
                  footer: { EmptyView() })
    }
}

struct SettingsSymbol: View {
    let name: String
    @Environment(\.syzygyActive) private var syzygyActive

    var body: some View {
        let tintColor = syzygyActive ? SyzygyTheme.accent : Color.accentColor
        Image(systemName: name)
            .font(.system(size: 18, weight: .medium))
            .foregroundStyle(tintColor)
            .frame(width: 42, height: 42)
            .background(tintColor.opacity(0.12), in: RoundedRectangle(cornerRadius: 10))
            .accessibilityHidden(true)
    }
}


// MARK: - 数字输入框

/// 和步进器、滑杆配对的数字输入框：直接输入目标值，回车或离开输入框时生效。
/// 超出范围时取最近的边界，并按步长取整；输入无法解析时恢复原值。
struct NumericField: View {
    let title: String
    let value: Double
    let range: ClosedRange<Double>
    let step: Double
    var defaultValue: Double?
    let commit: (Double) -> Void

    @State private var text = ""
    @FocusState private var focused: Bool

    var body: some View {
        TextField(title, text: $text, prompt: Text(placeholder))
            .labelsHidden()
            .textFieldStyle(.roundedBorder)
            .multilineTextAlignment(.trailing)
            .monospacedDigit()
            .frame(width: 64)
            .focused($focused)
            .onSubmit(apply)
            .onChange(of: focused) { _, isFocused in
                if !isFocused { apply() }
            }
            .onChange(of: value) { _, newValue in
                if !focused { text = Self.format(newValue, step: step) }
            }
            .onAppear { text = Self.format(value, step: step) }
            .help(placeholder)
            .accessibilityLabel(title)
            .accessibilityValue(Self.format(value, step: step))
    }

    private var placeholder: String {
        let bounds = "\(Self.format(range.lowerBound, step: step))–\(Self.format(range.upperBound, step: step))"
        guard let defaultValue else { return String(localized: "范围 \(bounds)") }
        return String(localized: "默认 \(Self.format(defaultValue, step: step))，范围 \(bounds)")
    }

    private func apply() {
        let normalized = text.trimmingCharacters(in: .whitespaces).replacingOccurrences(of: "，", with: ".")
        guard let parsed = Double(normalized), parsed.isFinite else {
            text = Self.format(value, step: step)
            return
        }
        var next = min(max(parsed, range.lowerBound), range.upperBound)
        if step > 0 {
            next = range.lowerBound + ((next - range.lowerBound) / step).rounded() * step
            next = min(next, range.upperBound)
        }
        text = Self.format(next, step: step)
        if next != value { commit(next) }
    }

    static func format(_ value: Double, step: Double) -> String {
        if step >= 1 { return String(format: "%.0f", value) }
        if step < 0.05 { return String(format: "%.2f", value) }
        return String(format: "%.1f", value)
    }
}
