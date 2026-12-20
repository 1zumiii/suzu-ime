using System.Text;

namespace SuzuSettings.Services;

/// <summary>
/// 新用户的默认外观：方寸画廊的“奶油画室”，外观包随设置程序内置（assets/default-theme，与 Mac DefaultTheme.swift 相同）。
/// 服务启动核心前，用户目录里既没有外观设置，也没有 Rime 的 installation.yaml，说明从没用过 Suzu，留下标记。
/// 设置程序打开时看到标记（或目录仍是全新的），按画廊下载的流程装上内置外观包并应用。
/// 老用户的目录里早有 installation.yaml，不会被标记，外观不变。
/// </summary>
public static class DefaultTheme
{
    public const string ResourceName = "cream-studio";
    public const string PendingMarker = ".default-theme-pending";
    private const string AppearanceFile = "suzu_appearance.json";

    /// <summary>内置的官方外观包（画廊里的原样）。</summary>
    public static string BundledZip => Path.Combine(AppContext.BaseDirectory, "DefaultTheme", ResourceName + ".zip");

    /// <summary>内置的画廊索引项（catalog.json 里这一项原样，带签名和外观包指纹）。</summary>
    public static string BundledEntry => Path.Combine(AppContext.BaseDirectory, "DefaultTheme", ResourceName + ".json");

    /// <summary>从没用过 Suzu：没有外观设置，Rime 也没在这里部署过。</summary>
    public static bool IsNewUser(string userDir) =>
        !File.Exists(Path.Combine(userDir, AppearanceFile)) && !File.Exists(Path.Combine(userDir, "installation.yaml"));

    /// <summary>
    /// 要装默认外观时返回 true。已经有外观设置时清掉标记，不再处理；装或应用失败时标记还在，下次打开设置再试。
    /// </summary>
    public static bool IsPending(string userDir)
    {
        string marker = Path.Combine(userDir, PendingMarker);
        if (File.Exists(Path.Combine(userDir, AppearanceFile)))
        {
            try
            {
                File.Delete(marker);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
            }
            return false;
        }
        return File.Exists(marker) || IsNewUser(userDir);
    }

    /// <summary>读内置的画廊索引项：按画廊索引的格式解析，与在线下载时用的是同一份条目。</summary>
    public static GalleryCatalogTheme ReadEntry(string path)
    {
        string entry = File.ReadAllText(path, Encoding.UTF8);
        byte[] catalog = Encoding.UTF8.GetBytes("{\"schemaVersion\":1,\"themes\":[" + entry + "]}");
        return OnlineGallery.ParseCatalog(catalog).FirstOrDefault()
            ?? throw new OnlineGalleryException("内置默认外观的索引项无效");
    }
}
