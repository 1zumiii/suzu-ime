import SwiftUI

// MARK: - 个人词汇：自动学习的词组，以及手写的候选映射

struct PersonalWordsView: View {
    enum Tab: Hashable { case learned, mapping }

    @ObservedObject var store: SettingsStore
    @State private var tab: Tab

    init(store: SettingsStore, tab: Tab = .learned) {
        self.store = store
        _tab = State(initialValue: tab)
    }

    var body: some View {
        VStack(spacing: 0) {
            Picker("", selection: $tab) {
                Text("自动学习").tag(Tab.learned)
                Text("候选映射").tag(Tab.mapping)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .fixedSize()
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 24)
            .padding(.top, 14)
            switch tab {
            case .learned: LearnedWordsView(settings: store)
            case .mapping: EmojiMappingView(store: store)
            }
        }
    }
}

struct LearnedWordsView: View {
    /// 打开面板时先筛到哪一段
    private struct Opening: Identifiable {
        let id = UUID()
        let range: LearnedRange
    }

    @Environment(\.syzygyActive) private var syzygyActive
    @ObservedObject var settings: SettingsStore
    @StateObject private var store: LearnedWordsStore
    @State private var opening: Opening?
    @State private var hoveringManage = false
    @State private var hoveringPeak = false

    init(settings: SettingsStore) {
        self.settings = settings
        _store = StateObject(wrappedValue: LearnedWordsStore(userDataDir: settings.userDataDir))
    }

