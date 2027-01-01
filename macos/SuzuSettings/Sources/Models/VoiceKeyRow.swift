import AppKit
import SwiftUI

/// 千言万语的快捷键，和开关放在同一张卡片里
struct VoiceKeyRow: View {
    @ObservedObject var store: VoiceStore
    @StateObject private var recorder = VoiceKeyRecorder()

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack(spacing: 6) {
                Text("快捷键").font(.pageCallout)
                Spacer(minLength: 12)
                if store.key != .standard {
                    Button {
                        recorder.stop()
                        store.setKey(.standard)
                    } label: {
                        Image(systemName: "arrow.uturn.backward").font(.pageCaption)
                    }
                    .buttonStyle(.borderless)
                    .foregroundStyle(.secondary)
                    .help(String(localized: "恢复默认"))
                }
                Button {
                    recorder.toggle { store.setKey($0) }
                } label: {
                    Text(recorder.isRecording ? String(localized: "按下快捷键…") : store.key.label)
                        .font(.system(size: 13, design: .monospaced))
                        .frame(minWidth: 88)
                }
                .controlSize(.small)
                .help(recorder.isRecording ? String(localized: "按 Esc 取消") : String(localized: "点击修改快捷键"))
            }
            if let hint = recorder.hint ?? (recorder.isRecording ? String(localized: "可以用单独的修饰键、F 键，或带 ⌃、⌥ 的组合键。") : nil) {
                Text(hint).font(.pageCaption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
        }
        .onDisappear { recorder.stop() }
    }
}

/// 录制语音输入的按键：单独的修饰键分左右，也可以是 F 键或带 ⌃、⌥ 的组合键
@MainActor
private final class VoiceKeyRecorder: ObservableObject {
    @Published private(set) var isRecording = false
    @Published private(set) var hint: String?
    nonisolated(unsafe) private var monitor: Any?
    private var lone = LoneModifier()

    func toggle(_ done: @escaping (VoiceKey) -> Void) {
        if isRecording { return stop() }
        hint = nil
        lone = LoneModifier()
        isRecording = true
        monitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .flagsChanged]) { [weak self] event in
            guard let self else { return event }
            let flags = event.modifierFlags.intersection(VoiceKey.modifierMask)
            if event.type == .flagsChanged {
                if let key = VoiceKey.modifierKeys.first(where: { $0.code == event.keyCode }) {
                    if self.lone.changed(code: key.code, flag: key.flag, flags: flags, now: event.timestamp) != nil {
                        self.stop()
                        done(VoiceKey(code: key.code, label: key.label))
                    }
                } else {
                    self.lone.used()
                }
                return event
            }
            self.lone.used()
            if event.keyCode == 53, flags.isEmpty {
                self.stop()
                return nil
            }
            // 单独的字母要用来打字，⌘ 组合归应用
            let usable = RimeShortcutFormatter.isFunctionKey(event.keyCode) || !flags.isDisjoint(with: [.control, .option])
            guard usable, !flags.contains(.command), let name = RimeShortcutFormatter.rimeString(from: event) else {
                self.hint = String(localized: "请按单独的修饰键、F 键，或带 ⌃、⌥ 的组合键。")
                return nil
            }
            self.stop()
            done(VoiceKey(code: event.keyCode, modifiers: flags.rawValue, label: RimeShortcutFormatter.displayString(for: name)))
            return nil
        }
    }

    func stop() {
        if let monitor { NSEvent.removeMonitor(monitor) }
        monitor = nil
        isRecording = false
        hint = nil
    }

    deinit { if let monitor { NSEvent.removeMonitor(monitor) } }
}
