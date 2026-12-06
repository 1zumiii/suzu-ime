namespace SuzuSettings.Models;

/// <summary>反馈条的严重程度；视图层负责映射为 WinUI 的 InfoBarSeverity。</summary>
public enum FeedbackSeverity
{
    Informational,
    Success,
    Warning,
    Error,
}
