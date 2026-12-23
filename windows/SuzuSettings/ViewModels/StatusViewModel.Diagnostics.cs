using System.Text;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>导出诊断日志。</summary>
public sealed partial class StatusViewModel
{
    /// <summary>选择诊断包存到哪里；取消时为 null。</summary>
    public Func<string, Task<string?>>? PickDiagnosticsSaveFile { get; init; }

    [RelayCommand]
    private async Task ExportDiagnosticsAsync()
    {
        if (PickDiagnosticsSaveFile == null) return;
        string? path = await PickDiagnosticsSaveFile(DiagnosticsBundle.SuggestedFileName);
        if (path == null) return;
        await BusyAsync(async () =>
        {
            try
            {
                string logs = _status.CurrentStatus?.LogsDir is { Length: > 0 } dir ? dir : DiagnosticsLog.LogDirectory;
                string user = ResolveUserDir(), summary = await DescribeAsync();
                await Task.Run(() => DiagnosticsBundle.Write(path, logs, user, summary));
                Feedback.Show(FeedbackSeverity.Success, "已导出诊断日志", Path.GetFileName(path));
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                Feedback.Show(FeedbackSeverity.Error, "无法导出诊断日志", ex.Message);
            }
        });
    }

    /// <summary>服务没有响应时也要能导出：那正是要反馈的时候。</summary>
    private async Task<string> DescribeAsync()
    {
        var (reply, info) = await _service.GetStatusAsync();
        var text = new StringBuilder();
        text.AppendLine($"导出时间：{DateTimeOffset.Now:yyyy-MM-dd HH:mm:ss zzz}");
        text.AppendLine($"设置程序：{typeof(StatusViewModel).Assembly.GetName().Version}");
        text.AppendLine($"系统：{Environment.OSVersion.VersionString}（{System.Runtime.InteropServices.RuntimeInformation.OSArchitecture}）");
        text.AppendLine($"输入法服务：{(info == null ? $"没有响应（{reply}）" : $"正常，核心{(info.CoreReady ? "已就绪" : "未就绪")}")}");
        if (info != null)
        {
            text.AppendLine($"输入配置：{info.DeployLabel}");
            text.AppendLine($"AI 排序：{info.AiLabel}");
        }
        return text.ToString();
    }
}
