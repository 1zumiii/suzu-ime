import Foundation

/// 盯着“我的主题”文件夹。AI 从外面存进来的主题不用等用户切页面就会出现，画廊和绘境的资源库共用一份列表
@MainActor final class ThemeFolderWatch {
    private let source: DispatchSourceFileSystemObject
    private var pending: DispatchWorkItem?

    /// 文件夹不存在时先建好。读不了时返回空，列表照旧在打开画廊时刷新
    init?(_ folder: URL, changed: @escaping @MainActor () -> Void) {
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let fd = open(folder.path, O_EVTONLY)
        guard fd >= 0 else { return nil }
        source = DispatchSource.makeFileSystemObjectSource(fileDescriptor: fd, eventMask: .write, queue: .main)
        source.setCancelHandler { close(fd) }
        source.setEventHandler { [weak self] in
            MainActor.assumeIsolated {
                // 换掉一张卡片会连着来几次，等停下再读
                self?.pending?.cancel()
                let work = DispatchWorkItem { MainActor.assumeIsolated { changed() } }
                self?.pending = work
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.2, execute: work)
            }
        }
        source.activate()
    }

    deinit { source.cancel() }
}

extension ThemeLibraryStore {
    func watchFolder() {
        folderWatch = ThemeFolderWatch(themesRoot) { [weak self] in
            guard let self else { return }
            // 正在导入或下载时，结束后它自己会刷新
            if !busy { refresh() }
        }
    }
}
