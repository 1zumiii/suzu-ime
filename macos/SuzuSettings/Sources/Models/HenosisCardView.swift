import SwiftUI

// MARK: - 推理卡片

struct ContinuumInferenceCard: View {
    let tier: InferenceMode
    @ObservedObject var store: ModelStore
    @ObservedObject var pleroma: PleromaStore
    let librarySingles: [PleromaModel]
    let chooseCombination: (PleromaCombination) -> Void
    /// 输入法已经加载 Ennoia
    let ennoiaReady: Bool
    /// 当前模式还没下载的模型，不为空时卡片盖上蒙版
    let missing: [PleromaModel]
    /// 正在下载这些模型时的进度
    let downloading: Double?
    let downloadMissing: () -> Void

    @Environment(\.colorScheme) private var scheme

    private typealias SlotItem = ModelMenuItem

    private var isHenosis: Bool { tier == .henosis }
    private var isSyzygy: Bool { tier == .syzygy }
    private var isSingle: Bool { tier == .single }

    private var badgeText: String {
        switch tier {
        case .henosis: return String(localized: "Henosis · 汇流")
        case .syzygy: return String(localized: "Syzygy · 交织")
        case .single: return String(localized: "Arche · 原初")
        }
    }

    private var activeSingleTitle: String {
        if pleroma.isLibrarySingle, let m = pleroma.models.first(where: { $0.id == pleroma.idSingle }) {
            return m.shortTitle
        }
        if let active = store.models.first(where: { store.isSelected($0) }) {
            return shortCatalogTitle(active.title)
        }
        if let first = store.models.first {
            return shortCatalogTitle(first.title)
        }
        return store.activeTitle ?? String(localized: "未选择")
    }

    private var descriptionText: String {
        switch tier {
        case .henosis:
            return String(localized: "在双模型协同的基础上，借助 Ennoia 进一步优化候选排序。")
        case .syzygy:
            return String(localized: "结合两个模型的判断，发挥各自的优势。")
        case .single:
            return String(localized: "使用单个模型，兼顾输入准确性与运行效率。")
        }
    }

    var body: some View {
        let combination = pleroma.combination
        let idA = combination?.a ?? pleroma.idA
        let idB = combination?.b ?? pleroma.idB
        let weight = combination?.weightA ?? pleroma.weightA

        VStack(alignment: .leading, spacing: 16) {
            // 顶部：演进徽章 + 主标题 + 简介 + 右侧动态星图
            HStack(alignment: .top, spacing: 12) {
                VStack(alignment: .leading, spacing: 6) {
                    HStack(spacing: 6) {
                        TierGlyph(tier: tier, color: HenosisPalette.badgeColor(tier: tier, scheme: scheme), size: 16)
                        Text(badgeText)
                            .font(.system(size: 12, weight: .medium))
                            .foregroundStyle(HenosisPalette.badgeColor(tier: tier, scheme: scheme))
                    }

                    titleHeader

                    Text(descriptionText)
                        .font(.system(size: 12.5))
                        .foregroundStyle(.secondary)
                        .lineSpacing(3)
                        .fixedSize(horizontal: false, vertical: true)
                        .frame(maxWidth: 440, alignment: .leading)
                }

                Spacer(minLength: 8)

                // 三态天象均铺满整张卡片背后，此处为右侧视觉焦点留出呼吸空间
                Color.clear
                    .frame(width: 196, height: 104)
                    .padding(.top, -6)
                    .padding(.trailing, -8)
            }

            if isSingle {
                singleModelGrid
            } else {
                fusionSection(combination: combination, idA: idA, idB: idB, weight: weight)
            }

            if isHenosis {
                Divider()
                    .overlay(HenosisPalette.gold.opacity(scheme == .dark ? 0.16 : 0.28))
                ennoiaFooter
            }
        }
        // 缺模型时内容虚化垫在蒙版下面，不能操作
        .blur(radius: masked ? 2.5 : 0)
        .opacity(masked ? 0.32 : 1)
        .disabled(masked)
        .accessibilityHidden(masked)
        .padding(20)
        .overlay { if masked { downloadMask } }
        .background(
            RoundedRectangle(cornerRadius: 16)
                .fill(HenosisPalette.cardBackground(tier: tier, scheme: scheme))
                .background(StudioLook.panel, in: RoundedRectangle(cornerRadius: 16))
                .overlay {
                    Group {
                        if isSyzygy {
                            SyzygyCardArt()
                        } else {
                            HenosisCelestialArt(tier: tier)
                        }
                    }
                    .clipShape(RoundedRectangle(cornerRadius: 16))
                    .allowsHitTesting(false)
                }
                .overlay(
                    RoundedRectangle(cornerRadius: 16)
                        .strokeBorder(HenosisPalette.cardBorder(tier: tier, scheme: scheme), lineWidth: 1)
                )
                .shadow(
                    color: Color.black.opacity(scheme == .dark ? (isSingle ? 0.22 : 0.42) : 0.06),
                    radius: isSingle ? 10 : 20,
                    y: isSingle ? 4 : 8
                )
        )
        .animation(.easeInOut(duration: 0.28), value: tier)
    }

