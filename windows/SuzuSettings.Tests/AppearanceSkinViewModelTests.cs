using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>外观页个性装饰：换图、重新处理、移除、分块、外观包（照 Mac 的 SkinStore、ThemeArchive）。</summary>
public class AppearanceSkinViewModelTests
{
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();
    private readonly CountingBusy _busy = new();

    private static AppearanceSettings Parse(string json)
    {
        using JsonDocument doc = JsonDocument.Parse(json);
        return AppearanceFormat.Parse(doc.RootElement);
    }

    private async Task<AppearanceViewModel> LoadAsync(string json = """{"decorations_enabled":true}""")
    {
        _service.Appearance = Parse(json);
        var vm = new AppearanceViewModel(_service, _feedback, _busy) { SaveDelay = TimeSpan.Zero };
        await vm.ActivateAsync(CancellationToken.None);
        return vm;
    }

    private AppearanceExtras Saved => _service.SavedAppearance!.Extras;

    [Fact]
    public async Task Importing_a_background_saves_names_and_removes_the_old_files_after_saving()
    {
        AppearanceViewModel vm = await LoadAsync();

        await vm.ImportBackgroundAsync(@"C:\pics\sky.png");
        SkinImportRequest first = _service.SkinImports.Single();
        Assert.Equal(("background", @"C:\pics\sky.png", (string?)null, true), (first.Role, first.Path, first.Source, first.RestorePixels));
        Assert.Equal("background-1.png", Saved.Text("background_image"));
        Assert.Equal("background-original-1.png", Saved.Text("background_source"));
        Assert.True(Saved.Flag("background_pixelated"));
        Assert.True(vm.HasBackground);
        Assert.Equal("像素画 32×16", vm.BackgroundInfo);
        Assert.Empty(_service.RemovedSkins);

        await vm.ImportBackgroundAsync(@"C:\pics\sea.png");
        Assert.Equal("background-2.png", Saved.Text("background_image"));
        Assert.Equal(new[] { "background-1.png", "background-original-1.png" }, _service.RemovedSkins);
        Assert.False(vm.SkinBusy);
    }

    [Fact]
    public async Task Toggling_restore_pixels_reprocesses_from_the_kept_original()
    {
        AppearanceViewModel vm = await LoadAsync();
        await vm.ImportBackgroundAsync(@"C:\pics\sky.png");

        vm.BackgroundRestorePixels = false;
        await WaitIdleAsync(vm);

        SkinImportRequest again = _service.SkinImports[^1];
        Assert.Null(again.Path);
        Assert.Equal("background-original-1.png", again.Source);
        Assert.False(again.RestorePixels);
        Assert.False(Saved.Flag("background_restore_pixels"));
        Assert.Equal("background-original-1.png", Saved.Text("background_source"));   // 原图沿用，不删
        Assert.Equal(new[] { "background-1.png" }, _service.RemovedSkins);
    }

    [Fact]
    public async Task Failed_save_rolls_back_and_removes_the_new_image()
    {
        AppearanceViewModel vm = await LoadAsync();
        _service.AppearanceSaveResult = (false, "磁盘已满");

        await vm.ImportWidgetAsync(@"C:\pics\cat.gif");

        Assert.False(vm.HasWidget);
        Assert.Contains("widget-1.png", _service.RemovedSkins);
        Assert.Contains("widget-original-1.png", _service.RemovedSkins);
        Assert.Equal("外观没有保存", _feedback.Last.Title);
    }

    [Fact]
    public async Task Failed_import_keeps_the_switch_unchanged()
    {
        AppearanceViewModel vm = await LoadAsync();
        await vm.ImportWidgetAsync(@"C:\pics\cat.gif");
        _service.SkinImporter = _ => SkinImportResult.Fail("图片处理后是空的");

        vm.WidgetRemoveBackground = false;
        await WaitIdleAsync(vm);

        Assert.True(vm.WidgetRemoveBackground);
        Assert.Equal("图片处理后是空的", _feedback.Last.Message);
    }

    /// <summary>文字的填充图片与装饰开关无关；换图后旧图不留。</summary>
    [Fact]
    public async Task Text_fill_image_works_without_decorations()
    {
        AppearanceViewModel vm = await LoadAsync("{}");
        vm.PickImage = () => Task.FromResult<string?>(@"C:\pics\sky.png");
        vm.SelectedElement = CanvasElement.Text;
        vm.ElementFields.Single(f => f.Title == "填充").Set("image");
        await vm.ImportFillAsync("text_fill_image");
        Assert.Equal(("image", "widget-1.png"), (Saved.Text("text_fill"), Saved.Text("text_fill_image")));
        Assert.Equal(new[] { "widget-original-1.png", "widget-1.svg" }, _service.RemovedSkins);
        await vm.ImportFillAsync("text_fill_image");
        Assert.Equal("widget-2.png", Saved.Text("text_fill_image"));
        Assert.Contains("widget-1.png", _service.RemovedSkins);
        Assert.DoesNotContain("widget-2.png", _service.RemovedSkins);
    }

