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
              contentView.bounds.width > 0, contentView.bounds.height > 0
        else {
            NSApp.appearance = target
            return
        }

        // 1. 让 CoreAnimation 合成器对整窗做平滑 0.38s GPU 叠化，避免瞬切生硬感
        contentView.wantsLayer = true
        let fade = CATransition()
        fade.type = .fade
        fade.duration = 0.38
        fade.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
        contentView.layer?.add(fade, forKey: "suzuThemeCrossfade")

        // 2. 叠加一层从按钮/星云角落扩散的柔光波纹（切暗色用星云紫，切亮色用暖日光金）
        let isToDark = (mode == "dark")
        let bounds = contentView.bounds
        let origin = fromBottomLeft
            ? CGPoint(x: min(160, bounds.width * 0.2), y: 28)
            : CGPoint(x: bounds.width * 0.84, y: bounds.height * 0.86)
        let dx = max(origin.x, bounds.width - origin.x)
        let dy = max(origin.y, bounds.height - origin.y)
        let maxRadius = hypot(dx, dy) + 24

        let overlay = NonInteractiveRippleOverlay(frame: bounds)
        overlay.autoresizingMask = [.width, .height]
        overlay.wantsLayer = true
        contentView.addSubview(overlay)

        let waveColor = isToDark
            ? NSColor(red: 0.48, green: 0.34, blue: 0.92, alpha: 0.22).cgColor
            : NSColor(red: 0.98, green: 0.78, blue: 0.34, alpha: 0.20).cgColor
        let ringColor = isToDark
            ? NSColor(red: 0.68, green: 0.54, blue: 1.0, alpha: 0.45).cgColor
            : NSColor(red: 0.98, green: 0.72, blue: 0.22, alpha: 0.42).cgColor

        let startCircle = CGPath(ellipseIn: CGRect(x: origin.x - 4, y: origin.y - 4, width: 8, height: 8), transform: nil)
        let endCircle = CGPath(ellipseIn: CGRect(x: origin.x - maxRadius, y: origin.y - maxRadius, width: maxRadius * 2, height: maxRadius * 2), transform: nil)

        let waveLayer = CAShapeLayer()
        waveLayer.frame = bounds
        waveLayer.fillColor = waveColor
        waveLayer.strokeColor = ringColor
        waveLayer.lineWidth = 1.5
        waveLayer.path = endCircle
        waveLayer.opacity = 0
        overlay.layer?.addSublayer(waveLayer)

        // 触发真实主题切换（由上方的 CATransition 平滑叠化）
        NSApp.appearance = target

        CATransaction.begin()
        CATransaction.setCompletionBlock {
            overlay.removeFromSuperview()
        }

        let expand = CABasicAnimation(keyPath: "path")
        expand.fromValue = startCircle
        expand.toValue = endCircle
        expand.duration = 0.48
        expand.timingFunction = CAMediaTimingFunction(controlPoints: 0.20, 0.95, 0.32, 1.0)
        waveLayer.add(expand, forKey: "waveExpand")

        let opacityAnim = CAKeyframeAnimation(keyPath: "opacity")
        opacityAnim.values = [0.0, 1.0, 0.7, 0.0]
        opacityAnim.keyTimes = [0.0, 0.14, 0.55, 1.0]
        opacityAnim.duration = 0.48
        opacityAnim.fillMode = .forwards
        opacityAnim.isRemovedOnCompletion = false
        waveLayer.add(opacityAnim, forKey: "waveOpacity")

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
