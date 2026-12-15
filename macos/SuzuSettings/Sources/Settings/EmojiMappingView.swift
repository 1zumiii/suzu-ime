import AppKit
import SwiftUI

// MARK: - 候选映射（emoji_custom.txt）

struct EmojiMappingView: View {
    @ObservedObject var store: SettingsStore
    @State private var tab: Int = 0

    var body: some View {
        VStack(spacing: 0) {
            Picker("模式", selection: $tab) {
                Text("固定映射").tag(0)
                Text("造词工坊").tag(1)
            }
            .labelsHidden()
            .pickerStyle(.segmented)
            .padding(.horizontal, 18)
            .padding(.top, 12)
            .padding(.bottom, 6)

            if tab == 1 {
                FormulaWorkshopView(store: store)
            } else {
                fixedMappingBody
            }
        }
    }

    private var fixedMappingBody: some View {
        VStack(spacing: 0) {
            Form {
                if let err = store.emojiErrorText {
                    Section {
                        Text(err).foregroundStyle(.red)
                    }
                } else if let ok = store.emojiStatusText {
                    Section {
                        Text(ok).foregroundStyle(.green)
                    }
                }

                Section {
                    if store.emojiEntries.isEmpty {
                        Text("还没有自定义映射，点左下角“添加一行”开始。")
                            .foregroundStyle(.secondary)
                    } else {
                        HStack(spacing: 12) {
                            Text("拼音或词")
                                .font(.caption.weight(.medium))
                                .foregroundStyle(.secondary)
                                .frame(width: 180, alignment: .leading)
                            Text("候选（多个用空格隔开）")
                                .font(.caption.weight(.medium))
                                .foregroundStyle(.secondary)
                                .frame(maxWidth: .infinity, alignment: .leading)
                            Color.clear.frame(width: 24, height: 1)
                        }
                        ForEach($store.emojiEntries) { $entry in
                            HStack(spacing: 12) {
                                TextField("拼音或词", text: $entry.key, prompt: Text(""))
                                    .labelsHidden()
                                    .textFieldStyle(.roundedBorder)
                                    .frame(width: 180)
                                    .onChange(of: entry.key) { store.emojiDirty = true }
                                TextField("候选", text: $entry.candidates, prompt: Text(""))
                                    .labelsHidden()
                                    .textFieldStyle(.roundedBorder)
                                    .frame(maxWidth: .infinity)
                                    .onChange(of: entry.candidates) { store.emojiDirty = true }
                                Button {
                                    store.removeEmojiRow(id: entry.id)
                                } label: {
                                    Image(systemName: "trash")
                                        .foregroundStyle(.secondary)
                                }
                                .buttonStyle(.borderless)
                                .frame(width: 24)
                                .help("删除此行")
                                .accessibilityLabel("删除此行")
                            }
                        }
                    }
                } header: {
                    Text("候选映射")
                } footer: {
                    Text("键全为字母时按拼音匹配，否则按候选词匹配；保存后几秒内生效，无需重新部署。")
                }
            }
            .formStyle(.grouped)

            Divider()
            HStack {
                Button("添加一行") { store.addEmojiRow() }
                Button("重新读取") { store.reloadEmoji() }
                Spacer()
                Button("保存") { store.saveEmoji() }
                    .buttonStyle(.borderedProminent)
                    .disabled(!store.emojiDirty)
            }
            .padding(.horizontal, 18)
            .padding(.vertical, 12)
        }
    }
}