    [Fact]
    public async Task Images_cannot_change_while_decorations_are_off()
    {
        AppearanceViewModel vm = await LoadAsync("{}");
        Assert.True(vm.DecorationLocked);

        await vm.ImportBackgroundAsync(@"C:\pics\sky.png");

        Assert.Empty(_service.SkinImports);
    }

    [Fact]
    public async Task Clearing_the_widget_removes_image_source_and_svg()
    {
        AppearanceViewModel vm = await LoadAsync();
        await vm.ImportWidgetAsync(@"C:\pics\cat.gif");

        await vm.ClearWidgetAsync();

        Assert.False(vm.HasWidget);
        Assert.Equal("", Saved.Text("widget_image"));
        Assert.Equal(new[] { "widget-1.png", "widget-original-1.png", "widget-1.svg" }, _service.RemovedSkins);
    }

    [Fact]
    public async Task Widget_anchor_resets_the_horizontal_offset_and_scale_maps_100_percent_to_40()
    {
        AppearanceViewModel vm = await LoadAsync();

        vm.WidgetAnchorIndex = 2;
        Assert.Equal(1.0, vm.ToSettings().Extras.Number("widget_anchor"));
        Assert.Equal(-8, vm.WidgetX);
        vm.WidgetAnchorIndex = 1;
        Assert.Equal(0, vm.WidgetX);

        vm.WidgetScalePercent = 150;
        Assert.Equal(60, vm.ToSettings().Extras.Number("widget_size"));
        Assert.Equal(150, vm.WidgetScalePercent);
    }

    [Fact]
    public async Task Dragging_the_widget_snaps_to_the_nearest_side()
    {
        AppearanceViewModel vm = await LoadAsync("""{"decorations_enabled":true}""");

        // 300 宽的框，30 宽的挂件拖到右边：贴右，偏移保持松手时的位置，垂直偏移取整并按范围收好
        vm.MoveWidget(262, 30, 300, 12.4);
        Assert.Equal(2, vm.WidgetAnchorIndex);
        Assert.Equal(-8, vm.WidgetX);
        Assert.Equal(12, vm.WidgetY);
        vm.MoveWidget(140, 30, 300, 999);
        Assert.Equal(1, vm.WidgetAnchorIndex);
        Assert.Equal(160, vm.WidgetY);
        await vm.PendingSave;

        // 装饰关闭时不动
        vm.DecorationsEnabled = false;
        vm.MoveWidget(0, 30, 300, 0);
        Assert.Equal(1, vm.WidgetAnchorIndex);
    }

    [Fact]
    public async Task Turning_on_scroll_switches_the_fit_to_height()
    {
        AppearanceViewModel vm = await LoadAsync("""{"decorations_enabled":true,"background_fit":"tile"}""");
        Assert.False(vm.ShowScrollSpeed);

        vm.BackgroundScroll = true;

        Assert.Equal(0, vm.BackgroundFitIndex);
        Assert.True(vm.ShowScrollSpeed);
        Assert.False(vm.ShowBackgroundAlign);
        vm.BackgroundMaskPercent = 33;
        Assert.Equal(0.35, vm.ToSettings().Extras.Number("background_mask_opacity"), 6);
    }

    [Fact]
    public async Task First_frame_import_takes_detected_slices_and_a_scale_for_its_kind()
    {
        AppearanceViewModel vm = await LoadAsync("""{"decorations_enabled":true,"frame_scale":3}""");
        _service.SkinImporter = r => new SkinImportResult(true, null, "frame-9.png", "frame-original-9.png",
            Pixelated: false, Width: 48, Height: 48, Frames: 1, Slices: new SkinSlices(10, 11, 12, 13));

        await vm.ImportFrameAsync(@"C:\pics\frame.png");

        Assert.Equal(0.5, Saved.Number("frame_scale"));
        Assert.Equal(100, vm.FrameScalePercent);
        Assert.Equal((10.0, 11.0, 12.0, 13.0), (vm.FrameSliceTop, vm.FrameSliceRight, vm.FrameSliceBottom, vm.FrameSliceLeft));
        Assert.True(vm.ShowFrameControls);

        vm.FrameScalePercent = 200;   // 第二次导入时保留用户的缩放
        _service.SkinImporter = null;
        await vm.ImportFrameAsync(@"C:\pics\frame2.png");
        Assert.Equal(1, Saved.Number("frame_scale"));
        Assert.Equal((1.0, 2.0), (vm.FrameSliceTop, vm.FrameSliceRight));

        await vm.AutoFrameSlicesAsync();
        Assert.Contains("skin.slices:frame-1.png", _service.Calls);
        Assert.Equal((4.0, 5.0, 6.0, 7.0), (vm.FrameSliceTop, vm.FrameSliceRight, vm.FrameSliceBottom, vm.FrameSliceLeft));
    }

