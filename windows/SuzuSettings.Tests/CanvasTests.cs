using SuzuSettings.Services;
using SuzuSettings.Models;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class CanvasTests
{
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();

    private async Task<AppearanceViewModel> LoadAsync()
    {
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "light");
        var vm = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.FromMilliseconds(20) };
        await vm.ActivateAsync(CancellationToken.None);
        return vm;
    }

    private static readonly CanvasRegion[] Native =
    {
        new(CanvasElement.Panel, 20, 40, 400, 80),
        new(CanvasElement.Highlight, 30, 50, 100, 60),
        new(CanvasElement.Label, 36, 60, 14, 40),
        new(CanvasElement.HighlightText, 54, 60, 60, 40),
        new(CanvasElement.Text, 160, 60, 60, 40),
    };

    [Fact]
    public void Element_names_match_the_enum()
    {
        var vm = new AppearanceViewModel(_service, _feedback, new CountingBusy());
        // 每个元素都有一行；选中状态的底板、文字和边框贴图与平时的共用一行，没有场景就没有场景部件
        CanvasElement[] shared = { CanvasElement.Highlight, CanvasElement.HighlightText, CanvasElement.Frame, CanvasElement.ScenePart, CanvasElement.Nothing };
        Assert.Equal(Enum.GetValues<CanvasElement>().Except(shared).OrderBy(e => e), vm.Structure.Select(i => i.Element).OrderBy(e => e));
        Assert.Equal(new[] { "候选框", "候选词", "翻页", "场景", "装饰" }, vm.Structure.Where(i => i.IsGroup).Select(i => i.Name));
        Assert.Equal(vm.ElementNames.Count, vm.ElementNames.Distinct().Count());
        vm.SelectedElementIndex = -1;   // 下拉框重建时会短暂给 -1
        Assert.Equal(CanvasElement.Overall, vm.SelectedElement);
    }

    [Fact]
    public async Task Nothing_can_be_selected()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        vm.AddPart(ScenePartKind.Light);
        Assert.Equal(("场景模式", $" · {vm.SceneRows.Count(i => !i.IsDivider)} 个部件 · 已选中：{vm.PartName}"), vm.StageStatus);
        vm.Select(new(CanvasElement.Nothing));
        Assert.Equal((-1, null), (vm.SelectedElementIndex, vm.SelectedLayer));
        Assert.Empty(vm.ElementFields);
        Assert.Equal(("", ""), (vm.AddEffectTitle, vm.NoEffectHint));
        Assert.EndsWith(" · 未选中", vm.StageStatus.Detail);
    }

    /// <summary>候选词的底板和文字随状态换成另一个元素，图层里的行不变。</summary>
    [Fact]
    public async Task Rows_shared_by_both_states_follow_the_state()
    {
        AppearanceViewModel vm = await LoadAsync();
        IReadOnlyList<StructureItem> rows = vm.Structure;
        foreach (var (normal, active) in new[] { (CanvasElement.Card, CanvasElement.Highlight), (CanvasElement.Text, CanvasElement.HighlightText) })
        {
            vm.SelectedElement = active;
            int row = vm.SelectedElementIndex;
            Assert.True(vm.ItemActive && row >= 0);
            Assert.Equal(new[] { "默认", "选中" }, vm.StateNames);
            vm.StateIndex = 0;
            Assert.Equal((normal, row), (vm.SelectedElement, vm.SelectedElementIndex));
            Assert.Same(rows, vm.Structure);
        }
        vm.SelectedElement = CanvasElement.Frame;
        Assert.Equal((BorderKind.Image, "边框"), (vm.Border, vm.ElementNames[vm.SelectedElementIndex]));
        vm.SelectedElement = CanvasElement.Base;
        Assert.Equal((BorderKind.None, "边框"), (vm.Border, vm.ElementNames[vm.SelectedElementIndex]));
    }

    [Fact]
    public void Click_picks_the_top_element_and_clicking_again_goes_down()
    {
        var panel = new CanvasPanel(20, 40, 400, 80, 2);
        List<CanvasRegion> all = CanvasHit.Compose(Native, panel, DecorPreview.None);
        List<CanvasTarget> hits = CanvasHit.At(all, 80, 80, 0);
        Assert.Equal(new[] { CanvasElement.HighlightText, CanvasElement.Highlight, CanvasElement.Panel }, hits.Select(h => h.Element));

        CanvasTarget e = hits[0];
        e = CanvasHit.Next(hits, e);
        Assert.Equal(CanvasElement.Highlight, e.Element);
        e = CanvasHit.Next(hits, e);
        Assert.Equal(CanvasElement.Panel, e.Element);
        Assert.Equal(CanvasElement.HighlightText, CanvasHit.Next(hits, e).Element);

        Assert.Empty(CanvasHit.At(all, 5, 5, 3));
        // 小元素四周放宽一点，候选框不放宽
        Assert.Equal(CanvasElement.Text, CanvasHit.At(all, 158, 80, 3)[0].Element);
        Assert.Empty(CanvasHit.At(all, 18, 80, 3));
    }

    /// <summary>点到的是哪个候选里的，就调哪种状态；候选底板和选中框只在自己的范围里算点中。</summary>
    [Fact]
    public async Task Clicking_a_shared_element_picks_its_state()
    {
        var native = Native.Concat(new CanvasRegion[]
        {
            new(CanvasElement.Card, 140, 50, 100, 60), new(CanvasElement.Label, 146, 60, 14, 40),
            new(CanvasElement.Pager, 380, 60, 10, 40), new(CanvasElement.Pager, 400, 60, 10, 40),
        }).ToList();
        List<CanvasRegion> all = CanvasHit.Compose(native, new CanvasPanel(20, 40, 400, 80, 2), DecorPreview.None);
        bool? At(CanvasElement e, double x) => CanvasHit.State(all, x, 80, new(e), 3);
        Assert.Equal((true, false, true, false), (At(CanvasElement.Label, 40), At(CanvasElement.Label, 150), At(CanvasElement.Pager, 385), At(CanvasElement.Pager, 405)));
        Assert.Null(At(CanvasElement.Card, 200));
        Assert.Equal(new[] { CanvasElement.Text, CanvasElement.Card, CanvasElement.Panel }, CanvasHit.At(all, 200, 80, 3).Select(h => h.Element));
        Assert.Equal(new[] { CanvasElement.Panel }, CanvasHit.At(all, 138, 80, 3).Select(h => h.Element));

        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.Label), true);
        Assert.Equal((true, true), (vm.ItemActive, vm.NodeState));
        vm.Select(new(CanvasElement.Pager), true);
        Assert.True(vm.PagerDisabled);
        vm.Select(new(CanvasElement.Label), false);
        Assert.Equal((false, true), (vm.ItemActive, vm.PagerDisabled));
        vm.Select(new(CanvasElement.Preedit), true);          // 没有状态之分，不动
        Assert.Equal((false, null), (vm.ItemActive, vm.NodeState));
    }

    [Fact]
    public void Decorations_become_regions_in_image_pixels()
    {
        DecorPreview decor = DecorPreview.None with
        {
            Enabled = true,
            BackgroundPath = "bg.png",
            WidgetPath = "w.png",
            WidgetHeight = 40,
            WidgetSize = new SkinImageInfo(20, 20, 1),
            WidgetAnchor = 1,
            WidgetX = -8,
            WidgetY = 6,
        };
        List<CanvasRegion> all = CanvasHit.Compose(Native, new CanvasPanel(20, 40, 400, 80, 2), decor);
        // 200 宽的框，40 见方的挂件靠右再左移 8，底边低于框上沿 6
        Assert.Equal(new CanvasRegion(CanvasElement.Widget, 20 + 152 * 2, 40 - 34 * 2, 80, 80), all[^1]);
        Assert.Equal(CanvasElement.Background, all[1].Element);
        Assert.Equal(new[] { CanvasElement.Background, CanvasElement.Panel }, CanvasHit.At(all, 300, 115, 0).Select(h => h.Element));
        Assert.DoesNotContain(CanvasHit.Compose(Native, new CanvasPanel(20, 40, 400, 80, 2), decor with { Enabled = false }),
            r => r.Element is CanvasElement.Widget or CanvasElement.Background);
    }

    [Fact]
    public async Task Structure_eyes_hide_and_show_and_follow_undo()
    {
        AppearanceViewModel vm = await LoadAsync();
        StructureItem Row(CanvasElement e) => vm.Structure.Single(i => i.Element == e);
        Assert.False(Row(CanvasElement.Panel).CanHide);
        Assert.Equal("未设置", Row(CanvasElement.Widget).Detail);

        foreach (CanvasElement e in new[] { CanvasElement.Comment, CanvasElement.Marker, CanvasElement.Preedit, CanvasElement.AiBadge, CanvasElement.Pages, CanvasElement.Decor })
        {
            bool shown = Row(e).Shown;
            Row(e).Toggle();
            Assert.Equal(!shown, Row(e).Shown);
            await vm.PendingSave;
            vm.UndoCommand.Execute(null);
            Assert.Equal(shown, Row(e).Shown);
            await vm.PendingSave;
        }

        vm.ShowPreedit = false;
        vm.ShowAiBadge = true;
        Assert.Equal("随拼音串显示", Row(CanvasElement.AiBadge).Detail);
    }

    [Fact]
    public async Task Failed_image_import_turns_decorations_back_off()
    {
        AppearanceViewModel vm = await LoadAsync();
        _service.SkinImporter = _ => new SkinImportResult(false, "坏图");
        await vm.AddImageAsync(CanvasElement.Widget, "x.png");
        Assert.False(vm.DecorationsEnabled);
        Assert.Equal(CanvasElement.Overall, vm.SelectedElement);
    }

    [Fact]
    public async Task Undo_and_redo_restore_the_look_and_save_it()
    {
        AppearanceViewModel vm = await LoadAsync();
        Assert.False(vm.UndoCommand.CanExecute(null));

        // 拖一次滑块只算一步
        vm.FontSize = 17;
        vm.FontSize = 18;
        vm.FontSize = 20;
        await vm.PendingSave;
        vm.SetColor("text", "#FF0000");   // 顺带切到自定义配色，同样算一步
        await vm.PendingSave;

        vm.UndoCommand.Execute(null);
        Assert.Equal("light", vm.Theme);
        Assert.Equal(20, vm.FontSize);
        vm.UndoCommand.Execute(null);
        Assert.Equal(16, vm.FontSize);
        Assert.False(vm.UndoCommand.CanExecute(null));
        await vm.PendingSave;
        Assert.Equal(16, _service.SavedAppearance!.FontSize);

        vm.RedoCommand.Execute(null);
        vm.RedoCommand.Execute(null);
        Assert.Equal("#FF0000", vm.DisplayColors.Text);
        Assert.False(vm.RedoCommand.CanExecute(null));
        await vm.PendingSave;
        Assert.Equal("custom", _service.SavedAppearance!.Theme);

        // 退回去再改，原来的重做作废
        vm.UndoCommand.Execute(null);
        vm.CornerRadius = 12;
        Assert.False(vm.RedoCommand.CanExecute(null));
    }

    [Fact]
    public async Task Undo_right_after_an_edit_does_not_wait_for_the_save()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.SaveDelay = TimeSpan.FromMinutes(1);
        vm.CornerRadius = 14;
        vm.UndoCommand.Execute(null);
        Assert.Equal(6, vm.CornerRadius);
        vm.RedoCommand.Execute(null);
        Assert.Equal(14, vm.CornerRadius);
    }

    [Fact]
    public async Task Changing_back_is_not_a_step_and_reloading_the_same_look_keeps_history()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.CornerRadius = 14;
        vm.CornerRadius = 6;
        await vm.PendingSave;
        Assert.False(vm.UndoCommand.CanExecute(null));

        vm.CornerRadius = 10;
        await vm.PendingSave;
        _service.Appearance = _service.SavedAppearance;
        await vm.ActivateAsync(CancellationToken.None);
        Assert.True(vm.UndoCommand.CanExecute(null));

        _service.Appearance = new AppearanceSettings("vertical", 20, 7, false, "dark");
        await vm.ActivateAsync(CancellationToken.None);
        Assert.False(vm.UndoCommand.CanExecute(null));
    }

    [Fact]
    public async Task Changing_images_clears_history_because_old_files_are_deleted()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.DecorationsEnabled = true;
        await vm.PendingSave;
        Assert.True(vm.UndoCommand.CanExecute(null));
        await vm.ClearWidgetAsync();
        Assert.False(vm.UndoCommand.CanExecute(null));
    }
}
