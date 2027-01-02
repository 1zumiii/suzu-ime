namespace SuzuSettings.Services;

/// <summary>
/// 记录用户看过哪一次新功能介绍（%LOCALAPPDATA%\Suzu\state\setup_guide.txt，内容是编号）。新装的用户走完引导就算看过。
/// 有值得介绍的新功能时改 <see cref="FeatureSpotlight.Current"/> 的内容，再把 <see cref="Revision"/> 加一：老用户升级后第一次打开设置会看到一次。
/// </summary>
public sealed class SetupGuideState
{
    /// <summary>1：联合推理；2：汇流；3：满血版的 Phanes。</summary>
    public const int Revision = 3;

    private readonly string _path;

    public SetupGuideState(string? stateDir = null)
    {
        stateDir ??= Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "state");
        _path = Path.Combine(stateDir, "setup_guide.txt");
    }

    /// <summary>这一次的介绍还没看过。</summary>
    public bool NeedsShow()
    {
        try
        {
            return !File.Exists(_path) || !int.TryParse(File.ReadAllText(_path).Trim(), out int seen) || seen < Revision;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return false;   // 读不了时不打扰用户
        }
    }

    /// <summary>引导或介绍已经打开过一次（不论用户怎么关的）。</summary>
    public void MarkShown()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
            File.WriteAllText(_path, Revision.ToString());
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Models.ErrorLog.Write(nameof(SetupGuideState), ex);
        }
    }
}