    [Fact]
    public async Task Pieces_import_reset_and_clear()
    {
        AppearanceViewModel vm = await LoadAsync("""{"decorations_enabled":true,"frame_mode":"pieces"}""");
        Assert.Null(vm.SelectedPiece);
        Assert.Equal("选择一条边或一个角", vm.SelectedPieceTitle);

        vm.SelectedPiece = "top";
        Assert.False(vm.SelectedPieceExists);
        _service.SkinImporter = r => new SkinImportResult(true, null, "piece-1.png", r.Source ?? "piece-original-1.png",
            Pixelated: true, Width: 8, Height: 4, Frames: 1, Slices: null);
        await vm.ImportPieceAsync(@"C:\pics\top.png");

        SkinImportRequest req = _service.SkinImports[^1];
        Assert.Equal(("piece", false, false), (req.Role, req.RemoveBackground, req.RestorePixels));
        Assert.True(vm.SelectedPieceExists);
        Assert.True(vm.ShowPieceEdge);
        Assert.Equal(2, Saved.Number("frame_part_top_scale"));   // 识别成像素画：缩放回到 2×
        Assert.Equal("×", vm.PieceScaleUnit);
        Assert.Equal("已设置 1 / 8 个位置", vm.PieceCountText);

        vm.PieceY = 2.3;
        vm.PieceEdgeIndex = 0;
        Assert.Equal(2.5, vm.PieceY);

        _service.SkinImporter = r => new SkinImportResult(true, null, "piece-2.png", r.Source!,
            Pixelated: false, Width: 8, Height: 4, Frames: 1, Slices: null);
        await vm.ResetPieceAsync();
        Assert.Equal(0, Saved.Number("frame_part_top_y"));
        Assert.Equal("stretch", Saved.Text("frame_part_top_edge"));
        Assert.Equal(0.5, Saved.Number("frame_part_top_scale"));
        Assert.Contains("piece-1.png", _service.RemovedSkins);
        Assert.DoesNotContain("piece-original-1.png", _service.RemovedSkins);

        await vm.ClearPieceAsync();
        Assert.Equal("", Saved.Text("frame_piece_top"));
        Assert.Contains("piece-original-1.png", _service.RemovedSkins);
        Assert.Equal(0, vm.PieceCount);
    }

    /// <summary>边框选“无”只是不用图片，不删文件，撤销还能找回来。</summary>
    [Fact]
    public async Task Choosing_no_border_keeps_the_image_files_for_undo()
    {
        AppearanceViewModel vm = await LoadAsync("""{"decorations_enabled":true}""");
        await vm.ImportFrameAsync(@"C:\pics\frame.png");
        string image = Saved.Text("frame_image");
        int removed = _service.RemovedSkins.Count;
        vm.SelectedElement = CanvasElement.Frame;
        Assert.Equal((BorderKind.Image, true), (vm.BorderInUse, image.Length > 0));
        vm.ElementFields[0].Set("None");
        Assert.Equal((BorderKind.None, CanvasElement.Base), (vm.BorderInUse, vm.SelectedElement));
        await vm.PendingSave;
        Assert.Equal(("", removed), (Saved.Text("frame_image"), _service.RemovedSkins.Count));
        vm.UndoCommand.Execute(null);
        Assert.Equal((BorderKind.Image, CanvasElement.Frame), (vm.BorderInUse, vm.SelectedElement));
        await vm.PendingSave;
        Assert.Equal(image, Saved.Text("frame_image"));
    }

    [Fact]
    public async Task Decor_preview_lists_piece_sizes_from_import_results()
    {
        AppearanceViewModel vm = await LoadAsync("""{"decorations_enabled":true,"frame_mode":"pieces"}""");
        vm.SelectedPiece = "top_left";
        await vm.ImportPieceAsync(@"C:\pics\corner.png");   // 32×16，不是像素画：缩放 0.5

        FramePiecePreview p = Assert.Single(vm.Decor.Pieces);
        Assert.Equal(("top_left", 16.0, 8.0), (p.Piece, p.Width, p.Height));
        Assert.EndsWith(Path.Combine("user", "skins", "piece-1.png"), p.ImagePath);
        Assert.True(vm.Decor.Enabled);
    }

    [Fact]
    public async Task Importing_a_package_keeps_local_behavior_and_can_be_restored()
    {
        string preset = Path.Combine(AppContext.BaseDirectory, "Resources", "Octopet.zip");
        Assert.True(File.Exists(preset), $"找不到随仓预设包：{preset}");
        string dir = Path.Combine(Path.GetTempPath(), "suzu-vm-" + Guid.NewGuid().ToString("N"));
        try
        {
            _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = dir });
            AppearanceViewModel vm = await LoadAsync("""{"layout":"vertical","page_size":7,"theme":"dark"}""");
            Assert.False(vm.CanRestorePrevious);

            await vm.ImportThemeAsync(preset);

            Assert.True(vm.DecorationsEnabled);
            Assert.Equal("vertical", _service.SavedAppearance!.Layout);
            Assert.Equal(7, _service.SavedAppearance.PageSize);
            // C4：3 张展示图（背景、挂件、上边分块）必须全部经服务端 skin.normalize 处理
            Assert.Equal(3, _service.SkinNormalizes.Count);
            Assert.Contains(_service.SkinNormalizes, x => x.Role == "background");
            Assert.Contains(_service.SkinNormalizes, x => x.Role == "widget" && x.Pixelated);
            Assert.Contains(_service.SkinNormalizes, x => x.Role == "piece");
            Assert.Equal(6, Directory.GetFiles(Path.Combine(dir, "skins")).Length);
            Assert.Equal("dark", Saved.Text("other_theme"));   // 本机原来的样式成了另一套
            Assert.True(vm.CanRestorePrevious);

