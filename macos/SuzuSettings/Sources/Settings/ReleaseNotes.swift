import AppKit
import SwiftUI

// MARK: - 更新说明（GitHub Release 的 Markdown）
//
// 只渲染发布说明实际用到的写法：标题、段落、列表、引用、分隔线、表格、代码块和图片。行内的粗体、斜体、
// 代码和链接交给 AttributedString(markdown:)。图片只加载 GitHub 上的 https 图片，其余 HTML 标签去掉、不执行
// （见 ReleaseNotesImages.swift）。不用 WebView：设置进程常驻内存，为一篇说明拉起 WebKit 不划算。

enum ReleaseNotes {
    enum AlertKind: String, Equatable {
        case note
        case tip
        case important
        case warning
        case caution

        static func parse(_ line: String) -> AlertKind? {
            let trimmed = line.trimmingCharacters(in: .whitespaces)
            guard trimmed.hasPrefix("[!"), trimmed.hasSuffix("]") else { return nil }
            let key = trimmed.dropFirst(2).dropLast().lowercased()
            return AlertKind(rawValue: key)
        }

        var title: String {
            switch self {
            case .note: return String(localized: "说明")
            case .tip: return String(localized: "提示")
            case .important: return String(localized: "重要")
            case .warning: return String(localized: "注意")
            case .caution: return String(localized: "警告")
            }
        }

        var symbol: String {
            switch self {
            case .note: return "info.circle.fill"
            case .tip: return "lightbulb.fill"
            case .important: return "exclamationmark.bubble.fill"
            case .warning: return "exclamationmark.triangle.fill"
            case .caution: return "exclamationmark.octagon.fill"
            }
        }

        var tint: Color {
            switch self {
            case .note: return .blue
            case .tip: return .green
            case .important: return .purple
            case .warning: return .orange
            case .caution: return .red
            }
        }
    }

    indirect enum Block: Equatable {
        case heading(level: Int, text: String)
        case paragraph(String)
        case list(ordered: Bool, items: [String])
        case quote([Block])
        case alert(AlertKind, [Block])
        case code(String)
        case rule
        case table(header: [String], rows: [[String]])
        /// 一张图（含 GIF）。width 为 img 的 width：percent 时是占可用宽度的百分比，否则是像素上限；为空时按原始大小
        case image(url: String, alt: String, width: Double?, percent: Bool)
    }

    /// 应用内不显示末尾的“下载”一节：三端安装包的表格在这里没有意义，应用自己会下载 macOS 安装包
    static func trimmedForApp(_ markdown: String) -> String {
        var lines = markdown.replacingOccurrences(of: "\r\n", with: "\n").components(separatedBy: "\n")
        if let cut = lines.firstIndex(where: { line in
            let t = line.trimmingCharacters(in: .whitespaces)
            guard t.hasPrefix("#") else { return false }
            return t.drop(while: { $0 == "#" }).trimmingCharacters(in: .whitespaces) == "下载"
        }) {
            lines.removeSubrange(cut...)
        }
        while let last = lines.last, isRule(last) || last.trimmingCharacters(in: .whitespaces).isEmpty {
            lines.removeLast()
        }
        return lines.joined(separator: "\n")
    }

    static func parse(_ markdown: String) -> [Block] {
        parseLines(normalizedHTML(markdown.replacingOccurrences(of: "\r\n", with: "\n")).components(separatedBy: "\n"))
    }

