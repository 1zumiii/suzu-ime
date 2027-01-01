import SwiftUI

/// 在顶部往下拉，拉够距离就刷新在线画廊，一次手势只刷一次。用鼠标拉不出来，另有 ⌘R
struct GalleryRefresh: ViewModifier {
    @ObservedObject var online: OnlineGallery
    let enabled: Bool

    @State private var pull: CGFloat = 0
    @State private var armed = false     // 手指正在拖，且这次还没刷过
    private static let threshold: CGFloat = 20     // 回弹有阻力，手指要拉约 300 点

    func body(content: Content) -> some View {
        content
            .scrollBounceBehavior(.always)
            .onScrollGeometryChange(for: CGFloat.self) { g in
                max(0, (-(g.contentOffset.y + g.contentInsets.top)).rounded())
            } action: { _, now in
                pull = now
                if armed, enabled, now >= Self.threshold {
                    armed = false
                    start()
                }
            }
            // 惯性滚到顶的回弹不算
            .onScrollPhaseChange { _, new in armed = new == .interacting }
            .overlay(alignment: .top) { indicator }
            .background {
                Button("刷新在线画廊", action: start)
                    .keyboardShortcut("r")
                    .disabled(!enabled)
                    .opacity(0)
                    .accessibilityHidden(true)
            }
    }

    private func start() { Task { await online.refresh() } }

    @ViewBuilder
    private var indicator: some View {
        if online.refreshing {
            ProgressView()
                .controlSize(.small)
                .padding(7)
                .background(.regularMaterial, in: Circle())
                .padding(.top, 8)
                .transition(.opacity)
        } else if let error = online.refreshError {
            Text(error)
                .font(.pageCaption)
                .padding(.horizontal, 12)
                .padding(.vertical, 6)
                .background(.regularMaterial, in: Capsule())
                .padding(.top, 8)
        } else if enabled, armed, pull > 3 {
            Image(systemName: "arrow.down")
                .font(.system(size: 14, weight: .semibold))
                .foregroundStyle(.secondary)
                .opacity(min(1, pull / Self.threshold))
                .padding(.top, 4 + pull / 2)
                .allowsHitTesting(false)
        }
    }
}
