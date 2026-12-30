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

    /// Syzygy 联合推理模式主题色（NSColor 版，供 AppKit 自绘使用）
    static let accentNSColor = dynamicNSColor(
        light: (0x4F / 255.0, 0x80 / 255.0, 0xCF / 255.0, 1.0),
        dark: { NSColor(srgbRed: 0x9B / 255.0, green: 0x7B / 255.0, blue: 0xF7 / 255.0, alpha: 1.0) }
    )

    /// Syzygy 联合推理模式主题色：浅色 #4F80CF（与官网暖纸亮色一致），深色 #9B7BF7
    static let accent = Color(nsColor: accentNSColor)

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

/// 仅用于星图上方的设置主页面。
struct SettingsForm<Content: View>: View {
    @ViewBuilder var content: Content

    var body: some View {
        Form { content }.formStyle(SettingsFormStyle())
    }
}

/// 绘境右侧的检查器，沿用系统分组表单。
struct InspectorForm<Content: View>: View {
    @Environment(\.syzygyActive) private var syzygyActive
    @ViewBuilder var content: Content

    var body: some View {
        Form {
            content.listRowBackground(syzygyActive ? SyzygyTheme.cardSurface(syzygyActive: true) : nil)
        }
        .formStyle(.grouped)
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

    @Environment(\.colorScheme) private var colorScheme
    @State private var text = ""
    @FocusState private var focused: Bool
    @State private var owner = Owner()

    var body: some View {
        let fill: Color = colorScheme == .dark ? Color.primary.opacity(0.065) : Color.white.opacity(0.82)
        let border: Color = colorScheme == .dark ? Color.primary.opacity(0.09) : Color.black.opacity(0.11)
        TextField(title, text: $text, prompt: Text(placeholder))
            .labelsHidden()
            .textFieldStyle(.plain)
            .font(.callout.monospacedDigit())
            .foregroundStyle(Color.primary)
            .multilineTextAlignment(.trailing)
            .padding(.horizontal, 7)
            .padding(.vertical, 3)
            .frame(width: 60)
            .background(fill, in: RoundedRectangle(cornerRadius: 6))
            .overlay(
                RoundedRectangle(cornerRadius: 6)
                    .stroke(
                        focused ? AnyShapeStyle(.tint.opacity(0.65)) : AnyShapeStyle(border),
                        lineWidth: 1
                    )
            )
            .focused($focused)
            .onSubmit(apply)
            .onChange(of: focused) { _, isFocused in
                if !isFocused { apply() }
            }
            // 光标还在框里时数值被别处改了（拖滑块、点预设、撤销），也跟着换，免得离开时把旧数字写回去
            .onChange(of: value) { _, newValue in text = Self.format(newValue, step: step) }
            .onChange(of: text) { _, typed in
                if focused, typed != Self.format(value, step: step) { Self.pending = (owner, apply) } else { forget() }
            }
            .onAppear { text = Self.format(value, step: step) }
            .onDisappear(perform: forget)
            .help(placeholder)
            .accessibilityLabel(title)
            .accessibilityValue(Self.format(value, step: step))
    }

    private var placeholder: String {
        let bounds = "\(Self.format(range.lowerBound, step: step))–\(Self.format(range.upperBound, step: step))"
        guard let defaultValue else { return String(localized: "范围 \(bounds)") }
        return String(localized: "默认 \(Self.format(defaultValue, step: step))，范围 \(bounds)")
    }

    private func forget() { if Self.pending?.owner === owner { Self.pending = nil } }

    private func apply() {
        forget()
        // 只是点进来看了一眼，不能因为取整改掉原来的值
        guard text != Self.format(value, step: step) else { return }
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

    private final class Owner {}
    /// 输到一半、还没有生效的那个输入框
    private static var pending: (owner: Owner, apply: () -> Void)?

    /// 先让输到一半的数字生效。点图标和按钮不会让输入框失去焦点，要换掉输入框之前先调用，不然数字就丢了
    static func commitPending() {
        let apply = pending?.apply
        pending = nil
        apply?()
    }

    static func format(_ value: Double, step: Double) -> String {
        if step >= 1 { return String(format: "%.0f", value) }
        if abs(step * 10 - (step * 10).rounded()) < 1e-9 { return String(format: "%.1f", value) }
        // 步长 0.25、0.05 这类要两位小数才写得准
        let text = String(format: "%.2f", value)
        return step >= 0.05 && text.hasSuffix("0") ? String(text.dropLast()) : text
    }
}
