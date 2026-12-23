import Darwin
import Foundation

/// 换上新版之前先建好它的词库索引，免得新版启动后头几个键要等。由安装脚本调用，旧版这时照常打字。
/// 输入法从版本目录（见 CoreRuntime）读词库，索引按那里的路径编号，所以目录还没准备好时也按它将来的位置建。
/// 建不成也照常安装，新版启动时再建。
enum IndexPrebuilder {
    private typealias Prebuild = @convention(c) (UnsafePointer<CChar>, UnsafePointer<CChar>, UnsafePointer<CChar>) -> Int32

    /// 建不成时返回原因
    static func run(bundleURL: URL, userDataDir: URL) -> String? {
        guard let info = CoreRuntime.bundleInfo(at: bundleURL) else { return "no core token in \(bundleURL.path)" }
        let contents = bundleURL.appendingPathComponent("Contents", isDirectory: true)
        let library = contents.appendingPathComponent("Frameworks/libsuzu_input_core.dylib")
        guard let handle = dlopen(library.path, RTLD_NOW | RTLD_LOCAL) else { return dlerror().map { String(cString: $0) } ?? "dlopen failed" }
        guard let symbol = dlsym(handle, "suzu_prebuild_index") else { return "the core cannot prebuild" }
        let prebuild = unsafeBitCast(symbol, to: Prebuild.self)

        let runtime = CoreRuntime(token: info.token, directory: userDataDir.appendingPathComponent("runtime", isDirectory: true)
            .appendingPathComponent(info.token, isDirectory: true))
        // 同一版重装：版本目录会沿用，按里面的文件建
        let ready = FileManager.default.fileExists(atPath: runtime.directory.appendingPathComponent(CoreRuntime.completeMarker).path)
        let source = ready ? runtime.sharedDataURL : contents.appendingPathComponent("SharedSupport", isDirectory: true)
        let status = prebuild(userDataDir.path, source.path, runtime.sharedDataURL.path)
        return status == 0 ? nil : "status \(status)"
    }
}