            // 套用后又调过：先撤销自己的改动，再撤销才回到套用之前
            double radius = vm.CornerRadius;
            vm.CornerRadius = radius + 1;
            await vm.PendingSave;
            await vm.UndoCommand.ExecuteAsync(null);
            Assert.Equal((radius, true), (vm.CornerRadius, vm.DecorationsEnabled));
            await vm.UndoCommand.ExecuteAsync(null);
            Assert.False(vm.DecorationsEnabled);
            Assert.Equal("dark", _service.SavedAppearance.Theme);
            Assert.False(vm.CanRestorePrevious || vm.UndoCommand.CanExecute(null));

            // 提示上的“撤销”；提示过期后不再起作用
            await vm.ImportThemeAsync(preset);
            Func<Task> undo = _feedback.Action!;
            await undo();
            Assert.False(vm.DecorationsEnabled);
            await vm.ImportThemeAsync(preset);
            await undo();
            Assert.True(vm.DecorationsEnabled);
            await vm.RestorePreviousAsync();
            Assert.Equal("dark", _service.SavedAppearance.Theme);

            string zip = Path.Combine(dir, "out.zip");
            await vm.ImportThemeAsync(preset);
            await vm.ExportThemeAsync(zip);
            AppearanceArchive.Contents back = AppearanceArchive.Read(zip);
            Assert.Equal(6, back.Images.Count);
            Assert.Equal("pieces", back.Settings.Extras.Text("frame_mode"));
        }
        finally
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, true);
        }
    }

    private static ElementField Field(AppearanceViewModel vm, CanvasElement element, string title)
    {
        vm.SelectedElement = element;
        return vm.ElementFields.First(f => f.Title == title);   // 基础属性排在效果前面
    }

    [Fact]
    public async Task Every_text_moves_on_its_own()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"dark","label_offset_x":2}""");
        Assert.Equal((0, 0), vm.Offset);                            // 没有选中文字
        vm.SelectedElement = CanvasElement.Label;
        Assert.Equal((2, 0), vm.Offset);
        vm.SelectedElement = CanvasElement.Text;
        Assert.Equal((0, 0), vm.Offset);
        vm.MoveOffset(-3.3, 99);                                    // 半格一档，收进范围
        vm.SelectedElement = CanvasElement.HighlightText;           // 两种候选文字一起动
        Assert.Equal((-3.5, 20), vm.Offset);
        foreach (CanvasElement e in new[] { CanvasElement.Comment, CanvasElement.Marker, CanvasElement.Preedit, CanvasElement.AiBadge, CanvasElement.Pager })
        {
            vm.SelectedElement = e;
            Assert.Equal((0, 0), vm.Offset);
            vm.MoveOffset(4, -5);
            Assert.Equal((4, -5), vm.Offset);
            Assert.Equal(4.0, vm.ElementFields.First(f => f.Title == "X 轴偏移" && f.Effect.Length == 0).Get());
        }
        vm.SelectedElement = CanvasElement.Label;
        vm.ResetElement();
        Assert.Equal((0, 0), vm.Offset);
        vm.SelectedElement = CanvasElement.Panel;
        vm.MoveOffset(5, 5);                                        // 不是文字，不动任何东西
        Assert.Equal((0, 0), vm.Offset);
    }

    /// <summary>每一项都能改、能读回、能重置，且字段范围不比外观文件的宽。</summary>
    [Theory]
    [InlineData("""{"theme":"light"}""")]
    [InlineData("""{"theme":"custom","layout":"vertical"}""")]
    public async Task Every_element_field_can_be_set_and_reset(string json)
    {
        AppearanceViewModel vm = await LoadAsync(json);
        foreach (CanvasElement e in Enum.GetValues<CanvasElement>())
        {
            vm.SelectedElement = e;
            List<ElementField> shown = vm.ElementFields.Where(f => f.Available?.Invoke() != false).ToList();
            Assert.Equal(shown.Count, shown.Select(f => (f.Group, f.Title)).Distinct().Count());
            if (AppearanceViewModel.CanOffset(e))
            {
                foreach (string t in new[] { "颜色", "X 轴偏移", "Y 轴偏移" }) Assert.Contains(vm.ElementFields, f => f.Title == t);
                Assert.Contains(vm.ElementFields, f => f.Title is "字号" or "大小");
                Assert.Contains(vm.ElementFields, f => f.Title is "字重" or "线宽");
            }
            foreach (ElementField f in vm.ElementFields.Where(Editable))
            {
                object before = f.Get();
                Assert.False(f.Changed, $"{e} {f.Title}");
                IEnumerable<object> values = f.Kind switch
                {
                    ElementFieldKind.Color => new object[] { f.Opaque ? "#123456" : "#12345680", "#ABCDEF" },
                    ElementFieldKind.Font => new object[] { "Consolas" },
                    ElementFieldKind.Toggle => new object[] { true },
                    ElementFieldKind.Choice => f.Choices.Select(c => (object)c.Value).Where(c => !Equals(c, before)).ToArray(),
                    _ => new object[] { f.Minimum, f.Maximum },
                };
                foreach (object v in values)
                {
                    f.Set(v);
                    Assert.Equal((e, f.Title, v), (e, f.Title, f.Get()));
                    if (f.Reset != null && !((f.Minimum < 0 || f.Title is "渐变角度" or "描边宽度" or "模糊") && Equals(v, 0.0))) Assert.True(f.Changed, $"{e} {f.Title}");
                }
                if (f.Reset != null) f.Reset();
                else f.Set(before);
                Assert.Equal((e, f.Title, before), (e, f.Title, f.Get()));
            }
            // 不透明度没有单独的重置，跟着整个元素一起重置
            if (vm.ElementFields.Any(f => f.Param == "color")) vm.ResetElement();
            Assert.False(vm.ElementChanged, $"{e} " + string.Join(" ", vm.ElementFields.Where(f => f.Changed).Select(f => f.Title)));
        }
    }

    /// <summary>没有场景时改得了的：场景的几项和按钮不算，边框种类只是切换要看的。</summary>
    private static bool Editable(ElementField f) =>
        f.Kind is not (ElementFieldKind.Buttons or ElementFieldKind.Stroke or ElementFieldKind.StrokePresets or ElementFieldKind.Ramp or ElementFieldKind.Mark) && f.Enabled?.Invoke() != false && f.Title != "类型" &&
        f.Section != "材质" && f.Group != "质感" && f.Title != "光照响应" && (f.Section != "效果" || f.Reset != null);

    [Fact]
    public async Task Gradient_sheen_and_template_are_saved()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"light","highlight_gradient_end":"#112233","highlight_gradient_angle":-45}""");
        ElementField end = Field(vm, CanvasElement.Panel, "结束颜色"), angle = vm.ElementFields.Single(f => (f.Effect, f.Title) == ("gradient", "渐变角度"));
        Assert.Equal((vm.DisplayColors.PanelBackground, true, false), (end.Get(), end.Following, angle.Available!()));
        end.Set(vm.DisplayColors.PanelBackground);                  // 打开取色器时回填当前值
        Assert.True(end.Following);
        end.Set("#ABCDEF");
        angle.Set(90.0);
        Assert.True(angle.Available!());
        vm.SelectedElement = CanvasElement.Panel;
        vm.AddEffect("sheen");
        Field(vm, CanvasElement.Overall, "版式").Set("pill");
        Assert.Equal(315.0, Angle(CanvasElement.Highlight));
        await vm.PendingSave;
        Assert.Equal(("#ABCDEF", 90.0, true, "pill"),
            (Saved.Text("panel_gradient_end"), Saved.Number("panel_gradient_angle"), Saved.Flag("glass_sheen"), Saved.Text("render_template")));
        end.Reset!();
        Assert.False(angle.Available!());

        object Angle(CanvasElement e)
        {
            vm.SelectedElement = e;
            return vm.ElementFields.Single(f => (f.Effect, f.Title) == ("gradient", "渐变角度")).Get();
        }
    }

    [Fact]
    public async Task Reset_covers_the_stroke_and_shadow_on_the_same_page()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"custom","color_panel_bg":"#FCF7EE","border_width":1,"shadow_mode":"custom","shadow_radius":12,"highlight_border_width":2,"highlight_shadow":true}""");
        vm.SaveDelay = TimeSpan.FromMilliseconds(50);               // 一次重置算一步撤销
        vm.SelectedElement = CanvasElement.Panel;
        Assert.True(vm.ElementChanged);
        vm.ResetElement();
        await vm.PendingSave;
        Assert.False(vm.ElementChanged);
        Assert.Equal((1.0, "system", "#FCF7EE"), (vm.BorderWidth, Saved.Text("shadow_mode"), vm.DisplayColors.PanelBackground));   // 边框是另一页
        Assert.Equal((2.0, true), (vm.HighlightBorderWidth, vm.HighlightShadow));   // 选中框是另一页
        vm.SelectedElement = CanvasElement.Highlight;
        vm.ResetElement();
        Assert.Equal((0.0, false, false), (vm.HighlightBorderWidth, vm.HighlightShadow, vm.ElementChanged));
        await vm.PendingSave;
        vm.SelectedElement = CanvasElement.Base;
        vm.ResetElement();
        Assert.Equal((0.0, false), (vm.BorderWidth, vm.ElementChanged));
        await vm.PendingSave;
        await vm.UndoCommand.ExecuteAsync(null);
        await vm.UndoCommand.ExecuteAsync(null);
        Assert.Equal((1.0, 2.0), (vm.BorderWidth, vm.HighlightBorderWidth));
    }

    [Fact]
    public async Task Unset_fields_follow_their_source()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"light","font_size":20,"panel_padding_x":9}""");
        ElementField comment = Field(vm, CanvasElement.Comment, "字号"), left = Field(vm, CanvasElement.Panel, "左");
        Assert.Equal((15.0, true, 9.0, true), (comment.Get(), comment.Following, left.Get(), left.Following));
        vm.FontSize = 16;
        vm.PanelPaddingX = 4;
        Assert.Equal((12.0, 4.0), (comment.Get(), left.Get()));
        left.Set(0.0);                                              // 0 也是单独设的值
        vm.PanelPaddingX = 11;
        Assert.Equal((0.0, false), (left.Get(), left.Following));
        // 序号选中时的颜色跟随选中文字
        vm.SelectedElement = CanvasElement.Label;
        vm.ItemActive = true;
        ElementField picked = Field(vm, CanvasElement.Label, "颜色");
        vm.SetColor("highlight_text", "#ABCDEF");
        Assert.Equal("#ABCDEF", picked.Get());
        picked.Set("#ABCDEF");                                      // 打开取色器时回填当前值
        Assert.True(picked.Following);
    }

    /// <summary>五种文字用同一套效果：选中跟随平时，序号跟随候选文字，调到 0 与移除是两回事。</summary>
    [Fact]
    public async Task Text_effects_follow_and_can_be_turned_off()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"light"}""");
        ElementField Of(string group, string title) => vm.ElementFields.Single(f => (f.Group, f.Title) == (group, title));
        vm.SelectedElement = CanvasElement.Text;
        Assert.Equal(EffectState.None, vm.EffectOf("glow"));
        vm.AddEffect("glow");
        Assert.Equal((EffectState.Own, "#FFFFFF", 4.0, 100.0),      // 深色字垫浅光
            (vm.EffectOf("glow"), Of("外发光", "颜色").Get(), Of("外发光", "大小").Get(), Of("外发光", "强度").Get()));
        Of("外发光", "大小").Set(6.0);

        vm.StateIndex = 1;
        Assert.Equal((CanvasElement.HighlightText, EffectState.Inherited, "跟随默认状态", 6.0),
            (vm.SelectedElement, vm.EffectOf("glow"), vm.EffectNote("glow"), Of("外发光", "大小").Get()));
        vm.SelectedElement = CanvasElement.Label;                   // 状态不变
        Assert.Equal((1, EffectState.Inherited, "跟随候选文字"), (vm.StateIndex, vm.EffectOf("glow"), vm.EffectNote("glow")));
        Of("外发光", "强度").Set(0.0);
        Assert.Equal((EffectState.Own, 0.0, 6.0), (vm.EffectOf("glow"), Of("外发光", "强度").Get(), Of("外发光", "大小").Get()));
        vm.RemoveEffect("glow");                                    // 跟随来的要明确关掉
        Assert.Equal((EffectState.Off, true), (vm.EffectOf("glow"), vm.ElementChanged));
        await vm.PendingSave;
        Assert.Equal(("none", -1.0), (Saved.Text("highlight_label_glow_color"), Saved.Number("highlight_label_glow_strength")));
        vm.FollowEffect("glow");
        Assert.Equal((EffectState.Inherited, false), (vm.EffectOf("glow"), vm.ElementChanged));

        vm.SelectedElement = CanvasElement.HighlightText;           // 跟着很淡的光时换颜色，要看得出来；自己设过的强度不动
        Of("外发光", "强度").Set(20.0);
        vm.SelectedElement = CanvasElement.Marker;
        Assert.Equal(20.0, Of("外发光", "强度").Get());
        Of("外发光", "颜色").Set("#A2A306");
        Assert.Equal(100.0, Of("外发光", "强度").Get());
        Of("外发光", "强度").Set(30.0);
        Of("外发光", "颜色").Set("#00FF00");
        Assert.Equal(30.0, Of("外发光", "强度").Get());

        vm.SelectedElement = CanvasElement.Pager;                   // 箭头和候选文字无关，两个状态各设各的
        Assert.Equal((0, EffectState.None), (vm.StateIndex, vm.EffectOf("glow")));
        vm.AddEffect("glow");
        vm.StateIndex = 1;
        Assert.Equal(EffectState.None, vm.EffectOf("glow"));
        Of("", "颜色").Set("#FF0000");
        await vm.PendingSave;
        Assert.Equal(("#FF0000", true), (Saved.Text("color_disabled_pager"), vm.PagerDisplayColor != "#FF0000"));

        vm.SelectedElement = CanvasElement.HighlightText;
        vm.StateIndex = 0;
        vm.RemoveEffect("glow");                                    // 没有可跟随的，删干净
        Assert.Equal(EffectState.None, vm.EffectOf("glow"));
    }

    [Fact]
    public async Task Offset_is_advanced_and_shared_by_both_states()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"light"}""");
        vm.SelectedElement = CanvasElement.Comment;
        Assert.DoesNotContain("offset", vm.Effects);
        ElementField X() => vm.ElementFields.Single(f => f.Title == "X 轴偏移" && f.Effect.Length == 0);
        Assert.Equal(("", true), (X().Group, X().Advanced));
        vm.StateIndex = 1;
        Assert.Equal(("所有状态共用", true), (X().Group, X().Advanced));
        Assert.Contains(vm.ElementFields, f => (f.Group, f.Title, f.Advanced) == ("所有状态共用", "字号", false));
        X().Set(3.0);
        vm.StateIndex = 0;
        Assert.Equal(3.0, X().Get());
    }

    [Fact]
    public async Task Label_color_can_follow_the_candidate_text()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"custom","color_text":"#112233","color_label":"#445566"}""");
        ElementField color = Field(vm, CanvasElement.Label, "颜色"), follow = Field(vm, CanvasElement.Label, "跟随候选文字");
        Assert.Equal(("#445566", false), (color.Get(), follow.Get()));
        follow.Set(true);
        Assert.Equal("#112233", color.Get());
        vm.SetColor("text", "#223344");
        Assert.Equal("#223344", color.Get());
        await vm.PendingSave;
        Assert.Equal("text", Saved.Text("label_color_from"));
        follow.Set(false);                                          // 原来的颜色还在
        Assert.Equal("#445566", color.Get());
        follow.Set(true);
        color.Set("#ABCDEF");                                       // 自己选了颜色就不再跟随
        Assert.Equal(("#ABCDEF", false), (color.Get(), follow.Get()));
    }

    [Fact]
    public async Task Comment_and_marker_hide_separately()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"dark"}""");
        vm.SelectedElement = CanvasElement.Marker;
        vm.SelectedShown = false;
        Assert.Equal((true, false), (vm.CommentShown, vm.MarkerShown));
        vm.CommentShown = false;
        Assert.Equal((false, false), (vm.CommentShown, vm.MarkerShown));
        vm.MarkerShown = true;
        Assert.Equal((false, true), (vm.CommentShown, vm.SelectedShown));
        vm.ShowComment = false;                                     // 旧外观的总开关关着
        vm.CommentShown = true;
        Assert.Equal((true, false), (vm.CommentShown, vm.MarkerShown));
    }

    [Fact]
    public async Task ViewModel_decorations_switch_keeps_the_look()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"dark","font_size":16.5,"badge_scale":1.5,"badge_offset_x":2,"badge_offset_y":3}""");
        Assert.Equal(16.5, vm.FontSize);

        vm.DecorationsEnabled = true;
        Assert.True(vm.DecorationsEnabled);
        Assert.Equal("dark", vm.Theme);

        vm.ThemeIndex = 1;
        Assert.Equal("light", vm.Theme);

        // 开着时改的样式，关掉装饰后照旧
        vm.DecorationsEnabled = false;
        Assert.False(vm.DecorationsEnabled);
        Assert.Equal("light", vm.Theme);
    }

    [Fact]
    public async Task Dragging_piece_offset_does_not_rebuild_piece_cells()
    {
        AppearanceViewModel vm = await LoadAsync("""{"decorations_enabled":true,"frame_mode":"pieces","frame_piece_top":"p.png"}""");
        vm.SelectedPiece = "top";
        int cellNotifies = 0;
        vm.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(AppearanceViewModel.PieceCells)) cellNotifies++;
        };
        vm.PieceX = 4;
        vm.PieceY = -2;
        Assert.Equal(0, cellNotifies);
    }

    [Fact]
    public async Task Importing_sakura_nap_preset_loads_background_widget_and_flip_toggle()
    {
        string preset = Path.Combine(AppContext.BaseDirectory, "Resources", "SakuraNap.zip");
        Assert.True(File.Exists(preset), $"找不到随仓预设包：{preset}");
        string dir = Path.Combine(Path.GetTempPath(), "suzu-sakura-" + Guid.NewGuid().ToString("N"));
        try
        {
            _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = dir });
            AppearanceViewModel vm = await LoadAsync("""{"layout":"horizontal","page_size":5}""");

            await vm.ImportThemeAsync(preset);

            Assert.True(vm.DecorationsEnabled);
            Assert.True(vm.HasBackground);
            Assert.True(vm.HasWidget);
            Assert.Equal(2, _service.SkinNormalizes.Count);
            Assert.Contains(_service.SkinNormalizes, x => x.Role == "background");
            Assert.Contains(_service.SkinNormalizes, x => x.Role == "widget");
            Assert.Equal(30, Saved.Number("widget_size"));
            Assert.Equal(2, vm.WidgetAnchorIndex);   // 右侧
            Assert.False(vm.WidgetFlipped);
            Assert.False(vm.Decor.WidgetFlipped);

            vm.WidgetFlipped = true;
            Assert.True(vm.Decor.WidgetFlipped);
            await vm.PendingSave;
            Assert.True(Saved.Flag("widget_flipped"));
        }
        finally
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, true);
        }
    }

    [Fact]
    public async Task Bad_package_shows_an_error_and_changes_nothing()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-vm-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        try
        {
            string bad = Path.Combine(dir, "bad.zip");
            File.WriteAllText(bad, "not a zip");
            AppearanceViewModel vm = await LoadAsync();
            int saves = _service.AppearanceSaveCount;

            await vm.ImportThemeAsync(bad);

            Assert.Equal("导入失败", _feedback.Last.Title);
            Assert.Equal(saves, _service.AppearanceSaveCount);
            Assert.False(vm.SkinBusy);
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Image_info_reads_png_apng_and_gif_headers()
    {
        byte[] png = Convert.FromHexString(
            "89504E470D0A1A0A" + "0000000D49484452" + "00000020" + "00000010" + "0806000000" + "00000000" +
            "000000086163544C" + "0000000C" + "00000000" + "00000000");
        Assert.Equal(new SkinImageInfo(32, 16, 12), SkinImageInfo.Parse(png));
        Assert.Equal(new SkinImageInfo(32, 16, 1), SkinImageInfo.Parse(png.AsSpan(0, 33)));
        byte[] gif = "GIF89a"u8.ToArray().Concat(new byte[] { 40, 0, 20, 0 }).ToArray();
        Assert.Equal(new SkinImageInfo(40, 20, 1), SkinImageInfo.Parse(gif));
        Assert.Null(SkinImageInfo.Parse(new byte[] { 1, 2, 3 }));
    }

    [Fact]
    public void Slider_value_format_follows_step_precision_and_parses_input()
    {
        Assert.Equal("3.75 px", SliderValueFormat.Format(3.75, 0.25, "px", false));
        Assert.Equal("0.25 px", SliderValueFormat.Format(0.25, 0.25, "px", false));
        Assert.Equal("3.5 px", SliderValueFormat.Format(3.5, 0.25, "px", false));
        Assert.Equal("跟随 16 pt", SliderValueFormat.Format(16, 0.5, "pt", true));
        Assert.Equal("80%", SliderValueFormat.Format(80, 5, "%", false));

        Assert.True(SliderValueFormat.TryParse("3.75", 0, 8, out double v1));
        Assert.Equal(3.75, v1);
        Assert.True(SliderValueFormat.TryParse("12 px", 0, 8, out double v2));
        Assert.Equal(8, v2);
        Assert.True(SliderValueFormat.TryParse("-5", 0, 8, out double v3));
        Assert.Equal(0, v3);
        Assert.False(SliderValueFormat.TryParse("abc", 0, 8, out _));
    }

    [Fact]
    public async Task Layout_fields_live_on_items_and_per_side_padding_is_advanced()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"light"}""");
        vm.SelectedElement = CanvasElement.Item;
        foreach (string title in new[] { "行高", "候选间距", "换行间距", "条目水平内边距", "左", "右" })
        {
            Assert.Contains(vm.ElementFields, f => f.Title == title);
        }
        Assert.True(vm.ElementFields.Single(f => f.Title == "左").Advanced);
        Assert.True(vm.ElementFields.Single(f => f.Title == "右").Advanced);
        Assert.False(vm.ElementFields.Single(f => f.Title == "行高").Advanced);

        vm.SelectedElement = CanvasElement.Highlight;
        Assert.Equal(new[] { "显示底板", "背景颜色", "不透明度", "高度", "圆角半径", "预设", "左上", "右上", "右下", "左下" }, vm.ElementFields.Where(f => f.Available?.Invoke() != false).Select(f => f.Title));

        vm.SelectedElement = CanvasElement.Panel;
        foreach (string side in new[] { "左", "上", "右", "下" })
        {
            Assert.True(vm.ElementFields.Single(f => f.Title == side).Advanced);
        }
        Assert.False(vm.ElementFields.Single(f => f.Title == "水平内边距").Advanced);
    }

    [Fact]
    public async Task Stroke_presets_update_existing_stroke_model()
    {
        AppearanceViewModel vm = await LoadAsync("""{"theme":"light"}""");
        StrokeModel s = vm.PanelStroke;

        s.BottomLine();
        Assert.True(s.Segmented);
        Assert.Equal((2.0, 0.0, 0.0, 1.0, false), (s.WidthOf(7), s.WidthOf(1), s.WidthOf(0), s.SpanOf(7), s.Round));

        s.CornersOnly();
        Assert.True(s.Segmented);
        Assert.Equal((2.0, 0.0, 0.7, true), (s.WidthOf(0), s.WidthOf(1), s.SpanOf(1), s.Round));

        s.LeftBar();
        Assert.Equal((3.0, 0.0, 3), (s.WidthOf(3), s.WidthOf(7), s.Selected));

        s.Whole();
        Assert.False(s.Segmented);
        Assert.Equal(3.0, vm.BorderWidth);
    }

    [Theory]
    [InlineData("""{"theme":"light","border_width":1}""", 1.0)]
    [InlineData("""{"theme":"light","border_width":0}""", 1.5)]
    [InlineData("""{"theme":"light","border_per_side":true,"border_left":4}""", 4.0)]
    public async Task Whole_preset_keeps_the_current_width_and_leaves_old_per_side_mode(string json, double width)
    {
        AppearanceViewModel vm = await LoadAsync(json);
        vm.PanelStroke.Whole();
        Assert.Equal((false, false, width), (vm.PanelStroke.Segmented, vm.BorderPerSide, vm.BorderWidth));
    }

    /// <summary>开关触发的重新处理在后台跑，等它结束。</summary>
    private static async Task WaitIdleAsync(AppearanceViewModel vm)
    {
        for (int i = 0; i < 100 && vm.SkinBusy; i++) await Task.Delay(10);
        await vm.PendingSave;
    }
}
