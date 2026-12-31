import SwiftUI

// MARK: - 推理模式选择器（原初 / 交织 / 汇流）

struct InferenceDepthBar: View {
    @Binding var mode: InferenceMode
    var disabled: Bool = false
    @State private var showsGuide = false
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 3) {
                Text("推理模式")
                    .font(.system(size: 13, weight: .medium))
                    .foregroundStyle(.primary)
                Text("根据输入需求选择不同的模型协作方式。")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            Spacer(minLength: 12)
            Button {
                showsGuide.toggle()
            } label: {
                Image(systemName: "questionmark")
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundStyle(.secondary)
                    .frame(width: 28, height: 28)
                    .background(Circle().fill(Color.primary.opacity(0.07)))
                    .overlay(Circle().strokeBorder(Color.primary.opacity(0.12), lineWidth: 0.75))
                    .contentShape(Circle())
            }
            .buttonStyle(.plain)
            .help("如何选择模式？")
            .accessibilityLabel("如何选择模式？")
            .popover(isPresented: $showsGuide, arrowEdge: .bottom) { InferenceModeGuide() }
            InferenceModeSwitch(mode: $mode, disabled: disabled)
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 12)
        .background(
            RoundedRectangle(cornerRadius: 12)
                .fill(scheme == .dark ? Color.white.opacity(0.04) : Color.white.opacity(0.82))
                .overlay(
                    RoundedRectangle(cornerRadius: 12)
                        .strokeBorder(
                            scheme == .dark ? Color.white.opacity(0.08) : Color.black.opacity(0.07),
                            lineWidth: 0.75
                        )
                )
        )
    }
}

/// 原初、交织、汇流三档切换，模型页和首次引导共用
struct InferenceModeSwitch: View {
    @Binding var mode: InferenceMode
    var disabled: Bool = false
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        HStack(spacing: 2) {
            tierButton(title: String(localized: "原初"), target: .single)
            tierButton(title: String(localized: "交织"), target: .syzygy)
            tierButton(title: String(localized: "汇流"), target: .henosis)
        }
        .padding(3)
        .background(
            Capsule()
                .fill(scheme == .dark ? Color.black.opacity(0.32) : Color.black.opacity(0.055))
                .overlay(
                    Capsule()
                        .strokeBorder(
                            scheme == .dark ? Color.white.opacity(0.10) : Color.black.opacity(0.08),
                            lineWidth: 0.75
                        )
                )
        )
        .opacity(disabled ? 0.5 : 1)
        .disabled(disabled)
    }

    private func tierButton(title: String, target: InferenceMode) -> some View {
        let selected = mode == target
        let fg: Color = {
            if selected && target == .henosis {
                return Color(red: 0.06, green: 0.08, blue: 0.14)
            }
            if selected && target == .syzygy { return .white }
            if selected { return scheme == .dark ? .white : .primary }
            return .secondary
        }()

        return Button {
            guard !disabled, mode != target else { return }
            withAnimation(.easeInOut(duration: 0.22)) {
                mode = target
            }
        } label: {
            HStack(spacing: 5) {
                TierGlyph(tier: target, color: fg, size: 14)
                Text(title)
                    .font(.system(size: 12.5, weight: selected ? .semibold : .regular))
            }
            .foregroundStyle(fg)
            .padding(.horizontal, 12)
            .padding(.vertical, 5)
            .background {
                if selected && target == .henosis {
                    Capsule()
                        .fill(
                            LinearGradient(
                                colors: [HenosisPalette.purple, HenosisPalette.goldDeep],
                                startPoint: .leading,
                                endPoint: .trailing
                            )
                        )
                        .overlay(Capsule().strokeBorder(Color.white.opacity(0.38), lineWidth: 0.8))
                        .shadow(color: HenosisPalette.gold.opacity(scheme == .dark ? 0.30 : 0.22), radius: 5, y: 1)
                } else if selected && target == .syzygy {
                    Capsule()
                        .fill(LinearGradient(colors: [SyzygyTheme.accent, SyzygyTheme.accentDeep], startPoint: .top, endPoint: .bottom))
                        .overlay(Capsule().strokeBorder(Color.white.opacity(0.38), lineWidth: 0.8))
                        .shadow(color: SyzygyTheme.accent.opacity(scheme == .dark ? 0.45 : 0.30), radius: 5, y: 1)
                } else if selected {
                    Capsule()
                        .fill(scheme == .dark ? Color.white.opacity(0.15) : Color.white)
                        .shadow(color: Color.black.opacity(scheme == .dark ? 0.22 : 0.08), radius: 2, y: 1)
                }
            }
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
    }
}

/// 三种推理模式的标识：原初是四角星，交织是双环，汇流是同心环
struct TierGlyph: View {
    let tier: InferenceMode
    let color: Color
    var size: CGFloat = 14

