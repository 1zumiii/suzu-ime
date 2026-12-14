import AppKit
import SwiftUI

// MARK: - 更新说明（GitHub Release 的 Markdown）
//
// 只渲染发布说明实际用到的写法：标题、段落、列表、引用、分隔线、表格和代码块。行内的粗体、斜体、
// 代码和链接交给 AttributedString(markdown:)。不加载远程图片（只显示说明文字），不执行 HTML。
// 不用 WebView：设置进程常驻内存，为一篇说明拉起 WebKit 不划算。

enum ReleaseNotes {
    indirect enum Block: Equatable {
        case heading(level: Int, text: String)
        case paragraph(String)
        case list(ordered: Bool, items: [String])
        case quote([Block])
        case code(String)
        case rule
        case table(header: [String], rows: [[String]])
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
        parseLines(markdown.replacingOccurrences(of: "\r\n", with: "\n").components(separatedBy: "\n"))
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
                blocks.append(.quote(parseLines(inner)))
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

    /// 行内格式。图片只留说明文字，不加载
    static func inline(_ s: String) -> AttributedString {
        let noImages = s.replacingOccurrences(of: #"!\[([^\]]*)\]\([^)]*\)"#, with: "$1", options: .regularExpression)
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
                .font(level <= 1 ? .title2.weight(.semibold) : level == 2 ? .title3.weight(.semibold) : .headline)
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
                    .fill(Color.accentColor.opacity(0.6))
                    .frame(width: 3)
                ReleaseNotesView(blocks: inner)
                    .foregroundStyle(.secondary)
            }
            .fixedSize(horizontal: false, vertical: true)
        case .code(let text):
            Text(text)
                .font(.callout.monospaced())
                .padding(10)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.secondary.opacity(0.1), in: RoundedRectangle(cornerRadius: 6))
        case .rule:
            Divider().padding(.vertical, 4)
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
                    .font(.title2.weight(.semibold))
                Text(subtitle)
                    .font(.callout)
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
                        .font(.caption.monospacedDigit())
                        .foregroundStyle(.secondary)
                }
                if total > 0 { ProgressView(value: Double(received), total: Double(total)) } else { ProgressView() }
            case .readyToInstall(_, let fileURL):
                HStack {
                    Text("已打开安装器，请按提示完成更新。").foregroundStyle(.secondary)
                    Spacer()
                    Button("重新打开安装器") { NSWorkspace.shared.open(fileURL) }
                }
            case .failed(let message):
                Text(message).foregroundStyle(.orange)
            default:
                EmptyView()
            }
            if let note = store.updatePreviewNote {
                Text(note).font(.caption).foregroundStyle(.secondary)
            }
            HStack(spacing: 10) {
                Link(destination: release.htmlURL) {
                    Label("在 GitHub 查看完整更新说明", systemImage: "arrow.up.right.square")
                }
                .font(.callout)
                Spacer()
                if case .downloading = store.updatePhase {
                    Button("取消下载") { store.cancelUpdateDownload() }
                } else {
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
                        .disabled(isReady)
                }
            }
        }
        .padding(.horizontal, 24)
        .padding(.vertical, 16)
    }

    private var isReady: Bool {
        if case .readyToInstall = store.updatePhase { return true }
        return false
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

    /// Suzu IME v1.7.0 的发布说明原文，供预览与自检使用
    static let sample = """
Suzu 1.7.0 带来全新的 AI 键盘误触纠错功能，即使误触相邻按键，也能结合上下文找到更符合语境的候选词。同时，桌面端新增白霜词库在线更新与设置迁移功能，并进一步降低 AI 推理的资源占用与模型切换耗时。

本次更新同步覆盖 Android、macOS 与 Windows 三端。

## 新增

- **AI 键盘误触纠错**：自动识别相邻按键误触，结合上下文提供纠错候选，减少因按错键而反复删除、重新输入的情况。支持长句后台补算，两项功能均默认开启，可在设置中调整。
- **白霜词库在线更新**（macOS、Windows）：支持在线检查与一键更新白霜词库，有新版本时自动显示更新提示。
- **设置导出与导入**（macOS、Windows）：支持备份和恢复个人设置、候选映射及外观配置，方便迁移至其他设备。
- **应用专属键盘外观**（Android）：支持为不同应用单独指定键盘的浅色或深色外观，优化深浅色配色设置入口。
- **选词习惯撤回时限**：支持自定义退格撤回选词记录的有效时限，可在 0～10 秒之间调整，默认 3 秒，设为 0 可关闭撤回功能。
- **设置快捷入口**（macOS）：可直接从系统 “应用程序” 目录打开 Suzu 设置。

## 改进与性能

- **纠错资源占用**：双模型模式下，纠错功能的额外内存占用由约 113 MiB 降至 35～37 MiB，减少约 68%，冷启动耗时缩短至约 30 ms。
- **模型切换性能**：优化不同词表模型之间的切换流程，词典处理耗时由约 450 ms 降至 8 ms，减少约 98%。
- **设置体验**（macOS、Windows）：完善高级排序参数的风险提示，优化版本更新提醒。
- 更新内置白霜词库名录。

## 修复

- 修复近期使用过的短词可能抢占整句候选首位的问题，避免个人选词习惯干扰整句输入。同时调整最近用词的排序提升范围为第 2～9 位，原有首位提升配置将自动调整为第 2 位。
- 修复 Windows 版滚动设置页面时，可能意外修改数值设置的问题（#8）。
- 修复 Windows 版组字内容包含汉字时，退格可能导致光标位置异常的问题（#8）。
- 修复白霜词库更新检查偶尔获取旧版本信息的问题。

> **Windows 用户升级提示**
>
> 由于旧版本存在滚动页面时可能意外修改设置的问题，建议升级后检查 “AI 与排序” 中的参数，或恢复默认设置。

---

## 下载

| 平台 | 版本 | 安装包 |
| --- | --- | --- |
| Android | v1.7.0 | APK（arm64 / i8mm） |
| macOS | v0.4.0（预览版） | PKG（Apple Silicon） |
| Windows | v0.3.0（预览版） | EXE（x64） |

系统要求、版本选择及安装方法请参阅 [README](https://github.com/1zumiii/suzu-ime#快速开始)。
"""
}
