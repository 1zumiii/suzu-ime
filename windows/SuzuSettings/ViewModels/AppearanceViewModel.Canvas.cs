using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;

namespace SuzuSettings.ViewModels;

/// <summary>绘境画布：当前选中的元素，以及撤销和重做。</summary>
public sealed partial class AppearanceViewModel
{
    // ---------------------------------------------------------------- 选中的元素

    /// <summary>元素下拉框的文字，顺序与 <see cref="CanvasElement"/> 相同。</summary>
    public IReadOnlyList<string> ElementNames { get; } = new[]
    {
        "整体", "场景", "候选框", "选中框", "候选文字", "高亮文字", "序号", "注释与标识",
        "输入码", "AI 状态", "翻页箭头", "背景图片", "小挂件", "边缘装饰",
    };

    /// <summary>右侧正在设置的元素。只在界面里切换，不保存。</summary>
    [ObservableProperty]
    private CanvasElement _selectedElement;

    partial void OnSelectedElementChanged(CanvasElement value) => OnPropertyChanged(nameof(SelectedElementIndex));

    public int SelectedElementIndex
    {
        get => (int)SelectedElement;
        set
        {
            if (value >= 0 && value < ElementNames.Count) SelectedElement = (CanvasElement)value;
        }
    }

    // ---------------------------------------------------------------- 撤销和重做

    private const int MaxHistory = 100;

    private readonly List<AppearanceSettings> _undo = new();
    private readonly List<AppearanceSettings> _redo = new();

    /// <summary>最近一次停手时的外观。连续改动（拖一次滑块）只算一步，撤销回到这里。</summary>
    private AppearanceSettings? _settled;
    private bool _editing;

    private bool CanUndo => _undo.Count > 0 && !SkinBusy;
    private bool CanRedo => _redo.Count > 0 && !SkinBusy;

    [RelayCommand(CanExecute = nameof(CanUndo))]
    private void Undo() => StepHistory(_undo, _redo);

    [RelayCommand(CanExecute = nameof(CanRedo))]
    private void Redo() => StepHistory(_redo, _undo);

    private void StepHistory(List<AppearanceSettings> from, List<AppearanceSettings> to)
    {
        SettleEdit();
        if (from.Count == 0) return;
        AppearanceSettings target = from[^1];
        from.RemoveAt(from.Count - 1);
        to.Add(ToSettings());
        ApplySettings(target);
        _settled = ToSettings();
        NotifyHistory();
        QueueSave();
    }

    /// <summary>用户改了外观（在排队保存时调用）：一连串改动的第一下记下改之前的样子。</summary>
    private void NoteEdit()
    {
        if (_editing || _settled is not { } before) return;
        _editing = true;
        _undo.Add(before);
        if (_undo.Count > MaxHistory) _undo.RemoveAt(0);
        _redo.Clear();
        NotifyHistory();
    }

    /// <summary>停手了，这一步到此为止。改来改去又回到原样的不算一步。</summary>
    private void SettleEdit()
    {
        if (!_editing) return;
        _editing = false;
        AppearanceSettings now = ToSettings();
        if (now == _settled) _undo.RemoveAt(_undo.Count - 1);
        _settled = now;
        NotifyHistory();
    }

    /// <summary>
    /// 清空历史：重新读到外观、换图片、导入或恢复外观包之后调用。
    /// 这些操作会删掉旧图片，退回去会引用不存在的文件。
    /// </summary>
    private void ResetHistory()
    {
        _editing = false;
        _undo.Clear();
        _redo.Clear();
        _settled = ToSettings();
        NotifyHistory();
    }

    private void NotifyHistory()
    {
        UndoCommand.NotifyCanExecuteChanged();
        RedoCommand.NotifyCanExecuteChanged();
    }
}
