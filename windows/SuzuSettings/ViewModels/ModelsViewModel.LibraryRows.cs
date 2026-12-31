using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>模型库（pleroma/library.json）里的一个模型：单模型列表里的一行，或“模型管理”里的一行。</summary>
public sealed partial class LibraryRowViewModel : ObservableObject
{
    public LibraryRowViewModel(PleromaModel model, ModelsViewModel owner)
    {
        Model = model;
        UseCommand = new AsyncRelayCommand(() => owner.UseLibrarySingleAsync(model.Id));
        DeleteCommand = new AsyncRelayCommand(() => owner.RemoveLibraryModelAsync(model), () => ShowDeleteButton);
        DownloadCommand = new AsyncRelayCommand(() => owner.DownloadLibraryModelAsync(model), () => Model.CanDownload);
        PartialProgress = model.Available ? 0 : owner.LibraryPartialProgress(model);
    }

    /// <summary>上次没下完的进度（0~1）。大于 0 时“下载”显示为“继续下载”。</summary>
    public double PartialProgress { get; }

    public string DownloadButtonText => PartialProgress > 0 ? "继续下载" : "下载";

    public PleromaModel Model { get; }

    public string Title => Model.DisplayTitle;

    public string StateText => Model.Available ? "已下载"
        : PartialProgress > 0 ? $"已下载 {(int)Math.Floor(PartialProgress * 100)}%，可以继续下载" : "未下载";

    /// <summary>名称下面的一行：说明 · 大小 · 状态。</summary>
    public string Detail => string.Join(" · ", new[] { Model.Note, Model.SizeText, StateText }.Where(s => s.Length > 0));

    /// <summary>单模型模式下正在单独使用它。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowUseButton))]
    private bool _isSelected;

    /// <summary>正在单独使用，或是 Syzygy 组合里的一个。“模型管理”里据此显示“正在使用”、不给删。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowDeleteButton))]
    private bool _inUse;

    partial void OnInUseChanged(bool value) => DeleteCommand.NotifyCanExecuteChanged();

    public bool ShowUseButton => !IsSelected;

    public bool ShowDeleteButton => Model.Available && !InUse;

    public bool ShowDownloadButton => !Model.Available;

    /// <summary>还没发布下载地址时，“下载”按钮禁用，悬停说明原因（null 不弹提示）。</summary>
    public string? DownloadTooltip => Model.CanDownload ? null : ModelsViewModel.DownloadUnpublishedText;

    public string DeleteConfirmText => $"删除 {Title}？再次使用时需要重新下载。";

    public IAsyncRelayCommand UseCommand { get; }

    public IAsyncRelayCommand DeleteCommand { get; }

    public IAsyncRelayCommand DownloadCommand { get; }
}

// 模型页的推理模式：原初（一个模型）、交织（两个模型）、汇流（两个模型加精排）。照 Mac 端
// macos/SuzuSettings/Sources/Models/ModelSettingsView.swift 与 PleromaView.swift 的取舍、顺序和文案。
//
// 和 Mac 不同的一处（用户 2026-12-10 定）：切到 Syzygy 不要求先有两个已下载的模型。模式照常切换，
// 下拉框列出模型库里的全部模型，没下载的旁边有下载图标，选中时提示下载。两个都下载好之前是“草稿”：
// 选择只记在设置页里，输入法继续用原来的模型；两个都齐了才写入并启用组合。
/// <summary>组合预设下拉框的一项。缺模型的预设带下载图标，选中后下载再启用（同模型下拉框）。</summary>
public sealed class PresetChoice
{
    public PresetChoice(string name, PleromaPreset? preset, bool needsDownload)
    {
        Name = name;
        Preset = preset;
        NeedsDownload = needsDownload;
    }

    public string Name { get; }

    /// <summary>为空时是“自定义”：当前组合不是任何预设。</summary>
    public PleromaPreset? Preset { get; }

    public bool NeedsDownload { get; }

    public override string ToString() => Name;
}