    var body: some View {
        if tier == .syzygy {
            SyzygyRingsGlyph(color: color, size: size)
        } else {
            Canvas { ctx, s in
                let c = CGPoint(x: s.width / 2, y: s.height / 2), r = min(s.width, s.height) / 2
                if tier == .single {
                    var star = Path()
                    for k in 0..<8 {
                        let a = Double(k) * .pi / 4 - .pi / 2, d = k % 2 == 0 ? r * 0.94 : r * 0.32
                        let p = CGPoint(x: c.x + d * cos(a), y: c.y + d * sin(a))
                        if k == 0 { star.move(to: p) } else { star.addLine(to: p) }
                    }
                    star.closeSubpath()
                    ctx.fill(star, with: .color(color))
                } else {
                    func ring(_ k: CGFloat) -> Path {
                        Path(ellipseIn: CGRect(x: c.x - r * k, y: c.y - r * k, width: r * k * 2, height: r * k * 2))
                    }
                    let line = max(1, r * 0.11)
                    ctx.stroke(ring(0.90), with: .color(color), lineWidth: line)
                    ctx.stroke(ring(0.58), with: .color(color), lineWidth: line)
                    ctx.fill(ring(0.26), with: .color(color))
                }
            }
            .frame(width: size, height: size)
            .accessibilityHidden(true)
        }
    }
}

/// “如何选择模式？”：三种模式各适合什么，大致的延迟和内存
struct InferenceModeGuide: View {
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("如何选择模式？")
                .font(.title3.weight(.semibold))
                .accessibilityAddTraits(.isHeader)
            HStack(alignment: .top, spacing: 16) {
                // M1 Pro 实测，100 ms 一键，8 个候选。原初按 PG200，汇流按实际打字时约四成按键会精排取平均。内存含映射的模型文件
                column(.single, String(localized: "原初"), "Arche", String(localized: "注重响应速度与资源占用，适合轻量使用。"), ms: 3, mb: 80)
                separator
                column(.syzygy, String(localized: "交织"), "Syzygy", String(localized: "兼顾准确率与运行效率，适合日常输入。"), ms: 4, mb: 150)
                separator
                column(.henosis, String(localized: "汇流"), "Henosis", String(localized: "更注重语义连贯与前文记忆，适合连续输入。"), ms: 5, mb: 270)
            }
            Text("以 M1 Pro 为例，仅供参考。")
                .font(.caption)
                .foregroundStyle(.tertiary)
        }
        .padding(20)
        .frame(width: 600)
    }

    private var separator: some View {
        Rectangle()
            .fill(Color.primary.opacity(0.10))
            .frame(width: 1, height: 150)
            .accessibilityHidden(true)
    }

    private func column(_ tier: InferenceMode, _ name: String, _ latin: String, _ detail: String,
                        ms: Int, mb: Int) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            TierGlyph(tier: tier, color: color(tier), size: tier == .syzygy ? 34 : 26)
                .frame(height: 34)
            Text(name).font(.title2.weight(.bold))
            Text(verbatim: latin).font(.callout).foregroundStyle(.secondary)
            Text(detail)
                .font(.callout)
                .lineSpacing(2)
                .fixedSize(horizontal: false, vertical: true)
                .frame(minHeight: 40, alignment: .top)
            Text("延迟 \(ms) ms · 内存 \(mb) MB")
                .font(.caption)
                .monospacedDigit()
                .foregroundStyle(.secondary)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .accessibilityElement(children: .combine)
    }

    private func color(_ tier: InferenceMode) -> Color {
        switch tier {
        case .single: return .secondary
        case .syzygy: return SyzygyTheme.accent
        case .henosis: return HenosisPalette.badgeColor(tier: .henosis, scheme: scheme)
        }
    }
}

/// 正在用哪种模式、输入法有没有加载好。模型页据此显示，诊断页给出一行汇总
@MainActor
struct InferenceStatus {
    let mode: InferenceMode
    let enabled: Bool
    let ready: Bool
    let detail: String

    init(store: ModelStore, pleroma: PleromaStore) {
        enabled = pleroma.enabled || store.activeTitle != nil
        if pleroma.enabled ? pleroma.mode != "fused" : (store.activeTitle != nil || pleroma.mode != "fused") {
            mode = .single
        } else {
            mode = pleroma.wantsHenosis ? .henosis : .syzygy
        }
        if !enabled {
            ready = false
            detail = String(localized: "AI 排序已关闭")
        } else if mode == .single, !pleroma.enabled {
            ready = true
            detail = store.activeTitle ?? ""
        } else if mode == .henosis, pleroma.refiner?.available != true {
            ready = false
            detail = String(localized: "Ennoia 还没下载")
        } else {
            ready = pleroma.statusOK
            detail = pleroma.statusText
        }
    }

    var summary: String {
        guard enabled else { return detail }
        let name: String
        switch mode {
        case .single: name = String(localized: "原初")
        case .syzygy: name = String(localized: "交织")
        case .henosis: name = String(localized: "汇流")
        }
        return detail.isEmpty ? name : "\(name) · \(detail)"
    }
}
