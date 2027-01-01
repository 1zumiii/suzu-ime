import SwiftUI

/// 升级后给老用户看一次的新功能介绍。新装的用户走完引导就算看过。
/// 介绍下一个功能时：改 current 的内容，再换 FeatureSpotlightRecord.current 的编号
@MainActor
struct FeatureSpotlight {
    struct Point: Identifiable {
        let symbol: String
        let text: String
        var id: String { symbol }
    }

    let title: String
    let message: String
    let points: [Point]
    let hero: AnyView
    let confirm: String
    /// 点确认后前往的页面，以及到达前要做的准备
    let section: SettingsSection
    let prepare: (PleromaStore) -> Void

    static var current: FeatureSpotlight {
        FeatureSpotlight(
            title: String(localized: "Henosis · 汇流"),
            message: String(localized: "在双模型协同的基础上，借助 Ennoia 进一步优化候选排序。"),
            points: [
                .init(symbol: "text.quote", text: String(localized: "联系前文，同音词选得更准")),
                .init(symbol: "lock", text: String(localized: "模型在本机运行，前文只留在内存里")),
                .init(symbol: "arrow.down.circle", text: String(localized: "用到时再下载模型，随时可以换回其他模式"))
            ],
            hero: AnyView(HenosisCelestialArt(tier: .henosis)),
            confirm: String(localized: "前往模型与推理"),
            section: .models,
            prepare: { $0.wantsHenosis = true }
        )
    }
}

struct FeatureSpotlightView: View {
    let spotlight: FeatureSpotlight
    let dismiss: () -> Void
    let open: () -> Void

    var body: some View {
        VStack(spacing: 0) {
            ZStack(alignment: .bottomLeading) {
                StudioLook.card
                spotlight.hero
                VStack(alignment: .leading, spacing: 6) {
                    Text("新功能")
                        .font(.pageCallout.weight(.semibold))
                        .foregroundStyle(SyzygyTheme.accent)
                    Text(spotlight.title)
                        .font(.system(size: 26, weight: .semibold))
                }
                .padding(24)
            }
            .frame(height: 190)
            .clipped()
            Divider()
            VStack(alignment: .leading, spacing: 16) {
                Text(spotlight.message)
                    .font(.pageBody)
                    .fixedSize(horizontal: false, vertical: true)
                VStack(alignment: .leading, spacing: 10) {
                    ForEach(spotlight.points) { point in
                        HStack(spacing: 10) {
                            Image(systemName: point.symbol)
                                .foregroundStyle(SyzygyTheme.accent)
                                .frame(width: 20)
                                .accessibilityHidden(true)
                            Text(point.text)
                                .foregroundStyle(.secondary)
                        }
                        .font(.pageCallout)
                    }
                }
                HStack(spacing: 10) {
                    Spacer()
                    Button("稍后", action: dismiss)
                        .keyboardShortcut(.cancelAction)
                    Button(spotlight.confirm, action: open)
                        .buttonStyle(.borderedProminent)
                        .keyboardShortcut(.defaultAction)
                }
                .controlSize(.large)
                .padding(.top, 6)
            }
            .padding(24)
        }
        .frame(width: 530)
        .tint(SyzygyTheme.accent)
    }
}
