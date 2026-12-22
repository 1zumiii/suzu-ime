using System.Security.Cryptography;
using System.Text.RegularExpressions;

namespace SuzuSettings.Services;

/// <summary>
/// 用户导入的 .glb 模型：复制到用户目录 scenes\ 下，文件名取内容的指纹，同一个模型只存一份。
/// 只管理自己起的名字，用户手动放进去的文件不动。
/// </summary>
public static partial class SceneModels
{
    public const long MaxBytes = 8L * 1024 * 1024;   // 与引擎 glb_loader.cpp 相同

    /// <summary>引擎检查模型时给出的原因，换成用户能照着改的说法。</summary>
    public static string Explain(string reason) => reason switch
    {
        _ when reason.Contains("texture") => "模型带有贴图，暂不支持。请在建模软件里改用纯色材质后再导出。",
        _ when reason.Contains("overlapping") => "模型里叠在一起的面太多，画起来会卡。请删掉内部和重复的面后再导出。",
        _ when reason.Contains("too many") || reason.Contains("out of bounds") => "模型太精细，最多支持 2 万个顶点和 2 万个三角面。请减面后再导出。",
        _ when reason.Contains("skinning") => "模型带有骨骼，暂不支持。请应用骨架修改器后再导出。",
        _ when reason.Contains("extension") => "模型用了压缩等扩展，暂不支持。请在导出时关闭压缩。",
        _ when reason.Contains("no triangles") || reason.Contains("no scene") || reason.Contains("degenerate") => "文件里没有可以显示的模型。",
        _ => "这个文件不是有效的 .glb 模型。",
    };

    /// <summary>存进场景目录，返回文件名。已有相同内容时直接用。</summary>
    public static string Save(string dir, byte[] bytes)
    {
        string name = $"model-{Convert.ToHexString(SHA256.HashData(bytes))[..12].ToLowerInvariant()}.glb";
        string path = Path.Combine(dir, name);
        if (File.Exists(path) && new FileInfo(path).Length == bytes.Length) return name;
        Directory.CreateDirectory(dir);
        File.WriteAllBytes(path + ".tmp", bytes);
        File.Move(path + ".tmp", path, overwrite: true);
        return name;
    }

    /// <summary>删掉没有任何场景引用的已导入模型。有场景文件读不出来时什么也不删。</summary>
    public static void Prune(string dir, IEnumerable<string> unsavedScenes)
    {
        try
        {
            if (!Directory.Exists(dir)) return;
            List<string> models = Directory.EnumerateFiles(dir, "model-*.glb").Where(f => Imported().IsMatch(Path.GetFileName(f))).ToList();
            if (models.Count == 0) return;
            List<string> scenes = Directory.EnumerateFiles(dir, "*.json").Select(File.ReadAllText).Concat(unsavedScenes).ToList();
            foreach (string file in models)
            {
                if (!scenes.Any(s => s.Contains(Path.GetFileName(file), StringComparison.OrdinalIgnoreCase))) File.Delete(file);
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
        }
    }

    [GeneratedRegex(@"\Amodel-[0-9a-f]{12}\.glb\z")]
    private static partial Regex Imported();
}
