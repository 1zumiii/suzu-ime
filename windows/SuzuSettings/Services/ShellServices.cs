using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>向窗口壳层的反馈条投递消息。</summary>
public interface IFeedbackService
{
    void Show(FeedbackSeverity severity, string title, string message);

    /// <summary>带一个按钮的提示，如“撤销”。</summary>
    void Show(FeedbackSeverity severity, string title, string message, string actionText, Func<Task> action) =>
        Show(severity, title, message);
}

/// <summary>窗口忙碌状态。每次 <see cref="Begin"/> 计一次引用，释放返回值时减一，计数归零才算空闲。</summary>
public interface IBusyService
{
    IDisposable Begin();
}

/// <summary>最近一次从 SuzuServer 取得的状态快照。</summary>
public interface IStatusSource
{
    ServerStatusInfo? CurrentStatus { get; }
    Task RefreshStatusAsync();
}

/// <summary>需要窗口句柄的系统选择器，由壳层提供。取消选择时返回 null。</summary>
public interface IPickerService
{
    Task<string?> PickModelFileAsync();
    Task<string?> PickGrammarFileAsync();
    Task<string?> PickFolderAsync();
    /// <summary>选择要导入的词库文件（Rime .dict.yaml、搜狗 .scel、文本 .txt）。</summary>
    Task<string?> PickDictFileAsync();
}

/// <summary>在线模型与万象语法模型的下载/本地导入服务。</summary>
public interface IModelDownloadService
{
    /// <summary>
    /// 下载模型与词表到暂存目录。取消或失败时已下的部分保留几天，再调用从断点接着下。
    /// </summary>
    Task<(string ModelPath, string VocabPath)> DownloadAiModelAsync(
        ModelCatalogItem item,
        IProgress<double>? progress,
        CancellationToken cancellationToken);

    /// <summary>上次没下完的进度（0~1），没有时为 0。</summary>
    double PartialProgress(ModelCatalogItem item) => 0;

    /// <summary>丢掉一个模型的暂存（装好了，或校验失败要从头下）。</summary>
    void DiscardPartial(ModelCatalogItem item) { }

    GrammarStatusInfo GetGrammarStatus(string userDir);

    Task<GrammarStatusInfo> DownloadGrammarAsync(
        string userDir,
        IProgress<double>? progress,
        CancellationToken cancellationToken);

    Task<GrammarStatusInfo> ImportGrammarFileAsync(
        string sourcePath,
        string userDir,
        CancellationToken cancellationToken);
}

/// <summary>在资源管理器中打开目录；目录不存在时返回 false。</summary>
public interface IFolderLauncher
{
    bool TryOpenFolder(string? path);
}
