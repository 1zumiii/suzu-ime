using System.Collections.Concurrent;
using System.Runtime.InteropServices;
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
        _ when reason.Contains("transmission") => "透光材质暂不支持贴图。请去掉透光属性上的贴图后再导出。",
        _ when reason.Contains("too large") => "贴图过大。请将贴图缩小到 2048 像素以内后再导出。",
        _ when reason.Contains("embedded") => "贴图不在文件中。请在导出时选择将贴图一并打包。",
        _ when reason.Contains("has no textures") => "文件中没有贴图。",
        _ when reason.Contains("TEXCOORD") || reason.Contains("texture coordinate") => "模型缺少贴图坐标。请在建模软件里展开 UV 后再导出。",
        _ when reason.Contains("texture") || reason.Contains("image") => "无法读取模型的贴图。请改用 PNG 或 JPEG 格式后再导出。",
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

    /// <summary>模型文件自带的透光属性，以及有没有贴图；没写的是引擎的默认值。</summary>
    public readonly record struct Glass(bool Transmits, double Amount, double Ior, double Dispersion, double Density, string Tint, bool Textured = false)
    {
        public static readonly Glass None = new(false, 1, 1.5, 0, 0.6, "#FFFFFF");
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct NativeGlass
    {
        public int Transmits;
        public float Amount, Ior, Dispersion, Density;
        public byte R, G, B, Textured;
    }

    [DllImport("SuzuControl.dll", CallingConvention = CallingConvention.Cdecl)]
    private static extern int suzu_win_control_model_glass(byte[] data, int size, out NativeGlass result);

    public static Glass ReadGlass(byte[] bytes)
    {
        if (suzu_win_control_model_glass(bytes, bytes.Length, out NativeGlass g) != 0) return Glass.None;
        return new(g.Transmits != 0, Tidy(g.Amount), Tidy(g.Ior), Tidy(g.Dispersion), Tidy(g.Density), $"#{g.R:X2}{g.G:X2}{g.B:X2}", g.Textured != 0);

        static double Tidy(float v) => Math.Round(v, 4);
    }

    private static readonly ConcurrentDictionary<(string Path, long Size, DateTime Time), Glass> KnownGlass = new();

    /// <summary>场景里用的一个模型。界面刷新时会反复问，读过的记着，文件变了再读。</summary>
    public static Glass GlassOf(string? userDir, string file)
    {
        try
        {
            if (SceneThemes.FindAsset(userDir, file) is not { } path || new FileInfo(path) is not { Length: <= MaxBytes } info) return Glass.None;
            return KnownGlass.GetOrAdd((path, info.Length, info.LastWriteTimeUtc), k => ReadGlass(File.ReadAllBytes(k.Path)));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return Glass.None;
        }
    }

    [GeneratedRegex(@"\Amodel-[0-9a-f]{12}\.glb\z")]
    private static partial Regex Imported();
}
