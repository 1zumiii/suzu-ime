using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>万象语法模型的状态与移除（不再提供下载，只管理已经装了的）。</summary>
public sealed partial class ModelDownloadService
{
    public const string GrammarFileName = "wanxiang-lts-zh-hans.gram";

    private static bool IsSha256(string s) => s.Length == 64 && s.All(Uri.IsHexDigit);

    /// <summary>旧版下载或导入万象时中断留下的临时文件（最大约 380 MB）。现在不再下载，留着没有用。</summary>
    internal static void CleanupGrammarLeftovers(string userDir)
    {
        foreach (string suffix in new[] { ".download.tmp", ".import.tmp" })
        {
            try
            {
                File.Delete(Path.Combine(userDir, GrammarFileName + suffix));
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                // 目录不在或文件被占用，下次打开设置再清
            }
        }
    }

    public GrammarStatusInfo GetGrammarStatus(string userDir)
    {
        if (string.IsNullOrWhiteSpace(userDir))
        {
            return new GrammarStatusInfo(false, 0, "");
        }
        string target = Path.Combine(userDir, GrammarFileName);
        try
        {
            if (File.Exists(target))
            {
                var fi = new FileInfo(target);
                if (fi.Length > 0)
                {
                    return new GrammarStatusInfo(true, fi.Length, target);
                }
            }
        }
        catch
        {
            // ignore I/O race
        }
        return new GrammarStatusInfo(false, 0, target);
    }

    /// <summary>
    /// 删除语法模型。引擎把文件映射在内存里，停用并重新部署后才放开，所以占用时稍等再试。
    /// </summary>
    public async Task RemoveGrammarAsync(string userDir)
    {
        string target = Path.Combine(userDir, GrammarFileName);
        for (int attempt = 1; ; attempt++)
        {
            try
            {
                File.Delete(target);
                return;
            }
            catch (Exception ex) when (attempt < 40 && (ex is IOException or UnauthorizedAccessException))
            {
                await Task.Delay(250);
            }
        }
    }
}
