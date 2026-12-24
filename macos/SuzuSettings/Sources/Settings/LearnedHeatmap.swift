import SwiftUI

/// 活跃度图表布局：近 30 天柱状图 + 周视图热力图（7 行 × N 列）
enum LearnedActivityLayout {
    struct Bar: Equatable, Identifiable {
        let day: Int
        let count: Int
        let isToday: Bool
        var id: Int { day }
    }

    struct WeekCell: Equatable {
        let day: Int
        let column: Int     // 第几周（从左到右）
        let row: Int        // 0 = 周一 ... 6 = 周日
        let count: Int
        let future: Bool
    }

    struct MonthTick: Equatable {
        let column: Int
        let month: Int
    }

    /// 最近 N 天（含今天），按时间从旧到新排列
    static func recentBars(_ activity: [LearnedDay], days: Int = 30, today: Int) -> [Bar] {
        let counts = Dictionary(activity.map { ($0.day, $0.count) }, uniquingKeysWith: +)
        let cal = Calendar(identifier: .gregorian)
        guard let todayDate = date(from: today, calendar: cal) else { return [] }
        return (0..<days).reversed().compactMap { offset in
            guard let d = cal.date(byAdding: .day, value: -offset, to: todayDate) else { return nil }
            let num = number(from: d, calendar: cal)
            return Bar(day: num, count: counts[num] ?? 0, isToday: offset == 0)
        }
    }

    /// 周视图热力图（GitHub 风格）：按外部给定周数铺满可用宽度（7 行 × weeks 列）
    static func weekGrid(_ activity: [LearnedDay], weeks requestedWeeks: Int, today: Int) -> (cells: [WeekCell], weeks: Int, ticks: [MonthTick]) {
        let counts = Dictionary(activity.map { ($0.day, $0.count) }, uniquingKeysWith: +)
        let cal = Calendar(identifier: .gregorian)
        guard let todayDate = date(from: today, calendar: cal) else { return ([], 0, []) }

        // 本周周一
        let todayWeekday = weekdayMondayZero(todayDate, calendar: cal)
        guard let thisMonday = cal.date(byAdding: .day, value: -todayWeekday, to: todayDate) else { return ([], 0, []) }

        let weeks = min(52, max(12, requestedWeeks))

        guard let startMonday = cal.date(byAdding: .day, value: -(weeks - 1) * 7, to: thisMonday) else {
            return ([], 0, [])
        }

        var cells: [WeekCell] = []
        cells.reserveCapacity(weeks * 7)
        var ticks: [MonthTick] = []
        var lastTickMonth = -1

        for col in 0..<weeks {
            guard let colMonday = cal.date(byAdding: .day, value: col * 7, to: startMonday) else { continue }
            let m = cal.component(.month, from: colMonday)
            if m != lastTickMonth {
                // 避免首列和紧邻列标签挤在一起
                if ticks.last.map({ col - $0.column >= 3 }) ?? true {
                    ticks.append(MonthTick(column: col, month: m))
                    lastTickMonth = m
                }
            }
            for row in 0..<7 {
                guard let d = cal.date(byAdding: .day, value: row, to: colMonday) else { continue }
                let num = number(from: d, calendar: cal)
                cells.append(WeekCell(day: num, column: col, row: row, count: counts[num] ?? 0, future: num > today))
            }
        }
        return (cells, weeks, ticks)
    }

    /// 离散 4 档色阶（平方根压缩，避免高活跃天全部糊成同一亮度）
    static func discreteTier(_ count: Int, max: Int) -> Int {
        guard count > 0, max > 0 else { return 0 }
        if max <= 1 { return 4 }
        let ratio = sqrt(Double(min(count, max)) / Double(max))
        if ratio < 0.35 { return 1 }
        if ratio < 0.62 { return 2 }
        if ratio < 0.84 { return 3 }
        return 4
    }

    static func tierOpacity(_ tier: Int) -> Double {
        switch tier {
        case 1: return 0.24
        case 2: return 0.48
        case 3: return 0.74
        case 4: return 1.0
        default: return 0
        }
    }

    private static func weekdayMondayZero(_ date: Date, calendar: Calendar) -> Int {
        // Calendar.weekday: 1=Sun, 2=Mon, ..., 7=Sat -> 0=Mon ... 6=Sun
        (calendar.component(.weekday, from: date) + 5) % 7
    }

    private static func date(from day: Int, calendar: Calendar) -> Date? {
        calendar.date(from: DateComponents(year: day / 10000, month: day / 100 % 100, day: day % 100))
    }