    // MARK: 标题区（单星名称 / Syzygy 预设菜单 / Henosis 合一标题）

    @ViewBuilder
    private var titleHeader: some View {
        if isSingle {
            Text(activeSingleTitle)
                .font(.system(size: 24, weight: .bold))
                .foregroundStyle(.primary)
        } else {
            HStack(spacing: 8) {
                Menu {
                    ForEach(pleroma.presets, id: \.self) { p in
                        let missing = pleroma.missingModels(for: p.combination)
                        Button {
                            chooseCombination(p.combination)
                        } label: {
                            if !missing.isEmpty {
                                Label(p.name, systemImage: "arrow.down.circle")
                            } else if p == pleroma.currentPreset {
                                Label(p.name, systemImage: "checkmark")
                            } else {
                                Text(p.name)
                            }
                        }
                        .disabled(missing.contains { !$0.canDownload })
                    }
                } label: {
                    HStack(spacing: 5) {
                        Text(pleroma.currentPreset?.name ?? String(localized: "自定义"))
                            .font(.system(size: 24, weight: .bold))
                            .foregroundStyle(.primary)
                        Image(systemName: "chevron.down")
                            .font(.system(size: 12, weight: .semibold))
                            .foregroundStyle(.secondary)
                    }
                    .contentShape(Rectangle())
                }
                .menuStyle(.button)
                .buttonStyle(.plain)
                .menuIndicator(.hidden)
                .fixedSize()
                .disabled(pleroma.presets.isEmpty)

                if isHenosis {
                    Text("前文记忆")
                        .font(.system(size: 11, weight: .medium))
                        .foregroundStyle(scheme == .dark ? HenosisPalette.gold : Color(red: 0.68, green: 0.45, blue: 0.10))
                        .padding(.horizontal, 8)
                        .padding(.vertical, 3)
                        .background(
                            Capsule()
                                .fill(HenosisPalette.gold.opacity(scheme == .dark ? 0.15 : 0.18))
                                .overlay(
                                    Capsule()
                                        .strokeBorder(HenosisPalette.gold.opacity(0.32), lineWidth: 0.75)
                                )
                        )
                }
            }
        }
    }

    // MARK: 单星模式网格

    private var singleModelGrid: some View {
        let columns = Array(repeating: GridItem(.flexible(), spacing: 10), count: 3)
        return VStack(alignment: .leading, spacing: 10) {
            if let error = store.catalogError {
                Label(error, systemImage: "exclamationmark.triangle")
                    .font(.caption)
                    .foregroundStyle(Color(nsColor: .systemRed))
            }
            LazyVGrid(columns: columns, spacing: 10) {
                ForEach(store.models) { model in
                    singleCatalogTile(model)
                }
                ForEach(librarySingles) { model in
                    singleLibraryTile(model)
                }
            }
            if store.hasCustomLegacy {
                CustomModelRow(store: store)
            }
        }
    }

