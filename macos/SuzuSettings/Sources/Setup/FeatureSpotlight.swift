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
    var prepare: (PleromaStore) -> Void = { _ in }

    static var current: FeatureSpotlight {
        FeatureSpotlight(
            title: String(localized: "光线追踪，落于方寸"),
            message: String(localized: "渲染引擎 Phanes 全面升级，方寸绘境同步迎来全新编辑器。"),
            points: [
                .init(symbol: "cube.transparent", text: String(localized: "光线追踪折射与色散，呈现宝石、玻璃与水滴的质感")),
                .init(symbol: "sparkles", text: String(localized: "新增粒子与高动态范围，光影更具层次")),
                .init(symbol: "rectangle.split.3x1", text: String(localized: "整窗编辑，大纲、画布与属性各归其位"))
            ],
            hero: AnyView(PhanesShowcase()),
            confirm: String(localized: "打开方寸绘境"),
            section: .appearance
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
                spotlight.hero
                LinearGradient(colors: [.clear, .black.opacity(0.55)], startPoint: .center, endPoint: .bottom)
                VStack(alignment: .leading, spacing: 6) {
                    Text("新功能")
                        .font(.pageCallout.weight(.semibold))
                        .foregroundStyle(SyzygyTheme.accent)
                    Text(spotlight.title)
                        .font(.system(size: 26, weight: .semibold))
                }
                .padding(24)
            }
            .environment(\.colorScheme, .dark)
            .frame(height: 270)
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