    private static func parseLines(_ lines: [String]) -> [Block] {
        var blocks: [Block] = []
        var para: [String] = []
        var i = 0
        func flush() {
            if !para.isEmpty { blocks.append(.paragraph(para.joined(separator: "\n"))) }
            para.removeAll()
        }
        while i < lines.count {
            let raw = lines[i]
            let t = raw.trimmingCharacters(in: .whitespaces)
            if t.isEmpty { flush(); i += 1; continue }
            if t.hasPrefix("```") {
                flush()
                var body: [String] = []
                i += 1
                while i < lines.count, !lines[i].trimmingCharacters(in: .whitespaces).hasPrefix("```") {
                    body.append(lines[i]); i += 1
                }
                i += 1
                blocks.append(.code(body.joined(separator: "\n")))
                continue
            }
            if isHTMLLine(t) { flush(); blocks += imageBlocks(htmlLine: t); i += 1; continue }
            if let images = standaloneImage(t) { flush(); blocks += images; i += 1; continue }
            if let (level, text) = heading(t) { flush(); blocks.append(.heading(level: level, text: text)); i += 1; continue }
            if isRule(t) { flush(); blocks.append(.rule); i += 1; continue }
            if t.hasPrefix(">") {
                flush()
                var inner: [String] = []
                while i < lines.count {
                    let q = lines[i].trimmingCharacters(in: .whitespaces)
                    guard q.hasPrefix(">") else { break }
                    var rest = q.dropFirst()
                    if rest.hasPrefix(" ") { rest = rest.dropFirst() }
                    inner.append(String(rest)); i += 1
                }
                if let first = inner.first, let kind = AlertKind.parse(first) {
                    blocks.append(.alert(kind, parseLines(Array(inner.dropFirst()))))
                } else {
                    blocks.append(.quote(parseLines(inner)))
                }
                continue
            }
            if t.hasPrefix("|"), i + 1 < lines.count, isTableSeparator(lines[i + 1]) {
                flush()
                let header = cells(t)
                var rows: [[String]] = []
                i += 2
                while i < lines.count {
                    let r = lines[i].trimmingCharacters(in: .whitespaces)
                    guard r.hasPrefix("|") else { break }
                    var c = cells(r)
                    if c.count < header.count { c += Array(repeating: "", count: header.count - c.count) }
                    rows.append(Array(c.prefix(header.count))); i += 1
                }
                blocks.append(.table(header: header, rows: rows))
                continue
            }
            if let (ordered, first) = listItem(t) {
                flush()
                var items = [first]
                i += 1
                while i < lines.count {
                    let l = lines[i]
                    let lt = l.trimmingCharacters(in: .whitespaces)
                    if lt.isEmpty {
                        // 空行后紧跟同类列表项时仍算同一个列表
                        if i + 1 < lines.count, let (o, _) = listItem(lines[i + 1].trimmingCharacters(in: .whitespaces)), o == ordered {
                            i += 1; continue
                        }
                        break
                    }
                    if let (o, text) = listItem(lt), o == ordered { items.append(text); i += 1; continue }
                    // 缩进的续行并入上一项
                    if l.hasPrefix("  ") || l.hasPrefix("\t") { items[items.count - 1] += " " + lt; i += 1; continue }
                    break
                }
                blocks.append(.list(ordered: ordered, items: items))
                continue
            }
            para.append(t)
            i += 1
        }
        flush()
        return blocks
    }

    private static func heading(_ t: String) -> (Int, String)? {
        let hashes = t.prefix(while: { $0 == "#" }).count
        guard (1...6).contains(hashes), t.count > hashes, t[t.index(t.startIndex, offsetBy: hashes)] == " " else { return nil }
        return (hashes, t.dropFirst(hashes).trimmingCharacters(in: .whitespaces))
    }

    private static func isRule(_ line: String) -> Bool {
        let t = line.replacingOccurrences(of: " ", with: "")
        guard t.count >= 3, let c = t.first, "-*_".contains(c) else { return false }
        return t.allSatisfy { $0 == c }
    }

    private static func isTableSeparator(_ line: String) -> Bool {
        let t = line.trimmingCharacters(in: .whitespaces)
        guard t.hasPrefix("|"), t.contains("-") else { return false }
        return t.allSatisfy { "|-: ".contains($0) }
    }

    private static func cells(_ row: String) -> [String] {
        var t = row.trimmingCharacters(in: .whitespaces)
        if t.hasPrefix("|") { t.removeFirst() }
        if t.hasSuffix("|") { t.removeLast() }
        return t.components(separatedBy: "|").map { $0.trimmingCharacters(in: .whitespaces) }
    }

    private static func listItem(_ t: String) -> (Bool, String)? {
        for m in ["- ", "* ", "+ "] where t.hasPrefix(m) { return (false, String(t.dropFirst(2))) }
        let digits = t.prefix(while: \.isNumber)
        if !digits.isEmpty, t.dropFirst(digits.count).hasPrefix(". ") {
            return (true, String(t.dropFirst(digits.count + 2)))
        }
        return nil
    }

