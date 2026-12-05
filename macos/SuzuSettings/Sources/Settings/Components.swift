// 各设置页共用的小组件。
import AppKit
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

struct SettingsSymbol: View {
    let name: String

    var body: some View {
        Image(systemName: name)
            .font(.system(size: 18, weight: .medium))
            .foregroundStyle(Color.accentColor)
            .frame(width: 42, height: 42)
            .background(Color.accentColor.opacity(0.12), in: RoundedRectangle(cornerRadius: 10))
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