    private static func number(from date: Date, calendar: Calendar) -> Int {
        let c = calendar.dateComponents([.year, .month, .day], from: date)
        return (c.year ?? 0) * 10000 + (c.month ?? 0) * 100 + (c.day ?? 0)
    }
}

/// 个人词汇活跃度视图：默认近 30 天柱状图，可一键切换周视图热力图
struct LearnedHeatmap: View {
    enum Mode: Hashable {
        case bars
        case heatmap
    }

    let activity: [LearnedDay]
    var today = LearnedDate.number(daysAgo: 0)
    let open: (Int) -> Void

    @Environment(\.syzygyActive) private var syzygyActive
    @State private var mode: Mode = .bars
    @State private var hoveredDay: Int?
    @State private var hoveredCount: Int = 0
    @State private var chartWidth: CGFloat = 600

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            header
            Group {
                switch mode {
                case .bars:
                    recentBarsChart
                case .heatmap:
                    weekHeatmapChart
                }
            }
            .onGeometryChange(for: CGFloat.self) { $0.size.width } action: { chartWidth = $0 }
            footer
        }
        .onChange(of: mode) { _, _ in
            hoveredDay = nil
            hoveredCount = 0
        }
    }

    // MARK: - 顶部标题与模式切换

    private var header: some View {
        HStack(alignment: .center, spacing: 8) {
            Text(mode == .bars ? "近 30 天学习趋势" : "学习日历")
                .font(.caption.weight(.medium))
                .foregroundStyle(.secondary)
            if let day = hoveredDay {
                Text("·")
                    .font(.caption)
                    .foregroundStyle(.quaternary)
                HStack(spacing: 4) {
                    Text(LearnedDate.title(day))
                        .foregroundStyle(.primary)
                    Text(hoveredCount > 0 ? "学习 \(hoveredCount) 次" : "无记录")
                        .foregroundStyle(hoveredCount > 0 ? AnyShapeStyle(.tint) : AnyShapeStyle(.secondary))
                        .monospacedDigit()
                }
                .font(.caption.weight(.medium))
                .transition(.opacity)
            }
            Spacer()
            modeSwitcher
        }
        .animation(.easeOut(duration: 0.14), value: hoveredDay)
    }

    private var modeSwitcher: some View {
        HStack(spacing: 2) {
            modeButton(.bars, icon: "chart.bar.fill", help: "近 30 天柱状图")
            modeButton(.heatmap, icon: "square.grid.3x3.fill", help: "周视图热力图")
        }
        .padding(2)
        .background(Color.primary.opacity(0.055), in: RoundedRectangle(cornerRadius: 7))
    }

    private func modeButton(_ target: Mode, icon: String, help: LocalizedStringKey) -> some View {
        let active = mode == target
        return Button {
            withAnimation(.easeInOut(duration: 0.18)) { mode = target }
        } label: {
            Image(systemName: icon)
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(active ? AnyShapeStyle(.tint) : AnyShapeStyle(.secondary))
                .frame(width: 24, height: 20)
                .background(active ? Color.primary.opacity(0.08) : .clear, in: RoundedRectangle(cornerRadius: 5))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(help)
    }

    // MARK: - 近 30 天柱状图

    private var recentBarsChart: some View {
        let bars = LearnedActivityLayout.recentBars(activity, days: 30, today: today)
        let peak = max(1, bars.map(\.count).max() ?? 0)
        let chartHeight: CGFloat = 148
        let bottomAxis: CGFloat = 18
        let topPad: CGFloat = 12
        let top = syzygyActive ? SyzygyTheme.accent : Color.accentColor
        let bottom = syzygyActive ? SyzygyTheme.accentDeep : Color.accentColor.opacity(0.7)

        return Canvas { context, size in
            guard !bars.isEmpty else { return }
            let plotHeight = size.height - bottomAxis - topPad
            let count = CGFloat(bars.count)
            let gap: CGFloat = max(3, min(6, size.width / 110))
            let barW = max(4, (size.width - gap * (count - 1)) / count)

            // 顶部 / 中部极淡参考虚线
            for frac in [0.0, 0.5, 1.0] {
                let y = topPad + plotHeight * frac
                var line = Path()
                line.move(to: CGPoint(x: 0, y: y))
                line.addLine(to: CGPoint(x: size.width, y: y))
                let style = frac == 1.0
                    ? StrokeStyle(lineWidth: 0.75)
                    : StrokeStyle(lineWidth: 0.5, dash: [3, 4])
                context.stroke(line, with: .color(.primary.opacity(frac == 1.0 ? 0.10 : 0.06)), style: style)
            }

            // 峰值小标注
            if bars.contains(where: { $0.count > 0 }) {
                let peakText = Text(peak, format: .number)
                    .font(.system(size: 9, weight: .medium).monospacedDigit())
                    .foregroundStyle(.tertiary)
                context.draw(peakText, at: CGPoint(x: size.width, y: topPad - 5), anchor: .trailing)
            }

            // 柱子
            for (i, bar) in bars.enumerated() {
                let x = CGFloat(i) * (barW + gap)
                let isHovered = hoveredDay == bar.day
                let dimmed = hoveredDay != nil && !isHovered

                if bar.count > 0 {
                    let ratio = CGFloat(bar.count) / CGFloat(peak)
                    let h = max(6, ratio * plotHeight)
                    let y = topPad + plotHeight - h
                    let rect = CGRect(x: x, y: y, width: barW, height: h)
                    let radius = min(4.5, barW / 2)
                    let path = Path(roundedRect: rect, cornerRadii: .init(topLeading: radius, topTrailing: radius))

                    let baseOpacity: Double = isHovered ? 1.0 : (dimmed ? 0.42 : (bar.isToday ? 0.96 : 0.78))
                    let gradient = Gradient(stops: [
                        .init(color: top.opacity(baseOpacity), location: 0),
                        .init(color: bottom.opacity(baseOpacity * 0.85), location: 1)
                    ])
                    context.fill(
                        path,
                        with: .linearGradient(
                            gradient,
                            startPoint: CGPoint(x: rect.midX, y: rect.minY),
                            endPoint: CGPoint(x: rect.midX, y: rect.maxY)
                        )
                    )
                    if isHovered {
                        context.stroke(path, with: .color(.primary.opacity(0.45)), lineWidth: 1)
                    }
                } else {
                    let h: CGFloat = 3
                    let rect = CGRect(x: x, y: topPad + plotHeight - h, width: barW, height: h)
                    let path = Path(roundedRect: rect, cornerRadius: 1.5)
                    context.fill(path, with: .color(.primary.opacity(isHovered ? 0.22 : 0.07)))
                }

                // 底部关键刻度
                if i == 0 || i == 9 || i == 19 || i == bars.count - 1 {
                    let label = bar.isToday ? String(localized: "今天") : shortDate(bar.day)
                    let anchor: UnitPoint = i == 0 ? .leading : (i == bars.count - 1 ? .trailing : .center)
                    let anchorX: CGFloat = i == 0 ? x : (i == bars.count - 1 ? x + barW : x + barW / 2)
                    let text = Text(label)
                        .font(.system(size: 10))
                        .foregroundStyle(bar.isToday ? .secondary : .tertiary)
                    context.draw(text, at: CGPoint(x: anchorX, y: size.height - 5), anchor: anchor)
                }
            }
        }
        .frame(height: chartHeight)
        .contentShape(Rectangle())
        .onContinuousHover { phase in
            switch phase {
            case .active(let p):
                if let bar = hitBar(at: p.x, width: chartWidth, bars: bars) {
                    hoveredDay = bar.day
                    hoveredCount = bar.count
                } else {
                    hoveredDay = nil
                    hoveredCount = 0
                }
            case .ended:
                hoveredDay = nil
                hoveredCount = 0
            }
        }
        .gesture(SpatialTapGesture().onEnded { tap in
            if let bar = hitBar(at: tap.location.x, width: chartWidth, bars: bars), bar.count > 0 {
                open(bar.day)
            }
        })
        .accessibilityElement()
        .accessibilityLabel("每天的学习次数")
    }

    private func hitBar(at x: CGFloat, width: CGFloat, bars: [LearnedActivityLayout.Bar]) -> LearnedActivityLayout.Bar? {
        guard !bars.isEmpty, width > 0 else { return nil }
        let idx = Int(floor(x / width * CGFloat(bars.count)))
        guard idx >= 0, idx < bars.count else { return nil }
        return bars[idx]
    }

    // MARK: - 周视图热力图（GitHub 风格，7 行 × N 列）

    private var weekHeatmapChart: some View {
        let labelW: CGFloat = 22
        let topH: CGFloat = 18
        let gap: CGFloat = 4
        let preferredCell: CGFloat = 14
        let fitWeeks = max(16, min(52, Int(floor((chartWidth - labelW + gap) / (preferredCell + gap)))))
        let grid = LearnedActivityLayout.weekGrid(activity, weeks: fitWeeks, today: today)
        let peak = grid.cells.map(\.count).max() ?? 0
        let weeks = max(1, grid.weeks)
        let cell = max(8, (chartWidth - labelW - gap * CGFloat(weeks - 1)) / CGFloat(weeks))
        let totalH = topH + 7 * cell + 6 * gap

        return Canvas { context, _ in
            // 顶部月份刻度
            for tick in grid.ticks {
                let x = labelW + CGFloat(tick.column) * (cell + gap)
                let label = Text(String(localized: "\(tick.month)月"))
                    .font(.system(size: 10))
                    .foregroundStyle(.secondary)
                context.draw(label, at: CGPoint(x: x, y: topH / 2 - 2), anchor: .leading)
            }

            // 左侧星期刻度（一、三、五、日）
            let weekdays: [(Int, String)] = [(0, "一"), (2, "三"), (4, "五"), (6, "日")]
            for (row, name) in weekdays {
                let y = topH + CGFloat(row) * (cell + gap) + cell / 2
                let label = Text(name).font(.system(size: 9)).foregroundStyle(.tertiary)
                context.draw(label, at: CGPoint(x: 0, y: y), anchor: .leading)
            }

            // 单元格
            for c in grid.cells {
                if c.future { continue }
                let x = labelW + CGFloat(c.column) * (cell + gap)
                let y = topH + CGFloat(c.row) * (cell + gap)
                let rect = CGRect(x: x, y: y, width: cell, height: cell)
                let shape = Path(roundedRect: rect, cornerRadius: min(4, cell / 3.5))

                let tier = LearnedActivityLayout.discreteTier(c.count, max: peak)
                if tier > 0 {
                    context.fill(shape, with: .style(.tint.opacity(LearnedActivityLayout.tierOpacity(tier))))
                } else {
                    context.fill(shape, with: .color(.primary.opacity(0.055)))
                }

                let isHovered = hoveredDay == c.day
                if isHovered || c.day == today {
                    context.stroke(
                        shape,
                        with: .color(.primary.opacity(isHovered ? 0.85 : 0.42)),
                        lineWidth: isHovered ? 1.25 : 1
                    )
                }
            }
        }
        .frame(height: totalH)
        .contentShape(Rectangle())
        .onContinuousHover { phase in
            switch phase {
            case .active(let p):
                if let c = hitWeekCell(p, cells: grid.cells, labelW: labelW, topH: topH, cell: cell, gap: gap) {
                    hoveredDay = c.day
                    hoveredCount = c.count
                } else {
                    hoveredDay = nil
                    hoveredCount = 0
                }
            case .ended:
                hoveredDay = nil
                hoveredCount = 0
            }
        }
        .gesture(SpatialTapGesture().onEnded { tap in
            if let c = hitWeekCell(tap.location, cells: grid.cells, labelW: labelW, topH: topH, cell: cell, gap: gap), c.count > 0 {
                open(c.day)
            }
        })
        .accessibilityElement()
        .accessibilityLabel("每天的学习次数")
    }

    private func hitWeekCell(
        _ p: CGPoint,
        cells: [LearnedActivityLayout.WeekCell],
        labelW: CGFloat,
        topH: CGFloat,
        cell: CGFloat,
        gap: CGFloat
    ) -> LearnedActivityLayout.WeekCell? {
        cells.first { c in
            guard !c.future else { return false }
            let rect = CGRect(
                x: labelW + CGFloat(c.column) * (cell + gap),
                y: topH + CGFloat(c.row) * (cell + gap),
                width: cell,
                height: cell
            ).insetBy(dx: -gap / 2, dy: -gap / 2)
            return rect.contains(p)
        }
    }

    // MARK: - 底部说明与图例

    private var footer: some View {
        HStack(spacing: 4) {
            Text(hoveredDay != nil && hoveredCount > 0 ? "点击查看当天学习的词汇" : "点击某一天，查看当天学习的词汇")
            Spacer()
            if mode == .heatmap {
                Text("少")
                ForEach(0...4, id: \.self) { tier in
                    RoundedRectangle(cornerRadius: 3)
                        .fill(
                            tier == 0
                                ? AnyShapeStyle(Color.primary.opacity(0.06))
                                : AnyShapeStyle(.tint.opacity(LearnedActivityLayout.tierOpacity(tier)))
                        )
                        .frame(width: 10, height: 10)
                }
                Text("多")
            }
        }
        .font(.caption)
        .foregroundStyle(.tertiary)
    }

    private func shortDate(_ day: Int) -> String {
        "\(day / 100 % 100)/\(day % 100)"
    }
}
