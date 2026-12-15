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
    /// Syzygy 联合推理模式主题色：浅色 #734FD9，深色 #9B7BF7
    static let accent = Color(nsColor: NSColor(name: nil) { appearance in
        let isDark = appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        if isDark {
            return NSColor(red: 0x9B / 255.0, green: 0x7B / 255.0, blue: 0xF7 / 255.0, alpha: 1.0)
        } else {
            return NSColor(red: 0x73 / 255.0, green: 0x4F / 255.0, blue: 0xD9 / 255.0, alpha: 1.0)
        }
    })

    /// 卡片表面色：Syzygy 模式下保持半透明，与原生 grouped Form 一致，让精密星图底纹自然透出
    static func cardSurface(syzygyActive: Bool) -> Color {
        syzygyActive
            ? Color(nsColor: .controlBackgroundColor).opacity(0.64)
            : Color(nsColor: .controlBackgroundColor)
    }

    @MainActor
    static func applyAppAppearance(mode: String, animated: Bool, fromBottomLeft: Bool) {
        let target: NSAppearance? = {
            switch mode {
            case "dark": return NSAppearance(named: .darkAqua)
            case "light": return NSAppearance(named: .aqua)
            default: return nil
            }
        }()

        // 已经处于目标外观时不重复播放动画
        if NSApp.appearance?.name == target?.name {
            return
        }

        let reduceMotion = NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
        guard animated, !reduceMotion,
              let window = NSApp.keyWindow ?? NSApp.windows.first(where: { $0.isVisible && !$0.isSheet }),
              let contentView = window.contentView,
              contentView.bounds.width > 0, contentView.bounds.height > 0,
              let rep = contentView.bitmapImageRepForCachingDisplay(in: contentView.bounds)
        else {
            NSApp.appearance = target
            return
        }

        contentView.cacheDisplay(in: contentView.bounds, to: rep)
        guard let cgImage = rep.cgImage else {
            NSApp.appearance = target
            return
        }

        let overlay = NonInteractiveRippleOverlay(frame: contentView.bounds)
        overlay.autoresizingMask = [.width, .height]
        overlay.wantsLayer = true
        overlay.layer?.contents = cgImage
        overlay.layer?.contentsGravity = .resize
        contentView.addSubview(overlay)

        // 立刻切换底层真实外观，旧主题快照浮在上面，用圆形遮罩扩散揭开新主题
        NSApp.appearance = target

        let bounds = contentView.bounds
        let origin = fromBottomLeft
            ? CGPoint(x: min(160, bounds.width * 0.2), y: 28)
            : CGPoint(x: bounds.width * 0.84, y: bounds.height * 0.86)
        let dx = max(origin.x, bounds.width - origin.x)
        let dy = max(origin.y, bounds.height - origin.y)
        let maxRadius = hypot(dx, dy) + 12

        let startPath = CGMutablePath()
        startPath.addRect(bounds)
        startPath.addEllipse(in: CGRect(x: origin.x - 1, y: origin.y - 1, width: 2, height: 2))

        let endPath = CGMutablePath()
        endPath.addRect(bounds)
        endPath.addEllipse(in: CGRect(x: origin.x - maxRadius, y: origin.y - maxRadius, width: maxRadius * 2, height: maxRadius * 2))

        let maskLayer = CAShapeLayer()
        maskLayer.fillRule = .evenOdd
        maskLayer.path = endPath
        overlay.layer?.mask = maskLayer

        CATransaction.begin()
        CATransaction.setCompletionBlock {
            overlay.removeFromSuperview()
        }

        let pathAnim = CABasicAnimation(keyPath: "path")
        pathAnim.fromValue = startPath
        pathAnim.toValue = endPath
        pathAnim.duration = 0.42
        pathAnim.timingFunction = CAMediaTimingFunction(controlPoints: 0.22, 1.0, 0.36, 1.0)
        maskLayer.add(pathAnim, forKey: "themeRipple")

        let fadeAnim = CABasicAnimation(keyPath: "opacity")
        fadeAnim.fromValue = 1.0
        fadeAnim.toValue = 0.0
        fadeAnim.beginTime = CACurrentMediaTime() + 0.30
        fadeAnim.duration = 0.14
        fadeAnim.fillMode = .forwards
        fadeAnim.isRemovedOnCompletion = false
        overlay.layer?.add(fadeAnim, forKey: "themeRippleFade")

        CATransaction.commit()
    }
}

private final class NonInteractiveRippleOverlay: NSView {
    override func hitTest(_ point: NSPoint) -> NSView? { nil }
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