    private func singleCatalogTile(_ model: CatalogModel) -> some View {
        let shared = pleroma.models.first { $0.matches(model) && $0.available }
        let selected = (!pleroma.enabled && store.isSelected(model))
            || (pleroma.isLibrarySingle && shared?.id == pleroma.idSingle)
        let inCatalog = store.isAvailable(model)
        let available = inCatalog || shared != nil
        let isDownloading = store.progressTitle(for: model.id) != nil

        return Button {
            guard !selected, !store.isBusy else { return }
            if !inCatalog, let shared {
                pleroma.useSingle(shared.id)
            } else {
                pleroma.yieldToCatalog()
                store.use(model)
            }
        } label: {
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 6) {
                    Text(shortCatalogTitle(model.title))
                        .font(.system(size: 13, weight: .semibold))
                        .foregroundStyle(.primary)
                        .lineLimit(1)
                    if model.id == store.recommendedModel?.id {
                        Text("推荐")
                            .font(.system(size: 10, weight: .medium))
                            .foregroundStyle(HenosisPalette.purple)
                            .padding(.horizontal, 5)
                            .padding(.vertical, 1)
                            .background(HenosisPalette.purple.opacity(0.16), in: Capsule())
                    }
                    Spacer(minLength: 0)
                    if selected {
                        Image(systemName: "checkmark.circle.fill")
                            .font(.system(size: 12))
                            .foregroundStyle(HenosisPalette.purple)
                    } else if !available {
                        Image(systemName: "arrow.down.circle")
                            .font(.system(size: 12))
                            .foregroundStyle(.secondary)
                    }
                }
                Text(isDownloading
                     ? String(localized: "下载中…")
                     : "\(model.sizeText) · \(available ? String(localized: "已下载") : String(localized: "未下载"))")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
            }
            .padding(12)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(tileBackground(selected: selected))
            .contentShape(RoundedRectangle(cornerRadius: 12))
        }
        .buttonStyle(.plain)
        .disabled(store.isBusy)
    }

    private func singleLibraryTile(_ model: PleromaModel) -> some View {
        let selected = pleroma.isLibrarySingle && pleroma.idSingle == model.id
        return Button {
            guard !selected, !store.isBusy else { return }
            pleroma.useSingle(model.id)
        } label: {
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 6) {
                    Text(model.shortTitle)
                        .font(.system(size: 13, weight: .semibold))
                        .foregroundStyle(.primary)
                        .lineLimit(1)
                    Spacer(minLength: 0)
                    if selected {
                        Image(systemName: "checkmark.circle.fill")
                            .font(.system(size: 12))
                            .foregroundStyle(HenosisPalette.purple)
                    }
                }
                Text("\(ByteCountFormatter.string(fromByteCount: model.size, countStyle: .file)) · \(String(localized: "已下载"))")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
            }
            .padding(12)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(tileBackground(selected: selected))
            .contentShape(RoundedRectangle(cornerRadius: 12))
        }
        .buttonStyle(.plain)
        .disabled(store.isBusy)
    }

    private func tileBackground(selected: Bool) -> some View {
        let fill: Color = selected
            ? HenosisPalette.purple.opacity(scheme == .dark ? 0.22 : 0.12)
            : (scheme == .dark ? Color.white.opacity(0.05) : Color.black.opacity(0.035))
        let stroke: Color = selected
            ? HenosisPalette.purple.opacity(0.65)
            : (scheme == .dark ? Color.white.opacity(0.09) : Color.black.opacity(0.08))
        return RoundedRectangle(cornerRadius: 12)
            .fill(fill)
            .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(stroke, lineWidth: selected ? 1.2 : 0.75))
    }

    // MARK: Syzygy / Henosis 融合条与底部参数微调槽

    private func fusionSection(combination: PleromaCombination?, idA: String, idB: String, weight: Double) -> some View {
        let pctA = Int((weight * 100).rounded())
        let pctB = 100 - pctA

        return VStack(spacing: 12) {
            VStack(spacing: 7) {
                HStack {
                    Text("\(pleroma.shortTitle(of: idA)) · \(pctA)%")
                        .font(.system(size: 12.5))
                        .foregroundStyle(.primary.opacity(0.82))
                        .monospacedDigit()
                    Spacer()
                    if isHenosis {
                        Text("✦ 汇入 Ennoia 精排")
                            .font(.system(size: 11.5, weight: .medium))
                            .foregroundStyle(scheme == .dark ? HenosisPalette.gold.opacity(0.92) : Color(red: 0.70, green: 0.46, blue: 0.10))
                        Spacer()
                    }
                    Text("\(pctB)% · \(pleroma.shortTitle(of: idB))")
                        .font(.system(size: 12.5))
                        .foregroundStyle(.primary.opacity(0.82))
                        .monospacedDigit()
                }

                if isHenosis {
                    HenosisFlowBar(progress: 1.0, height: 7)
                } else {
                    GeometryReader { geo in
                        HStack(spacing: weight <= 0 || weight >= 1 ? 0 : 2) {
                            Rectangle()
                                .fill(LinearGradient(colors: [SyzygyTheme.accent, SyzygyTheme.accent.mix(with: .white, by: 0.22)],
                                                     startPoint: .leading, endPoint: .trailing))
                                .frame(width: geo.size.width * min(max(weight, 0), 1))
                            Rectangle().fill(HenosisPalette.partner(scheme))
                        }
                        .clipShape(Capsule())
                    }
                    .frame(height: 7)
                }
            }

            // 模型格子：交织两格，汇流加一格精排，各格等宽
            HStack(spacing: 0) {
                modelSlot(title: String(localized: "基础"), selectedId: idA, items: slotItems(selected: idA)) { id in
                    if let combination { chooseCombination(pleroma.replacing(.base, in: combination, with: id)) }
                } icon: {
                    BaseModelGlyph(color: SyzygyTheme.accent, size: 16)
                }
                slotDivider
                modelSlot(title: String(localized: "协同"), selectedId: idB, items: slotItems(selected: idB)) { id in
                    if let combination { chooseCombination(pleroma.replacing(.partner, in: combination, with: id)) }
                } icon: {
                    PartnerModelGlyph(color: SyzygyTheme.accent, size: 16)
                }
                if isHenosis, let refiner = pleroma.refiner {
                    slotDivider
                    modelSlot(title: String(localized: "精排"), selectedId: refiner.id, items: [slotItem(refiner, selected: true)]) { _ in
                        if !refiner.available { downloadMissing() }
                    } icon: {
                        RefinerModelGlyph(color: goldText, size: 16)
                    }
                } else if isSyzygy {
                    slotDivider
                    weightSlot(weight)
                }
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 9)
            .background(
                RoundedRectangle(cornerRadius: 10)
                    .fill(trayBg)
                    .overlay(RoundedRectangle(cornerRadius: 10).strokeBorder(trayBorder, lineWidth: 0.75))
            )
        }
    }

    private var trayBg: Color { scheme == .dark ? Color.white.opacity(0.05) : Color.white.opacity(0.65) }
    private var trayBorder: Color { scheme == .dark ? Color.white.opacity(0.09) : Color.black.opacity(0.08) }

    private var slotDivider: some View {
        Rectangle()
            .fill(trayBorder)
            .frame(width: 1, height: 18)
            .padding(.horizontal, 10)
    }

    private func slotItem(_ m: PleromaModel, selected: Bool) -> SlotItem {
        SlotItem(id: m.id, code: m.shortTitle, note: m.pickerNote, selected: selected,
                 needsDownload: !m.available, enabled: m.available || m.canDownload)
    }

    private func slotItems(selected: String) -> [SlotItem] {
        pleroma.models.map { slotItem($0, selected: $0.id == selected) }
    }

    /// 配比滑块，只在交织里有。调过以后可以一键回到预设的配比
    private func weightSlot(_ weight: Double) -> some View {
        HStack(spacing: 8) {
            Text("\(PleromaCombination.percent(weight)):\(PleromaCombination.percent(1 - weight))")
                .font(.callout)
                .foregroundStyle(.secondary)
                .monospacedDigit()
                .fixedSize()
            WeightSlider(value: $pleroma.weightA, label: String(localized: "基础模型的权重")) { pleroma.commitWeight() }
                .disabled(!pleroma.isSyzygy)
            if let pair = pleroma.combination, abs(pleroma.tuned(pair).weightA - weight) >= 0.005 {
                Button {
                    chooseCombination(pleroma.tuned(pair))
                } label: {
                    Image(systemName: "arrow.counterclockwise").font(.system(size: 11, weight: .semibold))
                }
                .buttonStyle(.plain)
                .foregroundStyle(.secondary)
                .help("恢复默认配比")
                .accessibilityLabel("恢复默认配比")
            }
        }
        .frame(maxWidth: .infinity)
    }

    /// 图标、角色名和下拉框排成一行，下拉框占满剩下的宽度
    private func modelSlot<Icon: View>(
        title: String,
        selectedId: String,
        items: [SlotItem],
        onSelect: @escaping (String) -> Void,
        @ViewBuilder icon: () -> Icon
    ) -> some View {
        HStack(spacing: 8) {
            HStack(spacing: 5) {
                icon()
                Text(title).font(.callout).foregroundStyle(.secondary).fixedSize()
            }
            ModelMenuButton(items: items, onSelect: onSelect) {
                HStack(spacing: 4) {
                    Text(items.first { $0.id == selectedId }?.code ?? pleroma.shortTitle(of: selectedId))
                        .font(.callout.weight(.medium))
                        .foregroundStyle(.primary)
                        .lineLimit(1)
                        .truncationMode(.tail)
                    Spacer(minLength: 0)
                    Image(systemName: "chevron.down")
                        .font(.system(size: 10, weight: .semibold))
                        .foregroundStyle(.secondary)
                }
                .padding(.horizontal, 9)
                .padding(.vertical, 4)
                .frame(maxWidth: .infinity)
                .background(
                    Capsule()
                        .fill(scheme == .dark ? Color.white.opacity(0.08) : Color.black.opacity(0.05))
                        .overlay(Capsule().strokeBorder(trayBorder, lineWidth: 0.75))
                )
                .contentShape(Capsule())
            }
            .disabled(pleroma.combination == nil)
        }
        .frame(maxWidth: .infinity)
    }

    // MARK: Henosis 底部 Ennoia 记忆精排层

    private var goldText: Color {
        scheme == .dark ? HenosisPalette.gold : Color(red: 0.68, green: 0.45, blue: 0.10)
    }

    private var ennoiaSize: String {
        ByteCountFormatter.string(fromByteCount: pleroma.refiner?.size ?? 0, countStyle: .file)
    }

    private var ennoiaFooter: some View {
        HStack(spacing: 10) {
            HStack(spacing: 6) {
                Circle()
                    .fill(HenosisPalette.gold.opacity(ennoiaReady ? 1 : 0.4))
                    .frame(width: 6, height: 6)
                Text(ennoiaReady ? "Ennoia 已就绪" : "Ennoia 按需加载")
                    .font(.system(size: 12, weight: .medium))
                    .foregroundStyle(goldText)
                    .fixedSize()
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 4)
            .background(
                Capsule()
                    .fill(HenosisPalette.gold.opacity(scheme == .dark ? 0.14 : 0.16))
                    .overlay(Capsule().strokeBorder(HenosisPalette.gold.opacity(0.30), lineWidth: 0.75))
            )

            Spacer(minLength: 8)

            Text("模型文件 \(ennoiaSize)")
                .font(.system(size: 11.5))
                .monospacedDigit()
                .foregroundStyle(.tertiary)
                .fixedSize()
        }
    }

    /// 缺模型或正在下载：卡片盖上蒙版，只留下载这一件事
    private var masked: Bool { !isSingle && !missing.isEmpty }

    private var maskTitle: String {
        if isHenosis, missing.contains(where: { $0.id == pleroma.refiner?.id }) {
            return String(localized: "下载 Ennoia，体验 Henosis 的全部潜能")
        }
        let names = missing.map(\.shortTitle).joined(separator: "、")
        return isHenosis ? String(localized: "下载 \(names)，体验 Henosis 的全部潜能")
                         : String(localized: "下载 \(names)，体验 Syzygy 的全部潜能")
    }

    private var maskAccent: Color { isHenosis ? goldText : HenosisPalette.badgeColor(tier: tier, scheme: scheme) }

    private var downloadMask: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 16)
                .fill(scheme == .dark ? Color.black.opacity(0.34) : Color.white.opacity(0.52))
            VStack(spacing: 14) {
                TierGlyph(tier: tier, color: maskAccent, size: 28)
                if let downloading {
                    Text("正在下载模型")
                        .font(.system(size: 16, weight: .semibold))
                    HenosisFlowBar(progress: downloading, height: 6)
                        .frame(width: 300)
                    HStack(spacing: 12) {
                        Text("\(Int((downloading * 100).rounded()))%")
                            .font(.callout)
                            .monospacedDigit()
                            .foregroundStyle(.secondary)
                        Button("停止") { store.cancel() }
                            .controlSize(.small)
                            .disabled(!store.canCancel)
                    }
                } else {
                    Text(maskTitle)
                        .font(.system(size: 16, weight: .semibold))
                    Button(action: downloadMissing) {
                        Text("下载（\(downloadSize)）")
                            .font(.system(size: 13, weight: .semibold))
                            .foregroundStyle(Color(red: 0.06, green: 0.08, blue: 0.14))
                            .padding(.horizontal, 20)
                            .padding(.vertical, 8)
                            .background(
                                LinearGradient(colors: isHenosis ? [HenosisPalette.purple, HenosisPalette.gold]
                                                                 : [HenosisPalette.purpleSoft, HenosisPalette.purple],
                                               startPoint: .leading, endPoint: .trailing),
                                in: Capsule()
                            )
                            .contentShape(Capsule())
                    }
                    .buttonStyle(.plain)
                    .disabled(store.isBusy || !missing.allSatisfy(\.canDownload))
                    if offersOtherPresets { otherPresets }
                }
            }
            .multilineTextAlignment(.center)
            .padding(20)
        }
    }

    /// 组合本身的模型没下载时可以换一个组合；只缺 Ennoia 时不用换
    private var offersOtherPresets: Bool {
        pleroma.presets.count > 1 && missing.contains { $0.id != pleroma.refiner?.id }
    }

    private var otherPresets: some View {
        Menu("选择其他组合") {
            ForEach(pleroma.presets.filter { $0 != pleroma.currentPreset }, id: \.self) { preset in
                Button(preset.name) { chooseCombination(preset.combination) }
                    .disabled(pleroma.missingModels(for: preset.combination).contains { !$0.canDownload })
            }
        }
        .menuStyle(.button)
        .buttonStyle(.plain)
        .font(.callout)
        .foregroundStyle(.secondary)
        .fixedSize()
        .disabled(store.isBusy)
    }

    private var downloadSize: String {
        ByteCountFormatter.string(fromByteCount: missing.reduce(0) { $0 + $1.size + $1.vocab_size }, countStyle: .file)
    }

    private func shortCatalogTitle(_ title: String) -> String {
        if let last = title.split(separator: "-").last { return String(last) }
        return title
    }
}

