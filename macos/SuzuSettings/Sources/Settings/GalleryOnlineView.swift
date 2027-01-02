import SwiftUI

// MARK: - 方寸画廊“在线”分类

/// 打开在线画廊后，读取中或读取失败时显示在筛选栏下方；读取成功不占位置
struct OnlineStatusLine: View {
    @ObservedObject var online: OnlineGallery

    var body: some View {
        switch online.phase {
        case .idle, .loading:
            HStack(spacing: 8) {
                ProgressView().controlSize(.small)
                Text("正在读取在线画廊…").font(.pageCaption).foregroundStyle(.secondary)
            }
        case .failed(let message):
            HStack(spacing: 8) {
                Label(String(localized: "无法连接在线画廊：\(message)"), systemImage: "icloud.slash")
                    .font(.pageCaption)
                    .foregroundStyle(.orange)
                    .lineLimit(2)
                Button("重试") { Task { await online.load() } }
                    .buttonStyle(.link)
                    .font(.pageCaption)
            }
        case .loaded:
            EmptyView()
        }
    }
}

/// 方寸画廊页标题栏右侧：“在线”开关与下载源设置
struct GalleryOnlineHeaderControls: View {
    @ObservedObject var online: OnlineGallery
    @AppStorage(OnlineGallery.modeKey) private var onlineMode = true
    @State private var showSource = false

    var body: some View {
        HStack(spacing: 10) {
            Toggle("在线画廊", isOn: $onlineMode)
                .toggleStyle(.switch)
                .controlSize(.small)
            Button {
                showSource = true
            } label: {
                Label("下载源", systemImage: "gearshape").labelStyle(.iconOnly)
            }
            .buttonStyle(.borderless)
            .help("下载源")
            .popover(isPresented: $showSource, arrowEdge: .bottom) {
                GallerySourcePopover(online: online)
            }
        }
        .fixedSize()
    }
}

private struct GallerySourcePopover: View {
    @ObservedObject var online: OnlineGallery
    @State private var useCustom = false
    @State private var custom = ""

    private var customURL: URL? {
        let t = custom.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let url = URL(string: t), let scheme = url.scheme?.lowercased(),
              scheme == "https" || scheme == "http", url.host() != nil else { return nil }
        return url
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("下载源").font(.pageHeadline)
            Picker("", selection: $useCustom) {
                Text("官方源").tag(false)
                Text("自定义").tag(true)
            }
            .pickerStyle(.radioGroup)
            .labelsHidden()
            if useCustom {
                TextField("画廊索引地址（catalog.json）", text: $custom)
                    .studioInput()
                    .frame(width: 320)
                Text("只有带官方签名的主题才显示官方标识。")
                    .font(.pageCaption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            } else {
                Text(OnlineGallery.defaultCatalogURL.absoluteString)
                    .font(.pageCaption.monospaced())
                    .foregroundStyle(.secondary)
                    .textSelection(.enabled)
                    .fixedSize(horizontal: false, vertical: true)
            }
            statusLine
            HStack {
                Spacer()
                Button("应用") { online.setSource(useCustom ? customURL : nil) }
                    .buttonStyle(.borderedProminent)
                    .disabled(useCustom && customURL == nil)
            }
        }
        .padding(16)
        .frame(width: 352)
        .onAppear {
            useCustom = online.isCustomSource
            custom = online.isCustomSource ? online.catalogURL.absoluteString : ""
        }
    }

    @ViewBuilder
    private var statusLine: some View {
        switch online.phase {
        case .loaded:
            Label(String(localized: "已连接，\(online.themes.count) 个主题"), systemImage: "checkmark.circle")
                .font(.pageCaption).foregroundStyle(.secondary)
        case .loading:
            Label("正在连接…", systemImage: "arrow.triangle.2.circlepath")
                .font(.pageCaption).foregroundStyle(.secondary)
        case .failed(let message):
            Label(String(localized: "无法连接：\(message)"), systemImage: "exclamationmark.triangle")
                .font(.pageCaption).foregroundStyle(.orange)
                .fixedSize(horizontal: false, vertical: true)
        case .idle:
            EmptyView()
        }
    }
}

struct OnlineThemeCard: View {
    let theme: GalleryCatalog.Theme
    let media: GalleryPreviewMedia
    /// 预览图还在下载：显示骨架，不先画默认外观再换
    var loading = false
    let status: OnlineThemeStatus
    let downloading: Bool
    let busy: Bool
    let onDownload: () -> Void
    let onApply: (String) -> Void

    @State private var hovered = false

    private var accent: Color { SyzygyTheme.accent }
    private var official: Bool { theme.claimsOfficial }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Group {
                if loading {
                    GallerySkeleton()
                } else {
                    GalleryMiniPreview(settings: theme.appearance ?? AppearanceSettings(), media: media,
                                       folder: URL(fileURLWithPath: "/var/empty"))   // 场景外观用效果图
                }
            }
                .frame(height: GalleryMiniPreview.height)
                .frame(maxWidth: .infinity)
                .clipShape(RoundedRectangle(cornerRadius: 9))
                .overlay(alignment: .topTrailing) {
                    if theme.usesScene {
                        GalleryKindBadge(kind: theme.traced ? .traced : .scene).padding(8)
                    } else if theme.animated && !loading {
                        GalleryKindBadge(kind: .motion).padding(8)
                    }
                }

