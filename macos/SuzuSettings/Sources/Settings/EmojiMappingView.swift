import AppKit
import SwiftUI

// MARK: - 候选映射（emoji_custom.txt）

struct EmojiMappingView: View {
    @ObservedObject var store: SettingsStore
    @Environment(\.syzygyActive) private var syzygyActive

    @State private var editingId: UUID?
    @State private var isNewDraft: Bool = false
    @State private var editKey: String = ""
    @State private var editCandidates: String = ""

    var body: some View {
        VStack(spacing: 0) {
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    // 列表标题栏：我的映射 + 数量 + 右上角蓝色添加按钮
                    HStack(alignment: .center) {
                        HStack(alignment: .firstTextBaseline, spacing: 8) {
                            Text("我的映射")
                                .font(.headline)
                            Text("\(store.emojiEntries.count) 项")
                                .font(.subheadline)
                                .foregroundStyle(.secondary)
                        }
                        Spacer()
                        Button {
                            addNewMapping()
                        } label: {
                            Label("添加映射", systemImage: "plus")
                        }
                        .buttonStyle(.borderedProminent)
                    }

                    // 卡片式列表（默认干净展示，点击或点铅笔行内编辑）
                    VStack(spacing: 0) {
                        // 表头
                        HStack(spacing: 12) {
                            Text("拼音或词语")
                                .font(.caption.weight(.medium))
                                .foregroundStyle(.secondary)
                                .frame(width: 172, alignment: .leading)
                            Text("自定义候选")
                                .font(.caption.weight(.medium))
                                .foregroundStyle(.secondary)
                                .frame(maxWidth: .infinity, alignment: .leading)
                            Color.clear.frame(width: 52, height: 1)
                        }
                        .padding(.horizontal, 16)
                        .padding(.vertical, 10)
                        .background(Color.primary.opacity(0.025))

                        Divider()

                        if store.emojiEntries.isEmpty {
                            Text("还没有自定义映射，点击右上角“添加映射”创建。")
                                .font(.callout)
                                .foregroundStyle(.secondary)
                                .frame(maxWidth: .infinity)
                                .padding(.vertical, 28)
                        } else {
                            ForEach(Array(store.emojiEntries.enumerated()), id: \.element.id) { idx, entry in
                                if editingId == entry.id {
                                    inlineEditRow(entry)
                                } else {
                                    displayRow(entry)
                                }
                                if idx < store.emojiEntries.count - 1 {
                                    Divider()
                                        .padding(.leading, 16)
                                }
                            }
                        }
                    }
                    .background(SyzygyTheme.cardSurface(syzygyActive: syzygyActive), in: RoundedRectangle(cornerRadius: 12))
                    .overlay(
                        RoundedRectangle(cornerRadius: 12)
                            .stroke(Color.primary.opacity(0.08), lineWidth: 1)
                    )
                    .clipShape(RoundedRectangle(cornerRadius: 12))

                    Text("纯字母按拼音匹配，其他内容按候选词匹配。多个候选以空格分隔。")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .padding(.leading, 2)
                }
                .padding(.horizontal, 24)
                .padding(.vertical, 20)
            }
            .background(
                Color.clear
                    .contentShape(Rectangle())
                    .onTapGesture { handleBackgroundTap() }
            )

            Divider()

