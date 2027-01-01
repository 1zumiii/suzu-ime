import SwiftUI

/// “模型与推理”页的语音输入：开关、快捷键与下载
struct VoiceModelCard: View {
    @ObservedObject var store: VoiceStore

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 3) {
                    Text("千言万语").font(.body.weight(.medium))
                    Text(detail)
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 12)
                Toggle("千言万语", isOn: Binding(get: { store.enabled }, set: { store.setEnabled($0) }))
                    .toggleStyle(.switch)
                    .controlSize(.mini)
                    .labelsHidden()
            }
            if store.enabled {
                progress
                Divider()
                VoiceKeyRow(store: store)
            }
        }
        .padding(.vertical, 4)
        .onAppear { store.refresh() }
    }

    private var detail: String {
        if store.enabled || store.state == .ready { return String(localized: "按住快捷键即可进行语音输入，所有语音均在本地识别。") }
        return String(localized: "按住快捷键即可进行语音输入，所有语音均在本地识别。首次使用需下载 \(store.downloadSize) 的模型。")
    }

    @ViewBuilder
    private var progress: some View {
        switch store.state {
        case .ready:
            EmptyView()
        case .missing:
            Button("下载（\(store.downloadSize)）") { store.download() }.controlSize(.small)
        case .downloading(let done):
            HStack(spacing: 10) {
                ProgressView(value: done).accessibilityLabel("正在下载语音模型")
                Text(done.formatted(.percent.precision(.fractionLength(0))))
                    .font(.callout).monospacedDigit().foregroundStyle(.secondary)
            }
        case .failed(let reason):
            HStack(spacing: 10) {
                Label("语音模型没下载成：\(reason)", systemImage: "exclamationmark.triangle")
                    .font(.callout).foregroundStyle(.secondary)
                Spacer(minLength: 12)
                Button("重试") { store.download() }.controlSize(.small)
            }
        }
    }
}

/// 模型管理里的语音模型
struct VoiceManagerRow: View {
    @ObservedObject var store: VoiceStore
    @State private var confirmsRemoval = false

    var body: some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 3) {
                Text("千言万语").font(.body.weight(.medium))
                Text("语音识别与断句").font(.callout).foregroundStyle(.secondary)
            }
            Spacer(minLength: 12)
            if store.enabled {
                Button("正在使用") {}.disabled(true)
            } else {
                Button("删除") { confirmsRemoval = true }
            }
        }
        .padding(.vertical, 4)
        .confirmationDialog("删除语音模型？", isPresented: $confirmsRemoval, titleVisibility: .visible) {
            Button("删除", role: .destructive) { store.removeFiles() }
        } message: {
            Text("再次使用时需要重新下载。")
        }
    }
}