    /// 行内格式。段落中间的图片只留说明文字，不加载；HTML 标签去掉
    static func inline(_ s: String) -> AttributedString {
        let noImages = strippingInlineHTML(s).replacingOccurrences(of: #"!\[([^\]]*)\]\([^)]*\)"#, with: "$1", options: .regularExpression)
        let opts = AttributedString.MarkdownParsingOptions(interpretedSyntax: .inlineOnlyPreservingWhitespace)
        return (try? AttributedString(markdown: noImages, options: opts)) ?? AttributedString(noImages)
    }
}

struct ReleaseNotesView: View {
    let blocks: [ReleaseNotes.Block]

    init(markdown: String) { blocks = ReleaseNotes.parse(ReleaseNotes.trimmedForApp(markdown)) }
    init(blocks: [ReleaseNotes.Block]) { self.blocks = blocks }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            ForEach(Array(blocks.enumerated()), id: \.offset) { _, block in
                view(for: block)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .textSelection(.enabled)
    }

    @ViewBuilder
    private func view(for block: ReleaseNotes.Block) -> some View {
        switch block {
        case .heading(let level, let text):
            Text(ReleaseNotes.inline(text))
                .font(level <= 1 ? .pageTitle2.weight(.semibold) : level == 2 ? .pageTitle3.weight(.semibold) : .pageHeadline)
                .padding(.top, 6)
        case .paragraph(let text):
            Text(ReleaseNotes.inline(text))
                .fixedSize(horizontal: false, vertical: true)
        case .list(let ordered, let items):
            VStack(alignment: .leading, spacing: 6) {
                ForEach(Array(items.enumerated()), id: \.offset) { idx, item in
                    HStack(alignment: .firstTextBaseline, spacing: 8) {
                        Text(ordered ? "\(idx + 1)." : "•")
                            .foregroundStyle(.secondary)
                            .monospacedDigit()
                        Text(ReleaseNotes.inline(item))
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
            }
            .padding(.leading, 4)
        case .quote(let inner):
            HStack(alignment: .top, spacing: 10) {
                RoundedRectangle(cornerRadius: 1.5)
                    .fill(SyzygyTheme.accent.opacity(0.6))
                    .frame(width: 3)
                ReleaseNotesView(blocks: inner)
                    .foregroundStyle(.secondary)
            }
            .fixedSize(horizontal: false, vertical: true)
        case .alert(let kind, let inner):
            HStack(alignment: .top, spacing: 10) {
                RoundedRectangle(cornerRadius: 1.5)
                    .fill(kind.tint.opacity(0.85))
                    .frame(width: 3)
                VStack(alignment: .leading, spacing: 6) {
                    Label(kind.title, systemImage: kind.symbol)
                        .font(.pageCallout.weight(.semibold))
                        .foregroundStyle(kind.tint)
                    ReleaseNotesView(blocks: inner)
                }
            }
            .padding(10)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(kind.tint.opacity(0.07), in: RoundedRectangle(cornerRadius: 8))
            .fixedSize(horizontal: false, vertical: true)
        case .code(let text):
            Text(text)
                .font(.pageCallout.monospaced())
                .padding(10)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.secondary.opacity(0.1), in: RoundedRectangle(cornerRadius: 6))
        case .rule:
            Divider().padding(.vertical, 4)
        case .image(let url, let alt, let width, let percent):
            ReleaseNotesImage(url: url, alt: alt, width: width, percent: percent)
        case .table(let header, let rows):
            Grid(alignment: .leading, horizontalSpacing: 16, verticalSpacing: 8) {
                GridRow {
                    ForEach(Array(header.enumerated()), id: \.offset) { _, cell in
                        Text(ReleaseNotes.inline(cell)).fontWeight(.semibold)
                    }
                }
                Divider().gridCellUnsizedAxes(.horizontal)
                ForEach(Array(rows.enumerated()), id: \.offset) { _, row in
                    GridRow {
                        ForEach(Array(row.enumerated()), id: \.offset) { _, cell in
                            Text(ReleaseNotes.inline(cell))
                        }
                    }
                }
            }
            .padding(12)
            .background(Color.secondary.opacity(0.06), in: RoundedRectangle(cornerRadius: 8))
        }
    }
}

// MARK: - 更新弹窗：顶部版本信息，中间说明可滚动，底部操作区固定

struct UpdateSheet: View {
    @ObservedObject var store: SettingsStore
    let release: GitHubReleaseInfo

    private static let byteFormatter: ByteCountFormatter = {
        let f = ByteCountFormatter()
        f.countStyle = .file
        return f
    }()

