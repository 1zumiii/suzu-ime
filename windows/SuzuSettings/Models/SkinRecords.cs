namespace SuzuSettings.Models;

/// <summary>
/// skin.import 的请求。Path 是用户选的图片（绝对路径），Source 是 skins 里已有的原图（重新处理时用），两者只给一个。
/// Role 取 background、widget、frame、piece。
/// </summary>
public sealed record SkinImportRequest(string Role, string? Path, string? Source, bool RemoveBackground, bool RestorePixels);

/// <summary>九宫格切线（像素）。</summary>
public sealed record SkinSlices(int Top, int Right, int Bottom, int Left);

/// <summary>skin.import 的结果：处理后的图片和原图都已写进 skins，外观文件还没改。</summary>
public sealed record SkinImportResult(
    bool Ok,
    string? Error,
    string Image = "",
    string Source = "",
    bool Pixelated = false,
    int Width = 0,
    int Height = 0,
    int Frames = 0,
    SkinSlices? Slices = null)
{
    public static SkinImportResult Fail(string error) => new(false, error);
}
