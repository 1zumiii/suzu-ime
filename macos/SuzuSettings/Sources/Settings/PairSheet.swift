import SwiftUI

/// 核对配对码的弹窗：六位数字、两台设备的角色和配置的流向、取消与确认
struct PairSheet: View {
    let code: String
    let peerName: String
    let peerIcon: String
    /// 本机是主机：配置从本机流向对方
    let host: Bool
    let answer: (Bool) -> Void

    var body: some View {
        VStack(spacing: 0) {
            Text("确认配对码").font(.pageTitle2.weight(.semibold))
            Text("两台设备上的数字一致时，再点确认")
                .font(.pageCallout)
                .foregroundStyle(.secondary)
                .padding(.top, 6)
            digits.padding(.top, 22)
            devices.padding(.top, 22)
            HStack(spacing: 10) {
                Button { answer(false) } label: { Text("取消").frame(maxWidth: .infinity) }
                    .keyboardShortcut(.cancelAction)
                Button { answer(true) } label: { Text("确认配对").frame(maxWidth: .infinity) }
                    .buttonStyle(.borderedProminent)
                    .keyboardShortcut(.defaultAction)
            }
            .controlSize(.large)
            .padding(.top, 22)
        }
        .padding(24)
        .frame(width: 400)
    }

    private var digits: some View {
        HStack(spacing: 6) {
            ForEach(Array(code.enumerated()), id: \.offset) { i, c in
                Text(String(c))
                    .font(.system(size: 30, weight: .semibold, design: .rounded).monospacedDigit())
                    .frame(width: 46, height: 56)
                    .background(.quaternary.opacity(0.6), in: RoundedRectangle(cornerRadius: 10, style: .continuous))
                    .padding(.leading, i == code.count / 2 ? 12 : 0)   // 中间断开，方便念
            }
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(Text(verbatim: code.map(String.init).joined(separator: " ")))
    }

    private var devices: some View {
        VStack(spacing: 10) {
            HStack(alignment: .top, spacing: 8) {
                device(String(localized: "本机"), icon: "laptopcomputer", host: host)
                Image(systemName: host ? "arrow.right" : "arrow.left")
                    .font(.system(size: 16, weight: .semibold))
                    .foregroundStyle(.tint)
                    .frame(height: 30)
                device(peerName, icon: peerIcon, host: !host)
            }
            Text(host ? "同步配置时，本机的会覆盖对方的" : "同步配置时，对方的会覆盖本机的")
                .font(.pageCaption)
                .foregroundStyle(.secondary)
        }
        .padding(.vertical, 14)
        .padding(.horizontal, 12)
        .frame(maxWidth: .infinity)
        .background(.quaternary.opacity(0.35), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
    }

    private func device(_ name: String, icon: String, host: Bool) -> some View {
        VStack(spacing: 4) {
            Image(systemName: icon)
                .font(.system(size: 22))
                .foregroundStyle(host ? AnyShapeStyle(.tint) : AnyShapeStyle(.secondary))
                .frame(height: 30)
            Text(name)
                .font(.pageCallout.weight(.medium))
                .lineLimit(1)
                .truncationMode(.middle)
            Text(host ? "主机" : "连接方").font(.pageCaption).foregroundStyle(.secondary)
        }
        .frame(maxWidth: .infinity)
    }
}