    var body: some View {
        VStack(spacing: 0) {
            header
            Divider()
            ScrollView {
                ReleaseNotesView(markdown: release.notes.isEmpty ? String(localized: "此版本没有更新说明。") : release.notes)
                    .padding(.horizontal, 24)
                    .padding(.vertical, 16)
            }
            Divider()
            footer
        }
        .frame(minWidth: 560, idealWidth: 620, minHeight: 420, idealHeight: 560)
    }

    var header: some View {
        HStack(alignment: .center, spacing: 14) {
            Image(nsImage: NSApp?.applicationIconImage ?? NSImage())
                .resizable()
                .frame(width: 52, height: 52)
            VStack(alignment: .leading, spacing: 3) {
                Text("Suzu \(release.version.description) 可用")
                    .font(.pageTitle2.weight(.semibold))
                Text(subtitle)
                    .font(.pageCallout)
                    .foregroundStyle(.secondary)
            }
            Spacer()
            Button {
                store.showUpdateSheet = false
            } label: {
                Image(systemName: "xmark")
            }
            .buttonStyle(.borderless)
            .keyboardShortcut(.cancelAction)
            .help(String(localized: "稍后"))
        }
        .padding(.horizontal, 24)
        .padding(.vertical, 18)
    }

    private var subtitle: String {
        var parts = [String(localized: "当前版本 \(AppUpdater.currentVersion.description)")]
        if release.assetSize > 0 { parts.append(Self.byteFormatter.string(fromByteCount: release.assetSize)) }
        if !release.title.isEmpty { parts.append(release.title) }
        return parts.joined(separator: " · ")
    }

    @ViewBuilder
    var footer: some View {
        VStack(alignment: .leading, spacing: 10) {
            switch store.updatePhase {
            case .downloading(_, let received, let total):
                HStack {
                    Text("正在下载…")
                    Spacer()
                    Text(total > 0
                         ? "\(Self.byteFormatter.string(fromByteCount: received)) / \(Self.byteFormatter.string(fromByteCount: total))"
                         : Self.byteFormatter.string(fromByteCount: received))
                        .font(.pageCaption.monospacedDigit())
                        .foregroundStyle(.secondary)
                }
                if total > 0 { ProgressView(value: Double(received), total: Double(total)) } else { ProgressView() }
            case .readyToInstall:
                Text("已打开安装器，请按提示完成更新。")
                    .font(.pageCallout)
                    .foregroundStyle(.secondary)
            case .failed(let message):
                Text(message).foregroundStyle(.orange)
            default:
                EmptyView()
            }
            if let note = store.updatePreviewNote {
                Text(note).font(.pageCaption).foregroundStyle(.secondary)
            }
            HStack(spacing: 10) {
                Link(destination: release.htmlURL) {
                    Label("在 GitHub 查看完整更新说明", systemImage: "arrow.up.right.square")
                }
                .font(.pageCallout)
                Spacer()
                switch store.updatePhase {
                case .downloading:
                    Button("取消下载") { store.cancelUpdateDownload() }
                case .readyToInstall(_, let fileURL):
                    Button("关闭") { store.showUpdateSheet = false }
                    Button("重新打开安装器") { NSWorkspace.shared.open(fileURL) }
                        .buttonStyle(.borderedProminent)
                        .keyboardShortcut(.defaultAction)
                default:
                    Button("跳过此版本") {
                        store.showUpdateSheet = false
                        store.skipAvailableUpdate(release)
                    }
                    .buttonStyle(.borderless)
                    .foregroundStyle(.secondary)
                    Button("稍后") { store.showUpdateSheet = false }
                    Button("下载并安装") { store.downloadAndInstallUpdate(release) }
                        .buttonStyle(.borderedProminent)
                        .keyboardShortcut(.defaultAction)
                }
            }
        }
        .padding(.horizontal, 24)
        .padding(.vertical, 16)
    }
}

// MARK: - 预览数据（--preview-update）：用 v1.7.0 的真实说明展示更新弹窗，不写更新状态，不下载

extension ReleaseNotes {
    static func previewRelease(current: SemanticVersion = AppUpdater.currentVersion) -> GitHubReleaseInfo {
        let next = SemanticVersion(major: current.major, minor: current.minor + 1, patch: 0)
        return GitHubReleaseInfo(
            tagName: "Suzu-ime-preview",
            version: next,
            title: String(localized: "预览数据"),
            notes: sample,
            htmlURL: AppUpdater.releasesPageURL,
            assetName: "suzu-macos-\(next.description).pkg",
            assetURL: AppUpdater.releasesPageURL,
            assetSize: 48_300_000,
            assetSHA256: nil,
            publishedAt: nil
        )
    }