    private var field: SettingField? { settings.fields.first { $0.key == SettingField.phrasesKey } }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                if let field { card { featureSwitch(field) } }
                card { overview }
                highlightsRow
                if let error = settings.featureErrorText ?? store.error {
                    Text(error).font(.caption).foregroundStyle(Color(nsColor: .systemRed))
                }
            }
            .padding(.horizontal, 24)
            .padding(.top, 14)
            .padding(.bottom, 20)
        }
        .task { store.load(LearnedFilter()) }
        .sheet(item: $opening, onDismiss: { store.load(LearnedFilter()) }) { LearnedWordsSheet(store: store, range: $0.range) }
    }

    /// 只有数字和活跃度图表，不露出学到的内容；词汇在面板里看
    private var overview: some View {
        VStack(alignment: .leading, spacing: 18) {
            ViewThatFits(in: .horizontal) {
                HStack(spacing: 20) { figures; Spacer(minLength: 8); manageButton }
                VStack(alignment: .leading, spacing: 14) { figures; manageButton }
            }

            Divider().opacity(0.6)

            LearnedHeatmap(activity: store.activity) { opening = Opening(range: .day($0)) }
        }
        .padding(18)
    }

    private var figures: some View {
        HStack(alignment: .center, spacing: 20) {
            // 主指标：视觉锚点
            VStack(alignment: .leading, spacing: 3) {
                Text(store.allTotal, format: .number)
                    .font(.system(size: 30, weight: .semibold, design: .rounded))
                    .monospacedDigit()
                    .foregroundStyle(.primary)
                Text("已学习词汇")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            .accessibilityElement(children: .combine)

            Rectangle()
                .fill(Color.primary.opacity(0.08))
                .frame(width: 1, height: 32)

            // 次级指标
            HStack(spacing: 24) {
                secondaryFigure(learned(days: 1), "今天学习次数")
                secondaryFigure(learned(days: 7), "最近 7 天学习次数")
            }
        }
        .lineLimit(1)
        .fixedSize()
    }

    private var manageButton: some View {
        Button { opening = Opening(range: .all) } label: {
            HStack(spacing: 5) {
                Text("查看与管理词汇")
                    .font(.callout.weight(.medium))
                Image(systemName: "chevron.right")
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundStyle(.secondary)
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 7)
            .background(
                Color.primary.opacity(hoveringManage ? 0.10 : 0.055),
                in: RoundedRectangle(cornerRadius: 8)
            )
            .overlay(
                RoundedRectangle(cornerRadius: 8)
                    .stroke(Color.primary.opacity(hoveringManage ? 0.14 : 0.07), lineWidth: 1)
            )
            .contentShape(RoundedRectangle(cornerRadius: 8))
        }
        .buttonStyle(.plain)
        .onHover { hoveringManage = $0 }
        .animation(.easeOut(duration: 0.12), value: hoveringManage)
        .fixedSize()
    }

    private func learned(days: Int) -> Int {
        let from = LearnedDate.number(daysAgo: days - 1)
        return store.activity.filter { $0.day >= from }.reduce(0) { $0 + $1.count }
    }

    // MARK: - 底部三连亮点小卡（连续活跃 / 单日峰值 / 活跃日均）

    private var activeDays: [LearnedDay] {
        store.activity.filter { $0.day > 0 && $0.count > 0 }
    }

    /// 连续有学习记录的天数（今天尚无记录时从昨天起算）
    private var streakDays: Int {
        let days = Set(activeDays.map(\.day))
        guard !days.isEmpty else { return 0 }
        var offset = days.contains(LearnedDate.number(daysAgo: 0)) ? 0 : 1
        var streak = 0
        while days.contains(LearnedDate.number(daysAgo: offset)) {
            streak += 1
            offset += 1
        }
        return streak
    }

    private var peakDay: LearnedDay? {
        activeDays.max { a, b in a.count == b.count ? a.day < b.day : a.count < b.count }
    }

    private var averagePerActiveDay: Int {
        let active = activeDays
        guard !active.isEmpty else { return 0 }
        let sum = active.reduce(0) { $0 + $1.count }
        return Int((Double(sum) / Double(active.count)).rounded())
    }

    private var totalEvents: Int {
        activeDays.reduce(0) { $0 + $1.count }
    }

    private var highlightsRow: some View {
        HStack(spacing: 12) {
            highlightCard(
                icon: "flame.fill",
                title: "连续活跃",
                value: streakDays > 0 ? "\(streakDays) 天" : "—",
                detail: activeDays.isEmpty ? "暂无学习记录" : "累计活跃 \(activeDays.count) 天"
            )

            peakHighlightCard

            highlightCard(
                icon: "chart.line.uptrend.xyaxis",
                title: "活跃日均",
                value: averagePerActiveDay > 0 ? "\(averagePerActiveDay.formatted()) 次" : "—",
                detail: totalEvents > 0 ? "累计学习 \(totalEvents.formatted()) 次" : "暂无学习记录"
            )
        }
    }

    private func highlightCard(icon: String, title: LocalizedStringKey, value: String, detail: String) -> some View {
        card {
            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 5) {
                    Image(systemName: icon)
                        .font(.system(size: 11, weight: .semibold))
                        .foregroundStyle(.tint.opacity(0.85))
                    Text(title)
                        .font(.caption.weight(.medium))
                        .foregroundStyle(.secondary)
                }
                Text(value)
                    .font(.system(size: 20, weight: .semibold, design: .rounded))
                    .monospacedDigit()
                    .foregroundStyle(.primary)
                Text(detail)
                    .font(.caption)
                    .foregroundStyle(.secondary.opacity(0.85))
                    .lineLimit(1)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 16)
            .padding(.vertical, 13)
        }
    }

    private var peakHighlightCard: some View {
        let peak = peakDay
        // 只留最近的一批词，更早的日子只剩次数，点开也没有内容
        let openable = peak.map { p in store.days.contains { $0.day == p.day && $0.count > 0 } } ?? false
        return Button {
            if let peak { opening = Opening(range: .day(peak.day)) }
        } label: {
            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 5) {
                    Image(systemName: "sparkles")
                        .font(.system(size: 11, weight: .semibold))
                        .foregroundStyle(.tint.opacity(0.85))
                    Text("单日峰值")
                        .font(.caption.weight(.medium))
                        .foregroundStyle(.secondary)
                    Spacer()
                    if openable {
                        Image(systemName: "chevron.right")
                            .font(.system(size: 9, weight: .semibold))
                            .foregroundStyle(hoveringPeak ? .secondary : .tertiary)
                    }
                }
                Text(peak.map { "\($0.count.formatted()) 次" } ?? "—")
                    .font(.system(size: 20, weight: .semibold, design: .rounded))
                    .monospacedDigit()
                    .foregroundStyle(.primary)
                Text(peak.map { LearnedDate.title($0.day) } ?? "暂无学习记录")
                    .font(.caption)
                    .foregroundStyle(.secondary.opacity(0.85))
                    .lineLimit(1)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 16)
            .padding(.vertical, 13)
            .background(SyzygyTheme.cardSurface(syzygyActive: syzygyActive), in: RoundedRectangle(cornerRadius: 12))
            .overlay(
                RoundedRectangle(cornerRadius: 12)
                    .stroke(
                        openable && hoveringPeak
                            ? AnyShapeStyle(.tint.opacity(0.32))
                            : AnyShapeStyle(Color.primary.opacity(0.08)),
                        lineWidth: 1
                    )
            )
            .contentShape(RoundedRectangle(cornerRadius: 12))
        }
        .buttonStyle(.plain)
        .allowsHitTesting(openable)       // 不用 disabled，免得整张卡变灰
        .onHover { hoveringPeak = $0 }
        .animation(.easeOut(duration: 0.12), value: hoveringPeak)
    }

    private func secondaryFigure(_ value: Int, _ title: LocalizedStringKey) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(value, format: .number)
                .font(.system(size: 18, weight: .medium, design: .rounded))
                .monospacedDigit()
                .foregroundStyle(.primary.opacity(0.9))
            Text(title)
                .font(.caption)
                .foregroundStyle(.secondary)
        }
        .accessibilityElement(children: .combine)
    }

    private func featureSwitch(_ field: SettingField) -> some View {
        HStack(spacing: 16) {
            VStack(alignment: .leading, spacing: 3) {
                Text(field.label)
                    .font(.body.weight(.medium))
                Text(field.helpText)
                    .font(.caption)
                    .foregroundStyle(.secondary)   // 不固定高度：窗口按最窄时量最小高度，会折成一字一行，把整页撑出窗口
            }
            Spacer(minLength: 0)
            Toggle(field.label, isOn: Binding(
                get: { settings.value(for: field).boolValue },
                set: { settings.setBool(field, $0) }
            ))
            .labelsHidden()
            .toggleStyle(.switch)
        }
        .padding(.horizontal, 18)
        .padding(.vertical, 12)
    }

    private func card(@ViewBuilder _ content: () -> some View) -> some View {
        content()
            .frame(maxWidth: .infinity)
            .background(SyzygyTheme.cardSurface(syzygyActive: syzygyActive), in: RoundedRectangle(cornerRadius: 12))
            .overlay(RoundedRectangle(cornerRadius: 12).stroke(Color.primary.opacity(0.08), lineWidth: 1))
    }
}
