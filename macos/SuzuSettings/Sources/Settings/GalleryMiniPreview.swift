import AppKit
import SwiftUI

/// 卡片内的候选框缩略图，与候选窗用同一套绘制
struct GalleryMiniPreview: View {
    /// 预览区高度，本地与在线卡片共用
    static let height: CGFloat = 112

    let settings: AppearanceSettings
    let media: GalleryPreviewMedia
    /// 外观所在的文件夹，自带的场景从这里读
    let folder: URL
    /// 鼠标停在卡片上：放开动画，并轮流换选
    var playing = false

    var body: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 9)
                .fill(SyzygyTheme.previewWell)
            if let scene = media.scene {
                Image(decorative: scene, scale: 2)
                    .resizable()
                    .scaledToFit()
                    .frame(maxWidth: CGFloat(scene.width) / 2, maxHeight: CGFloat(scene.height) / 2)
                    .padding(8)
            } else {
                CandidateThumbnail(settings: settings, background: media.background, widget: media.widget, frame: media.frame,
                                   userDataDir: folder, playing: playing)
            }
        }
        .accessibilityHidden(true)
    }
}

/// 预览还没备好时的骨架：与预览同尺寸的深色底，上面一条候选框形状的占位，缓慢明暗呼吸
struct GallerySkeleton: View {
    @Environment(\.colorScheme) private var colorScheme
    @State private var dim = false

    var body: some View {
        let isDark = colorScheme == .dark
        ZStack {
            RoundedRectangle(cornerRadius: 9)
                .fill(SyzygyTheme.previewWell)
            RoundedRectangle(cornerRadius: 7)
                .fill((isDark ? Color.white : Color.black).opacity(dim ? 0.05 : 0.10))
                .frame(width: 150, height: 30)
                .offset(y: 12)
        }
        .onAppear {
            withAnimation(.easeInOut(duration: 0.9).repeatForever(autoreverses: true)) { dim = true }
        }
        .accessibilityLabel("正在加载预览")
    }
}