            // 底部状态栏
            HStack {
                if let err = store.emojiErrorText {
                    HStack(spacing: 6) {
                        Image(systemName: "exclamationmark.triangle.fill")
                            .font(.caption)
                        Text(err)
                            .font(.caption)
                    }
                    .foregroundStyle(.red)
                } else if editingId != nil {
                    HStack(spacing: 6) {
                        Image(systemName: "pencil.circle")
                            .font(.caption)
                        Text("编辑中，按回车保存")
                            .font(.caption)
                    }
                    .foregroundStyle(.secondary)
                } else {
                    HStack(spacing: 6) {
                        Image(systemName: "checkmark.circle")
                            .font(.caption)
                        Text("所有修改均已保存")
                            .font(.caption)
                    }
                    .foregroundStyle(.secondary)
                }

                Spacer()

                Menu {
                    Button("重新读取") {
                        cancelEdit()
                        store.reloadEmoji()
                    }
                } label: {
                    Image(systemName: "ellipsis")
                        .font(.system(size: 14, weight: .medium))
                        .foregroundStyle(.secondary)
                        .frame(width: 26, height: 26)
                        .contentShape(Rectangle())
                }
                .menuStyle(.borderlessButton)
                .menuIndicator(.hidden)
                .fixedSize()
                .accessibilityLabel("更多操作")
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 12)
            .appToastClearance(50)   // 浮动通知显示在这一栏上方
        }
        .onAppear {
            if editingId == nil && !store.emojiDirty { store.reloadEmoji() }
        }
    }

    private func displayRow(_ entry: SettingsBridge.EmojiEntry) -> some View {
        HStack(spacing: 12) {
            Text(entry.key)
                .font(.body.weight(.medium))
                .frame(width: 172, alignment: .leading)
                .lineLimit(1)

            HStack(spacing: 8) {
                Text("→")
                    .foregroundStyle(.tertiary)
                Text(entry.candidates)
                    .font(.body)
                    .lineLimit(1)
            }
            .frame(maxWidth: .infinity, alignment: .leading)

            HStack(spacing: 8) {
                Button {
                    beginEdit(entry)
                } label: {
                    Image(systemName: "pencil")
                        .font(.system(size: 13))
                        .foregroundStyle(.secondary)
                        .frame(width: 22, height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .help("编辑此项")
                .accessibilityLabel("编辑 \(entry.key)")

                Button {
                    deleteEntry(entry.id)
                } label: {
                    Image(systemName: "trash")
                        .font(.system(size: 13))
                        .foregroundStyle(.secondary)
                        .frame(width: 22, height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .help("删除此项")
                .accessibilityLabel("删除 \(entry.key)")
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 11)
        .contentShape(Rectangle())
        .onTapGesture { beginEdit(entry) }
    }

    private func inlineEditRow(_ entry: SettingsBridge.EmojiEntry) -> some View {
        let canCommit = !editKey.trimmingCharacters(in: .whitespaces).isEmpty &&
                        !editCandidates.trimmingCharacters(in: .whitespaces).isEmpty
        return HStack(spacing: 12) {
            TextField("拼音或词", text: $editKey)
                .textFieldStyle(.roundedBorder)
                .frame(width: 172)
                .onSubmit { if canCommit { commitEdit() } }

            HStack(spacing: 8) {
                Text("→")
                    .foregroundStyle(.tertiary)
                TextField("多个候选以空格分隔", text: $editCandidates)
                    .textFieldStyle(.roundedBorder)
                    .onSubmit { if canCommit { commitEdit() } }
            }
            .frame(maxWidth: .infinity, alignment: .leading)

            HStack(spacing: 6) {
                Button {
                    commitEdit()
                } label: {
                    Image(systemName: "checkmark")
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundStyle(canCommit ? Color.accentColor : Color.secondary.opacity(0.4))
                        .frame(width: 22, height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .disabled(!canCommit)
                .help("保存")
                .accessibilityLabel("保存修改")

                Button {
                    cancelEdit()
                } label: {
                    Image(systemName: "xmark")
                        .font(.system(size: 12, weight: .medium))
                        .foregroundStyle(.secondary)
                        .frame(width: 22, height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .help("取消")
                .accessibilityLabel("取消编辑")
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 8)
        .background(Color.primary.opacity(0.02))
    }

    private func addNewMapping() {
        if editingId != nil {
            commitOrCancelCurrent()
        }
        let entry = SettingsBridge.EmojiEntry(key: "", candidates: "")
        store.emojiEntries.append(entry)
        editingId = entry.id
        isNewDraft = true
        editKey = ""
        editCandidates = ""
    }

    private func beginEdit(_ entry: SettingsBridge.EmojiEntry) {
        if editingId != nil && editingId != entry.id {
            commitOrCancelCurrent()
        }
        editingId = entry.id
        isNewDraft = false
        editKey = entry.key
        editCandidates = entry.candidates
    }

    private func commitEdit() {
        guard let id = editingId,
              let idx = store.emojiEntries.firstIndex(where: { $0.id == id }) else {
            editingId = nil
            isNewDraft = false
            return
        }
        let k = editKey.trimmingCharacters(in: .whitespaces)
        let c = editCandidates.trimmingCharacters(in: .whitespaces)
        guard !k.isEmpty, !c.isEmpty else {
            cancelEdit()
            return
        }
        store.emojiEntries[idx].key = k
        store.emojiEntries[idx].candidates = c
        editingId = nil
        isNewDraft = false
        store.saveEmoji()
        dismissFocus()
    }

    private func cancelEdit() {
        if let id = editingId, isNewDraft {
            store.emojiEntries.removeAll { $0.id == id }
        }
        editingId = nil
        isNewDraft = false
        dismissFocus()
    }

    private func commitOrCancelCurrent() {
        let k = editKey.trimmingCharacters(in: .whitespaces)
        let c = editCandidates.trimmingCharacters(in: .whitespaces)
        if !k.isEmpty && !c.isEmpty {
            commitEdit()
        } else {
            cancelEdit()
        }
    }

    private func handleBackgroundTap() {
        if editingId != nil {
            commitOrCancelCurrent()
        } else {
            dismissFocus()
        }
    }

    private func deleteEntry(_ id: UUID) {
        if editingId == id {
            editingId = nil
            isNewDraft = false
        }
        store.removeEmojiRow(id: id)
        store.saveEmoji()
        dismissFocus()
    }

    @MainActor
    private func dismissFocus() {
        for window in NSApp.windows where window.isKeyWindow {
            if window.firstResponder is NSTextView || window.firstResponder is NSTextField {
                window.makeFirstResponder(nil)
            }
        }
    }
}
