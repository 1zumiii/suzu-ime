using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 画布此刻的样子。Look 是外观连同场景内容的指纹：场景就地改时外观里的编号不变，只比外观看不出来；
/// 排列方向、注释这些使用习惯换主题时会保留，改它们不算改主题。Package 按此刻的内容打包，参数是作者，可在后台调用。
/// </summary>
public sealed record CanvasSnapshot(string Look, AppearanceSettings Settings, Func<string, IReadOnlyDictionary<string, byte[]>> Package);

public sealed partial class AppearanceViewModel
{
    private static readonly AppearanceSettings Neutral = AppearanceFormat.FromFlat(new Dictionary<string, object?>());

    /// <summary>还没读到外观时为 null。</summary>
    public CanvasSnapshot? Snapshot()
    {
        if (!_loaded || SkinsDir is not string dir) return null;
        AppearanceSettings s = ToSettings();
        AppearanceColors colors = DisplayColors;
        Func<PackagedScene?> scene = SceneToPackage();
        return new(LookOf(s, SceneDraft.Text), s, author => AppearanceArchive.BuildPackage(s, colors, dir, author, scene()));
    }

    private static string LookOf(AppearanceSettings s, string scene)
    {
        AppearanceSettings plain = AppearanceFormat.AdoptOtherStyle(s, Neutral) with
        {
            Layout = Neutral.Layout, PageSize = Neutral.PageSize, ShowComment = Neutral.ShowComment,
        };
        var flat = new SortedDictionary<string, object>(AppearanceFormat.ToFlat(plain), StringComparer.Ordinal);
        return Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(JsonSerializer.Serialize(flat) + "\n" + scene)));
    }

    /// <summary>有改动还在等着保存。</summary>
    public bool HasPendingSave => !PendingSave.IsCompleted;

    /// <summary>不等停手，马上把改动保存完。关窗口前调用。</summary>
    public async Task FlushAsync()
    {
        if (HasPendingSave) await SaveNowAsync();
    }
}
