import Foundation

/// 沙盒应用各有一份输入源缓存（用户缓存目录下 <应用 ID>/com.apple.IntlDataCache.le*）。系统新装输入法后不会刷新它，
/// 重开应用也不会，微信等应用因此查不到 Suzu：菜单栏切换没有反应，用快捷键切换时系统浮窗会让应用闪退（suzu-ime#13）。
/// 装在用户目录还是 /Library/Input Methods 都一样。删掉后由系统重建。正在运行的应用要等下一次注册输入源才会重读，所以先清理再注册。
enum SandboxInputSourceCache {
    /// 输入源列表在 .kbdx 里，另一个是配套的头
    private static let list = "com.apple.IntlDataCache.le.kbdx"
    private static let header = "com.apple.IntlDataCache.le"

    /// 当前用户的缓存目录（/var/folders/…/C）
    static var root: URL? {
        var buffer = [CChar](repeating: 0, count: Int(PATH_MAX))
        let length = confstr(_CS_DARWIN_USER_CACHE_DIR, &buffer, buffer.count)
        guard length > 1, length <= buffer.count else { return nil }
        return URL(fileURLWithFileSystemRepresentation: buffer, isDirectory: true, relativeTo: nil)
    }

    /// 删掉没有记录 appPath 的缓存，返回这些应用的 ID 和没删成的个数。已经记录的不动，升级时通常什么都不做。
    static func removeStale(in root: URL, appPath: String, home: String = NSHomeDirectory()) -> (removed: [String], failed: Int) {
        let fm = FileManager.default
        let path = Data(appPath.utf8) + [0]   // 缓存里的路径以 0 结尾
        // 用户目录的路径以系统目录的路径结尾：前面紧挨着家目录时，匹配到的是用户目录那份。
        // 不能只看前一个字节是不是可见字符，路径前的填充字节没有清零。
        let homePath = Data(home.utf8)
        func lists(_ data: Data) -> Bool {
            var from = data.startIndex
            while let hit = data.range(of: path, in: from..<data.endIndex) {
                if !data[..<hit.lowerBound].suffix(homePath.count).elementsEqual(homePath) { return true }
                from = hit.upperBound
            }
            return false
        }
        var removed: [String] = [], failed = 0
        let entries = (try? fm.contentsOfDirectory(at: root, includingPropertiesForKeys: [.isDirectoryKey])) ?? []
        for entry in entries where (try? entry.resourceValues(forKeys: [.isDirectoryKey]))?.isDirectory == true {
            let file = entry.appendingPathComponent(list)
            guard fm.fileExists(atPath: file.path) else { continue }
            do {
                if try lists(Data(contentsOf: file)) { continue }
                try fm.removeItem(at: file)
                try? fm.removeItem(at: entry.appendingPathComponent(header))
                removed.append(entry.lastPathComponent)
            } catch {
                failed += 1
            }
        }
        return (removed.sorted(), failed)
    }
}