            HStack(alignment: .center, spacing: 6) {
                Text(theme.name)
                    .font(.pageSubheadline.weight(.semibold))
                    .lineLimit(1)
                HStack(spacing: 3) {
                    Image(systemName: official ? "checkmark.seal.fill" : "person.circle")
                        .font(.system(size: 11.5))
                        .foregroundStyle(official ? accent : Color.secondary)
                    Text(theme.author)
                        .font(.pageCaption)
                        .foregroundStyle(official ? Color.primary.opacity(0.82) : Color.secondary)
                        .lineLimit(1)
                }
                .padding(.horizontal, 5)
                .padding(.vertical, 1.5)
                .background(Capsule().fill(Color.primary.opacity(official ? 0.09 : 0.05)))
                .help(official ? "官方主题" : "未验证作者身份")
                Spacer(minLength: 4)
                Text("在线")
                    .font(.pageCaption)
                    .foregroundStyle(.secondary)
                    .padding(.horizontal, 6)
                    .padding(.vertical, 2)
                    .background(Capsule().fill(Color.primary.opacity(0.07)))
            }
            .frame(height: 22)   // 与本地卡片的标题行（收藏按钮 22 pt）等高，下载前后卡片高度不变

            HStack(spacing: 6) {
                actionButton
                Spacer(minLength: 0)
                Text("v\(theme.version) · \(ByteCountFormatter.string(fromByteCount: Int64(theme.package.size), countStyle: .file))")
                    .font(.pageCaption.monospacedDigit())
                    .foregroundStyle(.secondary)
            }
            .frame(height: 24)   // 与本地卡片的按钮行（更多菜单 24 pt）等高
        }
        .padding(12)
        .background(
            RoundedRectangle(cornerRadius: 12)
                .fill(SyzygyTheme.galleryCardSurface(hovered: hovered))
        )
        .overlay(
            RoundedRectangle(cornerRadius: 12)
                .strokeBorder(SyzygyTheme.galleryCardBorder(hovered: hovered), lineWidth: 1)
        )
        .onHover { hovered = $0 }
        .animation(.easeOut(duration: 0.15), value: hovered)
    }

    @ViewBuilder
    private var actionButton: some View {
        if downloading {
            HStack(spacing: 6) {
                ProgressView().controlSize(.small)
                Text("正在下载…").font(.pageCaption).foregroundStyle(.secondary)
            }
        } else {
            switch status {
            case .notInstalled:
                Button("下载", action: onDownload)
                    .buttonStyle(CardActionStyle(lit: hovered))
                    .disabled(busy)
            case .updateAvailable(let localId, let from):
                Button("更新", action: onDownload)
                    .buttonStyle(CardActionStyle(lit: hovered))
                    .disabled(busy)
                    .help("本地版本 \(from)")
                Button("应用旧版") { onApply(localId) }
                    .buttonStyle(.bordered)
                    .disabled(busy)
            case .installed(let localId):
                Button("应用") { onApply(localId) }
                    .buttonStyle(.bordered)
                    .disabled(busy)
                Label("已下载", systemImage: "checkmark")
                    .font(.pageCaption)
                    .foregroundStyle(.secondary)
            case .needsAppUpdate(let version):
                Text("需要 Suzu \(version) 或更新版本")
                    .font(.pageCaption)
                    .foregroundStyle(.secondary)
            }
        }
    }
}

/// 卡片预览右上角的标记：“动态”是外观里有动图或背景滚动，“实时渲染”是场景主题，“光线追踪”是用到光线追踪的场景主题。
/// 只标最高的一种，与 Windows 相同。
/// 样式与卡片上的来源小标签一致，压在预览上用半透明底
struct GalleryKindBadge: View {
    enum Kind {
        case motion, scene, traced
        var symbol: String { switch self { case .motion: "sparkles"; case .scene: "bolt.fill"; case .traced: "rays" } }
        var title: LocalizedStringKey { switch self { case .motion: "动态"; case .scene: "实时渲染"; case .traced: "光线追踪" } }
        var help: LocalizedStringKey {
            switch self {
            case .motion: "包含动图或滚动背景"
            case .scene: "光影和动画由渲染引擎实时绘制"
            case .traced: "折射和阴影由光线追踪实时计算"
            }
        }
    }
    let kind: Kind
    @Environment(\.colorScheme) private var colorScheme

    var body: some View {
        let isDark = colorScheme == .dark
        HStack(spacing: 3) {
            Image(systemName: kind.symbol)
                .font(.system(size: 9.5, weight: .semibold))
            Text(kind.title)
                .font(.pageCaption)
        }
        .foregroundStyle(isDark ? Color.white.opacity(0.78) : Color.primary.opacity(0.82))
        .padding(.horizontal, 6)
        .padding(.vertical, 2)
        .background(Capsule().fill(Color.white.opacity(isDark ? 0.10 : 0.82)))
        .help(kind.help)
        .accessibilityElement(children: .combine)
    }
}