/// 细轨权重滑块。拖动时实时改值，松手后 commit，每格 5%
private struct WeightSlider: View {
    @Binding var value: Double
    let label: String
    let commit: () -> Void

    private let thumb: CGFloat = 14
    private let track: CGFloat = 5

    var body: some View {
        GeometryReader { geo in
            let w = max(geo.size.width - thumb, 1)
            let x = CGFloat(min(max(value, 0), 1)) * w
            ZStack(alignment: .leading) {
                Capsule().fill(Color.primary.opacity(0.14)).frame(height: track)
                Capsule().fill(SyzygyTheme.accent.opacity(0.75)).frame(width: x + thumb / 2, height: track)
                Circle()
                    .fill(Color(red: 0.92, green: 0.88, blue: 1.0))
                    .overlay(Circle().strokeBorder(SyzygyTheme.accent, lineWidth: 2))
                    .shadow(color: SyzygyTheme.accent.opacity(0.6), radius: 4)
                    .frame(width: thumb, height: thumb)
                    .offset(x: x)
            }
            .frame(width: geo.size.width, height: geo.size.height)
            .contentShape(Rectangle())
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { g in
                        let v = min(max((g.location.x - thumb / 2) / w, 0), 1)
                        value = (Double(v) * 20).rounded() / 20
                    }
                    .onEnded { _ in commit() }
            )
        }
        .frame(height: 20)
        .accessibilityElement()
        .accessibilityLabel(label)
        .accessibilityValue("\(PleromaCombination.percent(value))%")
        .accessibilityAdjustableAction { direction in
            switch direction {
            case .increment: value = min(1, value + 0.05)
            case .decrement: value = max(0, value - 0.05)
            @unknown default: return
            }
            commit()
        }
    }
}