    /// Suzu IME v1.8.0 的发布说明原文，供预览与自检使用
    static let sample = """
Suzu 1.8.0 迎来新一轮 AI 推理性能优化，在降低输入延迟的同时进一步减少内存占用。Windows 版新增实验性 GPU 加速，桌面端完善快捷键自定义与中英混输功能，三端同步改善误触纠错、隐私保护及设置体验。

本次更新同步覆盖 Android、macOS 与 Windows 三端。

## 新增

- **GPU 加速（实验性）**（Windows）：支持使用独立显卡加速 AI 推理，进一步降低输入延迟。需要至少 1 GB 显存的独立显卡，默认关闭，可在“AI 与排序”中开启。加速效果不佳时将自动切换至 CPU。
- **中英混输模式**（macOS、Windows）：提供关闭、仅大写开头及大小写三种识别模式，兼顾英文输入体验与拼音识别准确率。
- **模糊音排序调节**：支持单独调整模糊音候选的排序优先级，进一步适应个人发音与输入习惯。
- **快捷键自定义**（macOS、Windows）：新增中英标点、简繁切换、AI 排序开关及方案菜单的快捷键设置，支持快捷键冲突检测。
- **托盘快捷操作**（Windows）：可直接通过系统托盘切换中英文、简繁体、标点及 AI 排序状态。
- **应用内更新说明**：检查到新版本时，可直接在应用内查看完整的更新内容。

## 性能优化

进一步优化三端的 CPU 推理性能与内存占用，并为 Windows 版引入 GPU 加速。

以下为 Windows 版联合推理模式的实测结果：

| 优化项目 | 优化前 | 优化后 | 降幅 |
| --- | ---: | ---: | ---: |
| CPU 末键延迟（P50） | 14.1 ms | 9.4 ms | 33% |
| CPU 末键延迟（P99） | 63 ms | 36 ms | 43% |
| CPU 私有内存占用 | 218 MB | 103 MB | 53% |
| GPU 末键延迟（P50） | 13.5 ms | 6.3 ms | 53% |
| GPU 末键延迟（P99） | 63.3 ms | 16.8 ms | 73% |

测试设备：AMD Ryzen 7 9700X、NVIDIA GeForce RTX 5070。CPU 优化与 GPU 加速采用各自的对照基线，实际提升幅度因设备而异。

## 改进

- **隐私保护**：在密码框、无痕模式等受限输入场景中暂停学习个人输入习惯，避免影响其他输入场景的候选排序。
- **误触纠错**：优化纠错候选的生成与排序策略，减少输入过程中的错误纠正。
- **设置体验**：统一三端的功能名称、说明及排序参数行为，使跨平台使用体验更加一致。
- **AI 启动体验**：优化模型预热与纠错初始化流程，提升启动阶段的稳定性。

## 修复

- 修复 Windows 版部分输入法快捷键无法正常使用的问题。
- 修复 Windows 版简繁切换无法正常使用的问题。
- 修复桌面端未安装语法模型时反复产生错误日志的问题。
- 修复自定义模糊音排序参数被意外重置及 macOS 设置显示不同步的问题。
- 修复部分模糊音候选排序异常的问题。
- 修复部分场景下英文候选错误占据中文候选首位的问题。
- 修复部分选词后退格时，候选高亮位置及组字内容异常的问题。
- 修复 macOS 版取消更新下载后出现异常提示的问题。
- 修复 macOS 版候选栏的内存泄漏问题。

## 使用与升级说明

**桌面端混输模式**

新安装默认使用“仅大写开头”模式，已有用户升级后保留原有的大小写识别行为，可在设置中自行调整。

**模型缓存**

首次运行时将生成约 100 MB 的本地推理优化缓存，用于提升后续推理性能。缓存删除后会自动重建。

---

## 下载

| 平台 | 版本 | 安装包 |
| --- | --- | --- |
| Android | v1.8.0 | APK（arm64 / i8mm） |
| macOS | v0.5.0（预览版） | PKG（Apple Silicon） |
| Windows | v0.4.0（预览版） | EXE（x64） |

系统要求、版本选择及安装方法请参阅 [README](https://github.com/1zumiii/suzu-ime#快速开始)。
"""
}
