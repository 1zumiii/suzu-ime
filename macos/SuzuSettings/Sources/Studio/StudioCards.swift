import AppKit
import SwiftUI

/// 设置窗口共用的颜色和绘境的尺寸：侧栏、卡片、顶栏、大纲、属性都从这里取，才是一整套
enum StudioLook {
    private static func pair(_ light: UInt32, _ dark: UInt32, lightAlpha: CGFloat = 1, darkAlpha: CGFloat = 1) -> Color {
        Color(nsColor: nsPair(light, dark, lightAlpha: lightAlpha, darkAlpha: darkAlpha))
    }
    private static func nsPair(_ light: UInt32, _ dark: UInt32, lightAlpha: CGFloat = 1, darkAlpha: CGFloat = 1) -> NSColor {
        func color(_ v: UInt32, _ a: CGFloat) -> NSColor {
            NSColor(srgbRed: CGFloat(v >> 16 & 0xFF) / 255, green: CGFloat(v >> 8 & 0xFF) / 255, blue: CGFloat(v & 0xFF) / 255, alpha: a)
        }
        let l = color(light, lightAlpha), d = color(dark, darkAlpha)
        return NSColor(name: nil) { $0.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua ? d : l }
    }

    static let panelNSColor = nsPair(0xF6F4EF, 0x191920)
    static let panel = Color(nsColor: panelNSColor)
    static let bar = pair(0xF0EEE8, 0x1D1D25)
    static let card = pair(0xFFFEFB, 0x22222B)
    static let cardHover = pair(0xFFFFFF, 0x282833)
    static let field = pair(0xF7F5F0, 0x14141A)
    static let line = pair(0x58524A, 0xFFFFFF, lightAlpha: 0.14, darkAlpha: 0.085)

    /// 行标题占的宽度，五个字以内的滑杆和输入框都对得齐
    static let label: CGFloat = 64
    static let row: CGFloat = 24
}

extension View {
    /// 凹下去的输入框底
    func studioField(focused: Bool = false) -> some View {
        background(StudioLook.field, in: RoundedRectangle(cornerRadius: 5))
            .overlay(RoundedRectangle(cornerRadius: 5).strokeBorder(focused ? SyzygyTheme.accent.opacity(0.7) : StudioLook.line, lineWidth: 1))
    }

    /// 一行左边的标题。放不下五个字的把右边往后推，不截断
    func studioLabel() -> some View {
        font(.system(size: 11.5))
            .foregroundStyle(.secondary)
            .lineLimit(1)
            .fixedSize()
            .frame(minWidth: StudioLook.label, alignment: .leading)
    }
}

extension ContainerValues {
    @Entry var studioBare = false      // 不要卡片底，自己画的整行按钮用
    @Entry var studioFold = false      // 卡片里的折叠行，上面加一道细线
}

/// 属性栏的卡片表单：一个 Section 一张卡片，Section 的标题就是卡片的标题栏
struct StudioFormStyle: FormStyle {
    /// 布局自检用：给每一行垫一个看不见的视图，量得到行高
    @MainActor static var marksRows = false

    func makeBody(configuration: Configuration) -> some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 8) {
                ForEach(sections: configuration.content) { section in
                    if section.content.first?.containerValues.studioBare == true {
                        section.content
                    } else if !section.header.isEmpty || !section.content.isEmpty {
                        card(section)
                    }
                    if !section.footer.isEmpty {
                        VStack(alignment: .leading) { section.footer }
                            .font(.system(size: 10.5))
                            .foregroundStyle(.secondary)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 4)
                    }
                }
            }
            .padding(.horizontal, 10)
            .padding(.top, 10)
            .padding(.bottom, 16)
        }
        .font(.system(size: 11.5))
        .controlSize(.small)
        .labeledContentStyle(StudioRowStyle())
        .toggleStyle(StudioToggleStyle())
    }

    private func card(_ section: SectionConfiguration) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            if !section.header.isEmpty {
                HStack(spacing: 6) { section.header }
                    .font(.system(size: 12, weight: .semibold))
                    .frame(maxWidth: .infinity, minHeight: 32, alignment: .leading)
                    .padding(.horizontal, 10)
                    .background(Color.primary.opacity(0.018))
                if !section.content.isEmpty { StudioLook.line.opacity(0.7).frame(height: 1) }
            }
            if !section.content.isEmpty {
                VStack(alignment: .leading, spacing: 7) {
                    ForEach(section.content) { row in
                        if row.containerValues.studioFold, row.id != section.content.first?.id {
                            StudioLook.line.opacity(0.7).frame(height: 1)
                        }
                        row
                            .frame(maxWidth: .infinity, minHeight: StudioLook.row, alignment: .leading)
                            .background { if Self.marksRows { StudioRowMark() } }
                    }
                }
                .padding(.horizontal, 10)
                .padding(.vertical, 8)
            }
        }
        .background(StudioLook.card)
        .clipShape(RoundedRectangle(cornerRadius: 9))
        .overlay(RoundedRectangle(cornerRadius: 9).strokeBorder(StudioLook.line, lineWidth: 1))
    }
}

