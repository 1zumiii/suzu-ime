import Foundation
import os

extension ThemeLibraryStore {
    /// 新用户第一次打开设置：把内置的默认外观收入方寸画廊并应用（见 DefaultTheme）。
    /// 走画廊下载的同一流程：外观包必须对得上内置公钥签名，否则不装
    func installDefaultThemeIfPending(to settingsStore: SettingsStore) {
        let dir = settingsStore.userDataDir
        guard DefaultTheme.isPending(dir) else { return }
        let log = Logger(subsystem: "izumiii.suzu.settings", category: "default-theme")
        guard let zip = Bundle.main.url(forResource: DefaultTheme.resourceName, withExtension: "zip"),
              let json = Bundle.main.url(forResource: DefaultTheme.resourceName, withExtension: "json") else {
            log.error("default theme resources missing")
            return
        }
        let root = themesRoot
        Task {
            do {
                let theme = try JSONDecoder().decode(GalleryCatalog.Theme.self, from: Data(contentsOf: json))
                let existing = localItem(for: theme, compute: true)
                let item = try await Task.detached(priority: .userInitiated) {
                    try Self.installGalleryPackage(zip, theme: theme, root: root, existing: existing)
                }.value
                invalidateCaches(for: item.id)
                refresh()
                // 装的过程中用户已经改了外观：只收进画廊，不覆盖
                guard !FileManager.default.fileExists(atPath: dir.appendingPathComponent(AppearanceSettings.fileName).path) else { return }
                apply(item, to: settingsStore, toastPrefix: String(localized: "已套用默认主题"))
            } catch {
                log.error("default theme install failed: \(error.localizedDescription, privacy: .public)")
            }
        }
    }
}
