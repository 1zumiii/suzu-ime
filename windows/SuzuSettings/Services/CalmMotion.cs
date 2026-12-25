namespace SuzuSettings.Services;

/// <summary>
/// “根据系统状态减少动画”：系统关了动画效果或正在节电时，候选窗只显示静止画面。默认不跟随。
/// 开关是用户目录里有没有这个文件，与 Mac 相同；不属于外观，换主题时不变。候选窗那边见 candidate_renderer_appearance.cpp。
/// </summary>
public static class CalmMotion
{
    private const string Marker = "motion_follow_system.enabled";

    public static bool FollowsSystem(string? userDir) => userDir != null && File.Exists(Path.Combine(userDir, Marker));

    public static void SetFollowsSystem(string userDir, bool on)
    {
        string path = Path.Combine(userDir, Marker);
        if (!on) File.Delete(path);
        else if (!File.Exists(path)) File.WriteAllBytes(path, Array.Empty<byte>());
    }
}