struct StudioRowMark: NSViewRepresentable {
    final class Mark: NSView {}
    func makeNSView(context: Context) -> Mark { Mark() }
    func updateNSView(_ view: Mark, context: Context) {}
}

/// 标题和说明。只有标题时占固定宽度，右边的控件对齐
private struct StudioRowStyle: LabeledContentStyle {
    func makeBody(configuration: Configuration) -> some View {
        HStack(spacing: 8) {
            Group(subviews: configuration.label) { parts in
                if parts.count > 1 {
                    StudioRowText(parts: parts)
                    Spacer(minLength: 0)
                    configuration.content
                } else {
                    parts.first?.studioLabel()
                    HStack(spacing: 6) { configuration.content }.frame(maxWidth: .infinity, alignment: .leading)
                }
            }
        }
    }
}

private struct StudioRowText: View {
    let parts: SubviewsCollection

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            parts.first?.foregroundStyle(.secondary)
            ForEach(parts.dropFirst()) { $0.font(.system(size: 10.5)).foregroundStyle(.tertiary) }
        }
    }
}

private struct StudioToggleStyle: ToggleStyle {
    func makeBody(configuration: Configuration) -> some View {
        HStack(spacing: 8) {
            Group(subviews: configuration.label) { StudioRowText(parts: $0) }
            Spacer(minLength: 8)
            Toggle(isOn: configuration.$isOn) { configuration.label }
                .labelsHidden()
                .toggleStyle(.switch)
                .controlSize(.mini)
        }
    }
}

/// 一张可以收起的卡片：图标、标题、来源，效果的右边还有试播和移除
struct StudioCard<Rows: View>: View {
    let studio: SceneStudio
    let title: String
    let icon: StudioIcon
    var note = ""
    var bare = false      // 没有参数，只有标题栏
    var keep = EffectKeeper()
    var play: (() -> Void)?
    var remove: (() -> Void)?
    @ViewBuilder let rows: () -> Rows

