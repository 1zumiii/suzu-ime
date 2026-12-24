import Foundation

/// 升级时安装脚本给运行中的进程留的旧应用包（见 scripts/keep_running.sh），每个进程一份，按进程号命名。
/// 进程退出后就没用了，由下一个进程启动时删掉。
enum RunningBundle {
    static func cleanup(in support: URL, executable: String? = currentExecutable) {
        let fm = FileManager.default
        let root = support.appendingPathComponent(".running", isDirectory: true)
        guard let names = try? fm.contentsOfDirectory(atPath: root.path) else { return }
        for name in names {
            let kept = root.appendingPathComponent(name, isDirectory: true)
            if let executable, executable.hasPrefix(kept.path + "/") { continue }   // 本进程还在用
            try? fm.removeItem(at: kept)
        }
    }

    /// 本进程的程序文件现在的位置，应用包换新后会指向留下的那一份
    private static var currentExecutable: String? {
        var buffer = [CChar](repeating: 0, count: 4 * Int(MAXPATHLEN))
        return proc_pidpath(getpid(), &buffer, UInt32(buffer.count)) > 0 ? String(cString: buffer) : nil
    }
}
