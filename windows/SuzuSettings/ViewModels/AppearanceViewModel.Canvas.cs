using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>绘境画布：当前选中的元素，以及撤销和重做。</summary>
public sealed partial class AppearanceViewModel
{
    // ---------------------------------------------------------------- 选中的元素

    /// <summary>元素下拉框的文字，与 <see cref="Structure"/> 一一对应。</summary>
    public IReadOnlyList<string> ElementNames => _elementNames ??= Structure.Select(i => i.Element switch
    {
        CanvasElement.PagerPlate => "翻页底板",   // 下拉框里没有分组，和候选词的底板分开
        CanvasElement.Pager => "翻页箭头",
        _ => i.Name,
    }).ToList();
    private IReadOnlyList<string>? _elementNames;

    /// <summary>右侧正在设置的元素。只在界面里切换，不保存。</summary>
    [ObservableProperty]
    private CanvasElement _selectedElement;

    partial void OnSelectedElementChanged(CanvasElement oldValue, CanvasElement newValue)
    {
        switch (newValue)
        {
            case CanvasElement.Highlight or CanvasElement.HighlightText: ItemActive = true; break;
            case CanvasElement.Card or CanvasElement.Text: ItemActive = false; break;
            case CanvasElement.Frame: Border = BorderKind.Image; break;
            case CanvasElement.Base:   // 先看正在用的
                Border = BorderInUse == BorderKind.Solid || (oldValue == CanvasElement.Frame && HasBoard(SceneDocument.Base)) ? BorderKind.Solid
                    : BorderInUse == BorderKind.None ? BorderKind.None : BorderKind.Line;
                break;
        }
        NotifySelection();
        NotifyScenePart();
    }

    /// <summary>选中的元素；场景里的部件还要说明是哪一个。</summary>
    public CanvasTarget Selected => SelectedElement == CanvasElement.ScenePart ? new(SelectedElement, SelectedPart) : new(SelectedElement);

    public void Select(CanvasTarget target)
    {
        PickParts(Array.Empty<ScenePartId>());
        if (target == Selected) return;
        NoteLight(null);
        bool samePage = target.Element == SelectedElement;
        if (target.Element == CanvasElement.ScenePart)
        {
            SelectedPart = target.Part;
            PartLinked = true;
        }
        SelectedElement = target.Element;
        if (!samePage) return;
        NotifySelection();
        NotifyScenePart();
    }

    /// <summary>画布左下角的一行：场景里有几个部件，选中了什么。</summary>
    public (string Mode, string Detail) StageStatus
    {
        get
        {
            int parts = SceneRows.Count(i => !i.IsDivider);
            string chosen = SelectedParts.Count > 1 ? $"已选中 {SelectedParts.Count} 个图层" : SelectedLayer is { } layer ? "已选中：" + layer.Name : "未选中";
            return (SceneActive ? "场景模式" : "普通模式", (parts > 0 ? $" · {parts} 个部件" : "") + " · " + chosen);
        }
    }

    /// <summary>选中的是 <see cref="Structure"/> 的第几行，没有选中时为 -1。</summary>
    public int SelectedElementIndex
    {
        get
        {
            CanvasTarget now = Selected;
            for (int i = 0; i < Structure.Count; i++)
            {
                if (Structure[i].Target == now) return i;
            }
            return SelectedElement == CanvasElement.Nothing ? -1 : 0;
        }
        set
        {
            // 列表换内容时会短暂给 -1
            if (value >= 0 && value < Structure.Count) Select(Structure[value].Target);
        }
    }

    // ---------------------------------------------------------------- 撤销和重做

    private const int MaxHistory = 100;

    /// <summary>
    /// 某一时刻的外观，连同自己改出来的场景的内容；用的是没改过的只读场景时 Scene 为空。
    /// Drafted：当时这个场景（或它的来源）有没有草稿。
    /// </summary>
    private sealed record LookState(AppearanceSettings Settings, string Scene, bool Drafted)
    {
        public string SceneId => Settings.Extras.Text("scene_theme");
    }

    private LookState CurrentLook() => new(ToSettings(), SceneDraft.Text, DraftExists(DraftIdFor(T("scene_theme"))));

    private readonly List<LookState> _undo = new();
    private readonly List<LookState> _redo = new();

    /// <summary>最近一次停手时的外观。连续改动（拖一次滑块）只算一步，撤销回到这里。</summary>
    private LookState? _settled;
    private bool _editing;

    private bool CanUndo => (_undo.Count > 0 || CanUndoTheme) && !SkinBusy;
    private bool CanRedo => _redo.Count > 0 && !SkinBusy;

    [RelayCommand(CanExecute = nameof(CanUndo))]
    private async Task UndoAsync()
    {
        SettleEdit();
        if (_undo.Count == 0 && CanUndoTheme) await RestorePreviousAsync();
        else StepHistory(_undo, _redo);
    }

    [RelayCommand(CanExecute = nameof(CanRedo))]
    private void Redo() => StepHistory(_redo, _undo);

    private void StepHistory(List<LookState> from, List<LookState> to)
    {
        SettleEdit();
        if (from.Count == 0) return;
        LookState target = from[^1], now = CurrentLook();
        from.RemoveAt(from.Count - 1);
        to.Add(now);
        // 退到新建、另存之前：那份场景没人用了，保存时删掉；重做时再写回来
        if (_createdScenes.Contains(now.SceneId) && target.SceneId != now.SceneId && _undo.All(l => l.SceneId != now.SceneId))
        {
            _droppedScenes.Add(now.SceneId);
            _unsavedScenes.Remove(now.SceneId);
        }
        if (target.Scene.Length > 0)
        {
            _droppedScenes.Remove(target.SceneId);
            _unsavedScenes[target.SceneId] = target.Scene;
        }
        if (!target.Drafted) DropScene(DraftIdFor(target.SceneId));
        ApplySettings(target.Settings);
        _settled = CurrentLook();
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
        LookState now = CurrentLook();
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
        _settled = CurrentLook();
        NotifyHistory();
    }

    private void NotifyHistory()
    {
        UndoCommand.NotifyCanExecuteChanged();
        RedoCommand.NotifyCanExecuteChanged();
    }
}