    var body: some View {
        let open = studio.opensAll || !studio.openGroups.contains("-" + title)   // 加上就是要调，默认展开
        Section {
            if open, !bare { Group { rows() }.environment(\.keepEffect, keep) }
        } header: {
            Button { studio.setOpen("-" + title, open) } label: {
                HStack(spacing: 6) {
                    Image(systemName: "chevron.right")
                        .font(.system(size: 9, weight: .semibold))
                        .foregroundStyle(.secondary)
                        .rotationEffect(.degrees(open ? 90 : 0))
                        .frame(width: 10)
                        .opacity(bare ? 0 : 1)
                    Image(systemName: icon.symbol)
                        .font(.system(size: 11, weight: .medium))
                        .foregroundStyle(icon.tint)
                        .frame(width: 16)
                    Text(title)
                    Spacer(minLength: 8)
                    Text(note).font(.system(size: 11)).foregroundStyle(.tertiary).lineLimit(1)
                }
                .frame(minHeight: 32)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .allowsHitTesting(!bare)
            .accessibilityLabel(title)
            .accessibilityValue(bare ? note : [open ? String(localized: "已展开") : String(localized: "已收起"), note].filter { !$0.isEmpty }.joined(separator: "，"))
            if let play { action("play.fill", String(localized: "预览 \(title)"), tint: SyzygyTheme.accent, play) }
            if let remove { action("minus", String(localized: "移除 \(title)"), tint: .secondary, remove) }
        }
    }

    private func action(_ symbol: String, _ name: String, tint: Color, _ run: @escaping () -> Void) -> some View {
        Button(action: run) {
            Label(name, systemImage: symbol)
                .labelStyle(.iconOnly)
                .font(.system(size: 10, weight: .medium))
                .foregroundStyle(tint)
                .frame(width: 20, height: 22)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(name)
    }
}

/// 卡片标题前的图标。颜色只分几类：形状和运动用主题色，光用暖色，表面和影子用青色
struct StudioIcon {
    let symbol: String
    let tint: Color

    private static let warm = Color(red: 0.96, green: 0.73, blue: 0.39), cool = Color(red: 0.34, green: 0.78, blue: 0.87)

    static let transform = Self(symbol: "move.3d", tint: SyzygyTheme.accent)
    static let layout = Self(symbol: "ruler", tint: SyzygyTheme.accent)
    static let text = Self(symbol: "text.alignleft", tint: SyzygyTheme.accent)
    static let material = Self(symbol: "circle.hexagongrid", tint: cool)
    static let scene = Self(symbol: "sun.horizon", tint: warm)

    static func effect(_ id: String) -> Self {
        switch id {
        case "glow", "ring_glow", "inner_glow", "bloom": Self(symbol: "sparkle", tint: warm)
        case "light": Self(symbol: "lightbulb", tint: warm)
        case "sheen", "reflect", "sweep", "emphasis", "hdr": Self(symbol: "sun.max", tint: warm)
        case "environment": Self(symbol: "globe", tint: warm)
        case "shadow", "soft_shadow", "contact", "inner_shadow": Self(symbol: "square.filled.on.square", tint: cool)
        case "refract", "glass": Self(symbol: "drop", tint: cool)
        case "gradient", "tint": Self(symbol: "paintpalette", tint: cool)
        case "outline": Self(symbol: "square.dashed", tint: cool)
        case "texture", "pixelate": Self(symbol: "circle.grid.3x3", tint: cool)
        case "scanlines", "noise", "blur": Self(symbol: "waveform", tint: cool)
        case "turn", "react": Self(symbol: "arrow.triangle.2.circlepath", tint: SyzygyTheme.accent)
        case "states": Self(symbol: "point.3.connected.trianglepath.dotted", tint: SyzygyTheme.accent)
        case "route", "trail", "scroll": Self(symbol: "point.topleft.down.to.point.bottomright.curvepath", tint: SyzygyTheme.accent)
        case "stretch", "lift": Self(symbol: "arrow.up.left.and.arrow.down.right", tint: SyzygyTheme.accent)
        case "breathe", "sway", "tremble": Self(symbol: "wind", tint: SyzygyTheme.accent)
        default: Self(symbol: "play.circle", tint: SyzygyTheme.accent)
        }
    }
}

/// 垫在绘境顶栏下面：把红绿灯和顶栏并成一行，空白处能拖动窗口。离开绘境后还原
struct StudioTitlebar: NSViewRepresentable {
    /// 顶栏的高度，与紧凑工具栏一致，红绿灯正好居中
    static let height: CGFloat = 40
    @Binding var fullScreen: Bool

    final class Strip: NSView {
        var onFullScreen: (Bool) -> Void = { _ in }
        private var watches: [NSObjectProtocol] = []

        override func viewWillMove(toWindow new: NSWindow?) {
            super.viewWillMove(toWindow: new)
            guard new !== window, let window else { return }
            watches.forEach(NotificationCenter.default.removeObserver)
            watches = []
            window.toolbar = nil
            window.titleVisibility = .visible
        }

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            guard let window, window.styleMask.contains(.titled) else { return }
            window.titleVisibility = .hidden
            merge(window, fullScreen: window.styleMask.contains(.fullScreen))
            // 全屏时红绿灯收起来了，空工具栏会多占一行
            for (name, on) in [(NSWindow.willEnterFullScreenNotification, true), (NSWindow.didExitFullScreenNotification, false)] {
                watches.append(NotificationCenter.default.addObserver(forName: name, object: window, queue: .main) { [weak self] _ in
                    MainActor.assumeIsolated { if let self, let window = self.window { self.merge(window, fullScreen: on) } }
                })
            }
        }

        private func merge(_ window: NSWindow, fullScreen: Bool) {
            window.toolbarStyle = .unifiedCompact
            window.toolbar = fullScreen ? nil : NSToolbar()
            DispatchQueue.main.async { [weak self] in self?.onFullScreen(fullScreen) }
        }

        override func mouseDown(with event: NSEvent) {
            guard event.clickCount == 2 else { window?.performDrag(with: event); return }
            switch UserDefaults.standard.string(forKey: "AppleActionOnDoubleClick") {
            case "None": break
            case "Minimize": window?.performMiniaturize(nil)
            default: window?.performZoom(nil)
            }
        }
    }

    func makeNSView(context: Context) -> Strip { Strip() }
    func updateNSView(_ view: Strip, context: Context) { view.onFullScreen = { fullScreen = $0 } }
}
