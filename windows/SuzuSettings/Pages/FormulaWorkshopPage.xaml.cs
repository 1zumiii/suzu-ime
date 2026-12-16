using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.ApplicationModel.DataTransfer;
using AutomationPropertiesHelper = Microsoft.UI.Xaml.Automation.AutomationProperties;

namespace SuzuSettings.Pages;

/// <summary>
/// 造词工坊页（ime-198）。规则读写与校验在 <see cref="FormulaWorkshopViewModel"/>；
/// 这里搭建 Mac 定稿里的三个弹窗：选择类型、编辑规则、试用规则，以及删除确认。
/// </summary>
public sealed partial class FormulaWorkshopPage : Page
{
    public FormulaWorkshopPage()
    {
        InitializeComponent();
    }

    public FormulaWorkshopViewModel? ViewModel { get; private set; }

    private bool _dialogOpen;

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as FormulaWorkshopViewModel;
        Bindings.Update();
    }

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        Bindings.StopTracking();
        // 视图模型会缓存复用：StopTracking 不会让列表退订 Cards，下次进页面重建卡片时，
        // 已离开的旧页面还会收到集合通知并抛 COMException（未指定的错误）。离开时断开数据源。
        CardsRepeater.ItemsSource = null;
        base.OnNavigatedFrom(e);
    }

    private static Brush Brush(string key) => ThemeBrushes.Get(key);

    private ContentDialog NewDialog(object title, UIElement content) => new()
    {
        XamlRoot = XamlRoot,
        Title = title,
        Content = content,
        RequestedTheme = ActualTheme,
        Language = "zh-CN",
    };

    private static TextBlock Caption(string text, string brush = "TextFillColorSecondaryBrush") => new()
    {
        Text = text,
        FontSize = 12,
        TextWrapping = TextWrapping.Wrap,
        Foreground = Brush(brush),
    };

    private static TextBlock Label(string text) => new()
    {
        Text = text,
        FontWeight = FontWeights.Medium,
        VerticalAlignment = VerticalAlignment.Center,
    };

    /// <summary>“标签 + 输入框”同一行，标签列宽固定，与 Mac 一致。</summary>
    private static Grid LabeledRow(string label, FrameworkElement field)
    {
        var grid = new Grid { ColumnSpacing = 12 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(56) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.Children.Add(Label(label));
        Grid.SetColumn(field, 1);
        grid.Children.Add(field);
        return grid;
    }

    private static Border IconBox(string glyph, double size)
    {
        return new Border
        {
            Width = size,
            Height = size,
            CornerRadius = new CornerRadius(10),
            VerticalAlignment = VerticalAlignment.Center,
            Background = Brush("WorkshopPurpleSoftBrush"),
            Child = new FontIcon { Glyph = glyph, FontSize = 16, Foreground = Brush("WorkshopPurpleBrush") },
        };
    }

    // ---------------------------------------------------------------- 页面按钮

    private async void OnNewRuleClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null || _dialogOpen) return;
        _dialogOpen = true;
        try
        {
            FormulaRuleMode? mode = await ShowTypePickerAsync();
            if (mode == null) return;
            var draft = WorkshopRule.CreateNew(mode.Value, ViewModel.Cards.Count);
            WorkshopRule? saved = await ShowEditorAsync(ViewModel, draft, isNew: true);
            if (saved != null) await ViewModel.ApplyAsync(saved, isNew: true);
        }
        finally
        {
            _dialogOpen = false;
        }
    }

    private async void OnEditClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null || _dialogOpen || (sender as FrameworkElement)?.Tag is not WorkshopRuleCardViewModel card) return;
        _dialogOpen = true;
        try
        {
            WorkshopRule? saved = await ShowEditorAsync(ViewModel, card.Rule.Clone(), isNew: false);
            if (saved != null) await ViewModel.ApplyAsync(saved, isNew: false);
        }
        finally
        {
            _dialogOpen = false;
        }
    }

    private async void OnDeleteClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null || _dialogOpen || (sender as FrameworkElement)?.Tag is not WorkshopRuleCardViewModel card) return;
        _dialogOpen = true;
        try
        {
            var text = new TextBlock { Text = $"删除后「{card.Title}」将不再触发。", TextWrapping = TextWrapping.Wrap };
            var dialog = NewDialog("删除规则？", text);
            dialog.PrimaryButtonText = "删除";
            dialog.CloseButtonText = "取消";
            dialog.DefaultButton = ContentDialogButton.Close;
            if (await dialog.ShowAsync() == ContentDialogResult.Primary)
                await ViewModel.DeleteAsync(card.Rule);
        }
        finally
        {
            _dialogOpen = false;
        }
    }

    private async void OnImportClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel?.PickImportFile == null) return;
        string? path = await ViewModel.PickImportFile();
        if (path != null) await ViewModel.ImportAsync(path);
    }

    private async void OnExportClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel?.PickExportFile == null) return;
        string? path = await ViewModel.PickExportFile(FormulaWorkshopStore.FileName);
        if (path != null) await ViewModel.ExportAsync(path);
    }

    private async void OnTryClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null || _dialogOpen) return;
        _dialogOpen = true;
        try
        {
            await ShowTryDialogAsync(ViewModel.Cards.Where(c => c.Enabled).Select(c => c.Rule).ToList());
        }
        finally
        {
            _dialogOpen = false;
        }
    }

    // ---------------------------------------------------------------- 第一步：选择类型

    private async Task<FormulaRuleMode?> ShowTypePickerAsync()
    {
        FormulaRuleMode? chosen = null;
        var root = new StackPanel { Spacing = 14, Width = 396 };
        root.Children.Add(new TextBlock
        {
            Text = "选择你想创造的表达方式。",
            Foreground = Brush("TextFillColorSecondaryBrush"),
        });

        ContentDialog? dialog = null;
        void Add(FormulaRuleMode mode, string description, string example)
        {
            var grid = new Grid { ColumnSpacing = 14 };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.Children.Add(IconBox(mode.Glyph(), 42));
            var text = new StackPanel { Spacing = 4, VerticalAlignment = VerticalAlignment.Center };
            text.Children.Add(new TextBlock { Text = mode.Title(), FontWeight = FontWeights.SemiBold });
            text.Children.Add(Caption(description));
            text.Children.Add(Caption(example, "WorkshopPurpleBrush"));
            Grid.SetColumn(text, 1);
            grid.Children.Add(text);
            var chevron = new FontIcon
            {
                Glyph = "",
                FontSize = 12,
                Foreground = Brush("TextFillColorTertiaryBrush"),
                VerticalAlignment = VerticalAlignment.Center,
            };
            Grid.SetColumn(chevron, 2);
            grid.Children.Add(chevron);

            var button = new Button
            {
                Content = grid,
                HorizontalAlignment = HorizontalAlignment.Stretch,
                HorizontalContentAlignment = HorizontalAlignment.Stretch,
                Padding = new Thickness(14),
                CornerRadius = new CornerRadius(12),
                Background = Brush("CardBackgroundFillColorDefaultBrush"),
                BorderBrush = Brush("CardStrokeColorDefaultBrush"),
            };
            AutomationPropertiesHelper.SetName(button, $"{mode.Title()}：{description}");
            button.Click += (_, _) =>
            {
                chosen = mode;
                dialog?.Hide();
            };
            root.Children.Add(button);
        }

        Add(FormulaRuleMode.Inverse, "让任意二字词按你的公式变换。", "二字原词 → 衍生表达");
        Add(FormulaRuleMode.WordSet, "为指定的一组词语套用同一个公式。", "自定义词集 → 衍生表达");
        Add(FormulaRuleMode.Alias, "为自定义文字指定输入拼音。", "指定拼音 → 目标文字");

        dialog = NewDialog("新建规则", root);
        dialog.CloseButtonText = "取消";
        await dialog.ShowAsync();
        return chosen;
    }

    // ---------------------------------------------------------------- 第二步：编辑规则

    private async Task<WorkshopRule?> ShowEditorAsync(FormulaWorkshopViewModel vm, WorkshopRule draft, bool isNew)
    {
        PinyinLookup pinyin = await vm.PinyinAsync();
        Func<string, string> auto = pinyin.Auto;

        var root = new StackPanel { Spacing = 14, Width = 500 };

        // 规则名称
        var nameBox = new TextBox { Text = draft.Name, PlaceholderText = "选填，便于识别", IsTabStop = false };
        AutomationPropertiesHelper.SetName(nameBox, "规则名称");
        root.Children.Add(LabeledRow("规则名称", nameBox));

        Action? changed = null;
        nameBox.TextChanged += (_, _) => { draft.Name = nameBox.Text; changed?.Invoke(); };

        // ---- 指定读音
        TextBox? surfaceBox = null, spellingBox = null;
        // ---- 公式
        StackPanel? tokenPanel = null;
        Func<bool>? refreshPresets = null;
        // ---- 词集
        TextBox? setBox = null;

        if (draft.Mode == FormulaRuleMode.Alias)
        {
            surfaceBox = new TextBox { Text = draft.AliasSurface, PlaceholderText = "输入想要的文字", IsTabStop = false };
            spellingBox = new TextBox { Text = draft.AliasSpelling, PlaceholderText = "输入空格分隔的拼音", IsTabStop = false };
            AutomationPropertiesHelper.SetName(surfaceBox, "输出文字");
            AutomationPropertiesHelper.SetName(spellingBox, "对应拼音");
            surfaceBox.TextChanged += (_, _) => { draft.AliasSurface = surfaceBox.Text; changed?.Invoke(); };
            spellingBox.TextChanged += (_, _) => { draft.AliasSpelling = spellingBox.Text; changed?.Invoke(); };
            var aliasPanel = new StackPanel { Spacing = 10 };
            aliasPanel.Children.Add(LabeledRow("输出文字", surfaceBox));
            var spRow = new StackPanel { Spacing = 4 };
            spRow.Children.Add(LabeledRow("对应拼音", spellingBox));
            var hint = Caption("音节之间使用空格分隔。");
            hint.Margin = new Thickness(68, 0, 0, 0);
            spRow.Children.Add(hint);
            aliasPanel.Children.Add(spRow);
            root.Children.Add(aliasPanel);
        }
        else
        {
            root.Children.Add(BuildFormulaSection(draft, auto, () => changed?.Invoke(), out tokenPanel, out refreshPresets));
            if (draft.Mode == FormulaRuleMode.WordSet)
            {
                var section = new StackPanel { Spacing = 6 };
                section.Children.Add(Label("应用词集"));
                setBox = new TextBox
                {
                    Text = WordSetText.Format(draft.SetEntries, auto),
                    PlaceholderText = "输入词语，空格或换行分隔（自动识别拼音，多音字可在行内词后附拼音）",
                    AcceptsReturn = true,
                    TextWrapping = TextWrapping.Wrap,
                    Height = 72,
                    IsTabStop = false,
                };
                ScrollViewer.SetVerticalScrollBarVisibility(setBox, ScrollBarVisibility.Auto);
                AutomationPropertiesHelper.SetName(setBox, "应用词集");
                setBox.TextChanged += (_, _) =>
                {
                    draft.SetEntries = WordSetText.Parse(setBox.Text, auto);
                    changed?.Invoke();
                };
                section.Children.Add(setBox);
                root.Children.Add(section);
            }
        }

        // ---- 预览条
        var sampleBox = new TextBox
        {
            Width = 100,
            PlaceholderText = draft.Mode == FormulaRuleMode.Inverse ? "输入二字词" : "输入试打词",
            IsTabStop = false,
            VerticalAlignment = VerticalAlignment.Center,
        };
        AutomationPropertiesHelper.SetName(sampleBox, "试看原词");
        var aliasSource = new TextBlock { Foreground = Brush("TextFillColorSecondaryBrush"), VerticalAlignment = VerticalAlignment.Center };
        var surface = new TextBlock
        {
            FontWeight = FontWeights.SemiBold,
            Foreground = Brush("WorkshopPurpleBrush"),
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis,
        };
        var hintText = new TextBlock
        {
            FontSize = 12,
            Foreground = Brush("SystemFillColorCautionBrush"),
            VerticalAlignment = VerticalAlignment.Center,
            TextWrapping = TextWrapping.Wrap,
        };
        var strip = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
        var eye = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 5, VerticalAlignment = VerticalAlignment.Center };
        eye.Children.Add(new FontIcon { Glyph = "", FontSize = 12, Foreground = Brush("WorkshopPurpleBrush") });
        eye.Children.Add(new TextBlock { Text = "预览", FontWeight = FontWeights.Medium, Foreground = Brush("WorkshopPurpleBrush") });
        strip.Children.Add(eye);
        strip.Children.Add(draft.Mode == FormulaRuleMode.Alias ? aliasSource : sampleBox);
        strip.Children.Add(new TextBlock
        {
            Text = "→",
            Foreground = Brush("WorkshopPurpleBrush"),
            Opacity = 0.5,
            VerticalAlignment = VerticalAlignment.Center,
        });
        strip.Children.Add(surface);
        strip.Children.Add(hintText);
        root.Children.Add(new Border
        {
            Background = Brush("WorkshopPreviewStripBrush"),
            CornerRadius = new CornerRadius(8),
            Padding = new Thickness(12, 8, 12, 8),
            MinHeight = 42,
            Child = strip,
        });

        // ---- 保留原词语义
        CheckBox? keep = null;
        TextBlock? semanticCaption = null;
        if (draft.Mode != FormulaRuleMode.Alias)
        {
            var panel = new StackPanel { Spacing = 0 };
            keep = new CheckBox { Content = "保留原词语义", IsChecked = draft.RestoreContext, FontWeight = FontWeights.Medium };
            semanticCaption = Caption("");
            semanticCaption.Margin = new Thickness(28, -4, 0, 0);
            keep.Click += (_, _) => { draft.RestoreContext = keep.IsChecked == true; changed?.Invoke(); };
            panel.Children.Add(keep);
            panel.Children.Add(semanticCaption);
            root.Children.Add(panel);
        }

        // ---- 核心校验反馈
        var diagnostics = new StackPanel { Spacing = 3 };
        root.Children.Add(diagnostics);

        // 标题栏：左“新建/编辑规则”，右侧灰色类型文字
        var title = new Grid();
        title.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        title.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        title.Children.Add(new TextBlock { Text = isNew ? "新建规则" : "编辑规则" });
        var modeText = new TextBlock
        {
            Text = draft.Mode.Title(),
            FontSize = 14,
            FontWeight = FontWeights.Normal,
            Foreground = Brush("TextFillColorSecondaryBrush"),
            VerticalAlignment = VerticalAlignment.Center,
        };
        Grid.SetColumn(modeText, 1);
        title.Children.Add(modeText);

        var dialog = NewDialog(title, new ScrollViewer { Content = root, Padding = new Thickness(0, 0, 4, 0) });
        dialog.PrimaryButtonText = isNew ? "创建规则" : "保存修改";
        dialog.CloseButtonText = "取消";
        dialog.DefaultButton = ContentDialogButton.Primary;
        dialog.IsPrimaryButtonEnabled = false;
        dialog.Resources["ContentDialogMaxWidth"] = 620.0;

        int validationSeq = 0;
        int validatedSeq = 0;

        void RenderPreview()
        {
            FormulaPreview pv = draft.Preview(sampleBox.Text);
            aliasSource.Text = pv.Source;
            bool hasHint = pv.Hint != null;
            surface.Text = pv.Surface;
            surface.Visibility = hasHint ? Visibility.Collapsed : Visibility.Visible;
            hintText.Text = pv.Hint ?? "";
            hintText.Visibility = hasHint ? Visibility.Visible : Visibility.Collapsed;
            if (semanticCaption != null) semanticCaption.Text = draft.SemanticCaption(pv);
        }

        void ShowDiagnostics(FormulaValidationResult res)
        {
            diagnostics.Children.Clear();
            bool errors = res.Errors.Count > 0;
            foreach (FormulaDiagnostic d in errors ? res.Errors : res.Warnings)
            {
                var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
                string brush = errors ? "SystemFillColorCriticalBrush" : "SystemFillColorCautionBrush";
                row.Children.Add(new FontIcon
                {
                    Glyph = errors ? "" : "",
                    FontSize = 12,
                    Foreground = Brush(brush),
                    VerticalAlignment = VerticalAlignment.Top,
                    Margin = new Thickness(0, 2, 0, 0),
                });
                var t = Caption(d.Message, brush);
                t.MaxWidth = 470;
                row.Children.Add(t);
                diagnostics.Children.Add(row);
            }
        }

        async void Validate()
        {
            int seq = ++validationSeq;
            await Task.Delay(120);
            if (seq != validationSeq) return;
            FormulaValidationResult res = await vm.ValidateDraftAsync(draft, isNew);
            if (seq != validationSeq) return;
            validatedSeq = seq;
            dialog.IsPrimaryButtonEnabled = res.Ok;
            ShowDiagnostics(res);
        }

        dialog.PrimaryButtonClick += async (_, args) =>
        {
            if (validatedSeq == validationSeq) return;
            ContentDialogButtonClickDeferral deferral = args.GetDeferral();
            try
            {
                FormulaValidationResult res = await vm.ValidateDraftAsync(draft, isNew);
                if (!res.Ok)
                {
                    args.Cancel = true;
                    dialog.IsPrimaryButtonEnabled = false;
                    ShowDiagnostics(res);
                }
            }
            finally
            {
                deferral.Complete();
            }
        };

        // 校验期间保持按钮原状，等结果回来再改，免得每敲一个字按钮就灭一下又亮。提交时 ApplyAsync 还会再校验一次。
        changed = () =>
        {
            refreshPresets?.Invoke();
            RenderPreview();
            Validate();
        };
        sampleBox.TextChanged += (_, _) => RenderPreview();

        dialog.Opened += (_, _) =>
        {
            foreach (Control c in new Control?[] { nameBox, surfaceBox, spellingBox, setBox, sampleBox }.OfType<Control>())
                c.IsTabStop = true;
        };

        RenderPreview();
        Validate();
        return await dialog.ShowAsync() == ContentDialogResult.Primary ? draft : null;
    }

    /// <summary>构词公式区：预设、可拖动排序的积木画布、+A/+B/固定文字工具栏。</summary>
    private UIElement BuildFormulaSection(
        WorkshopRule draft,
        Func<string, string> auto,
        Action changed,
        out StackPanel tokenPanel,
        out Func<bool> refreshPresets)
    {
        var section = new StackPanel { Spacing = 8 };

        // 标题行 + 预设
        var header = new Grid();
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        header.Children.Add(Label("构词公式"));
        var presets = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 5 };
        Grid.SetColumn(presets, 1);
        header.Children.Add(presets);
        section.Children.Add(header);

        var panel = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
        tokenPanel = panel;
        var placeholder = new TextBlock
        {
            Text = "点击下方 + A、+ B 或插入固定文字拼装公式",
            Foreground = Brush("TextFillColorTertiaryBrush"),
            VerticalAlignment = VerticalAlignment.Center,
        };
        FormulaToken? dragging = null;

        var presetButtons = new List<(Button Button, string Label)>();
        bool RefreshPresetStyles()
        {
            foreach (var (b, label) in presetButtons)
            {
                bool active = draft.FormulaDisplay == label;
                b.Foreground = Brush(active ? "WorkshopPurpleBrush" : "TextFillColorSecondaryBrush");
                b.Background = Brush(active ? "WorkshopPurpleSoftBrush" : "WorkshopNeutralChipBrush");
                b.FontWeight = active ? FontWeights.Medium : FontWeights.Normal;
            }
            return true;
        }
        refreshPresets = RefreshPresetStyles;

        void RenderTokens()
        {
            panel.Children.Clear();
            if (draft.Tokens.Count == 0)
            {
                panel.Children.Add(placeholder);
                return;
            }
            foreach (FormulaToken tok in draft.Tokens)
                panel.Children.Add(TokenChip(tok));
        }

        void Mutate(Action act)
        {
            act();
            RenderTokens();
            changed();
        }

        UIElement TokenChip(FormulaToken tok)
        {
            (string bg, string fg) = tok.Kind switch
            {
                FormulaTokenKind.Var1 => ("WorkshopPurpleStrongBrush", "WorkshopPurpleBrush"),
                FormulaTokenKind.Var2 => ("WorkshopBlueSoftBrush", "WorkshopBlueBrush"),
                _ => ("WorkshopNeutralChipBrush", "TextFillColorPrimaryBrush"),
            };
            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 5 };
            row.Children.Add(new TextBlock
            {
                Text = tok.ShortText,
                FontSize = 13.5,
                FontWeight = FontWeights.SemiBold,
                Foreground = Brush(fg),
                VerticalAlignment = VerticalAlignment.Center,
            });
            var remove = new Button
            {
                Padding = new Thickness(2),
                MinWidth = 0,
                MinHeight = 0,
                Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
                BorderThickness = new Thickness(0),
                VerticalAlignment = VerticalAlignment.Center,
                Content = new FontIcon { Glyph = "", FontSize = 8.5, Foreground = Brush(fg), Opacity = 0.65 },
            };
            AutomationPropertiesHelper.SetName(remove, $"移除 {tok.ShortText}");
            remove.Click += (_, _) => Mutate(() => draft.Tokens.RemoveAll(t => t.Id == tok.Id));
            row.Children.Add(remove);

            var chip = new Border
            {
                Background = Brush(bg),
                CornerRadius = new CornerRadius(7),
                Padding = new Thickness(9, 3, 5, 3),
                Child = row,
                CanDrag = true,
                AllowDrop = true,
            };
            ToolTipService.SetToolTip(chip, "拖动调整顺序");
            chip.DragStarting += (_, args) =>
            {
                dragging = tok;
                args.Data.SetText(tok.Id.ToString());
                args.Data.RequestedOperation = DataPackageOperation.Move;
            };
            chip.DragOver += (_, args) =>
            {
                if (dragging != null && dragging.Id != tok.Id)
                {
                    args.AcceptedOperation = DataPackageOperation.Move;
                    args.DragUIOverride.IsCaptionVisible = false;
                    args.DragUIOverride.IsGlyphVisible = false;
                }
            };
            chip.Drop += (_, _) =>
            {
                FormulaToken? src = dragging;
                dragging = null;
                if (src == null || src.Id == tok.Id) return;
                int from = draft.Tokens.FindIndex(t => t.Id == src.Id);
                int to = draft.Tokens.FindIndex(t => t.Id == tok.Id);
                if (from < 0 || to < 0) return;
                Mutate(() =>
                {
                    draft.Tokens.RemoveAt(from);
                    draft.Tokens.Insert(to, src);
                });
            };
            chip.DropCompleted += (_, _) => dragging = null;
            return chip;
        }

        void AddPreset(string label, Func<List<FormulaToken>> make)
        {
            var b = new Button
            {
                Content = label,
                FontSize = 12,
                Padding = new Thickness(8, 3, 8, 3),
                MinHeight = 0,
                CornerRadius = new CornerRadius(6),
                BorderThickness = new Thickness(0),
            };
            b.Click += (_, _) => Mutate(() => draft.Tokens = make());
            presets.Children.Add(b);
            presetButtons.Add((b, label));
        }
        AddPreset("AA又BB", WorkshopRule.AAYouBB);
        AddPreset("AABB", WorkshopRule.AABB);
        AddPreset("A里AB", WorkshopRule.ALiAB);
        AddPreset("A不AB", WorkshopRule.ABuAB);
        RefreshPresetStyles();

        var canvas = new Border
        {
            MinHeight = 42,
            CornerRadius = new CornerRadius(8),
            BorderThickness = new Thickness(1),
            BorderBrush = Brush("CardStrokeColorDefaultBrush"),
            Background = Brush("SubtleFillColorSecondaryBrush"),
            Padding = new Thickness(10, 7, 10, 7),
            Child = new ScrollViewer
            {
                Content = panel,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Auto,
                HorizontalScrollMode = ScrollMode.Auto,
                VerticalScrollBarVisibility = ScrollBarVisibility.Disabled,
                VerticalScrollMode = ScrollMode.Disabled,
            },
        };
        section.Children.Add(canvas);

        // 插入工具栏
        var tools = new Grid { ColumnSpacing = 7 };
        tools.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        tools.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        tools.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        tools.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(84) });
        tools.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        Button VarButton(string text, string fg, string bg, Func<FormulaToken> make)
        {
            var b = new Button
            {
                Content = text,
                FontWeight = FontWeights.SemiBold,
                Foreground = Brush(fg),
                Background = Brush(bg),
                BorderThickness = new Thickness(0),
                CornerRadius = new CornerRadius(6),
                Padding = new Thickness(9, 4, 9, 4),
                VerticalAlignment = VerticalAlignment.Center,
            };
            b.Click += (_, _) => Mutate(() => draft.Tokens.Add(make()));
            return b;
        }
        Button addA = VarButton("+ A", "WorkshopPurpleBrush", "WorkshopPurpleSoftBrush", FormulaToken.A);
        Button addB = VarButton("+ B", "WorkshopBlueBrush", "WorkshopBlueSoftBrush", FormulaToken.B);
        var litText = new TextBox { PlaceholderText = "固定文字", IsTabStop = false };
        var litPinyin = new TextBox { PlaceholderText = "读音", IsTabStop = false };
        AutomationPropertiesHelper.SetName(litText, "固定文字");
        AutomationPropertiesHelper.SetName(litPinyin, "固定文字的读音");
        var insert = new Button { Content = "插入", IsEnabled = false, VerticalAlignment = VerticalAlignment.Center };
        bool manualPinyin = false;

        void UpdateInsert()
        {
            insert.IsEnabled = litText.Text.Trim().Length > 0 &&
                               (litPinyin.Text.Trim().Length > 0 || auto(litText.Text).Length > 0);
        }
        litText.TextChanged += (_, _) =>
        {
            if (litText.Text.Trim().Length == 0)
            {
                manualPinyin = false;
                litPinyin.Text = "";
            }
            else if (!manualPinyin)
            {
                litPinyin.Text = auto(litText.Text);
            }
            UpdateInsert();
        };
        litPinyin.TextChanged += (_, _) =>
        {
            string a = auto(litText.Text);
            if (litPinyin.Text != a && litPinyin.Text.Length > 0) manualPinyin = true;
            UpdateInsert();
        };
        insert.Click += (_, _) =>
        {
            string t = litText.Text.Trim(), p = litPinyin.Text.Trim();
            string finalPinyin = p.Length == 0 ? auto(t) : p;
            if (t.Length == 0 || finalPinyin.Length == 0) return;
            Mutate(() => draft.Tokens.Add(FormulaToken.Lit(t, finalPinyin)));
            manualPinyin = false;
            litText.Text = "";
            litPinyin.Text = "";
        };

        tools.Children.Add(addA);
        Grid.SetColumn(addB, 1);
        tools.Children.Add(addB);
        Grid.SetColumn(litText, 2);
        tools.Children.Add(litText);
        Grid.SetColumn(litPinyin, 3);
        tools.Children.Add(litPinyin);
        Grid.SetColumn(insert, 4);
        tools.Children.Add(insert);
        section.Children.Add(tools);

        section.Children.Add(Caption("A、B 分别代表原词的第一、第二个字，支持拖动排序。"));

        RenderTokens();
        litText.Loaded += (_, _) => { litText.IsTabStop = true; litPinyin.IsTabStop = true; };
        return section;
    }

    // ---------------------------------------------------------------- 试用规则

    private async Task ShowTryDialogAsync(IReadOnlyList<WorkshopRule> rules)
    {
        var root = new StackPanel { Spacing = 16, Width = 376 };
        root.Children.Add(new TextBlock
        {
            Text = "切换到 Suzu 输入法后，直接在下方输入框里试打你配置的拼音。",
            TextWrapping = TextWrapping.Wrap,
            Foreground = Brush("TextFillColorSecondaryBrush"),
        });
        var input = new TextBox { PlaceholderText = "在这里试打拼音…", FontSize = 20, IsTabStop = false };
        AutomationPropertiesHelper.SetName(input, "试打输入框");
        root.Children.Add(input);

        if (rules.Count > 0)
        {
            var list = new StackPanel { Spacing = 6 };
            list.Children.Add(new TextBlock
            {
                Text = "当前已启用规则",
                FontSize = 12,
                FontWeight = FontWeights.Medium,
                Foreground = Brush("TextFillColorSecondaryBrush"),
            });
            foreach (WorkshopRule r in rules)
            {
                var row = new Grid();
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                row.Children.Add(new TextBlock { Text = r.DisplayTitle, FontWeight = FontWeights.Medium, TextTrimming = TextTrimming.CharacterEllipsis });
                var f = new TextBlock { Text = r.FormulaDisplay, FontWeight = FontWeights.SemiBold, Foreground = Brush("WorkshopPurpleBrush") };
                Grid.SetColumn(f, 1);
                row.Children.Add(f);
                list.Children.Add(row);
            }
            root.Children.Add(new Border
            {
                Background = Brush("WorkshopPreviewCardBrush"),
                CornerRadius = new CornerRadius(10),
                Padding = new Thickness(12),
                Child = list,
            });
        }

        var dialog = NewDialog("试用规则", root);
        dialog.PrimaryButtonText = "完成";
        dialog.DefaultButton = ContentDialogButton.Primary;
        // 打开后直接把焦点给输入框，用户切到 Suzu 就能试打
        dialog.Opened += (_, _) =>
        {
            input.IsTabStop = true;
            input.Focus(FocusState.Programmatic);
        };
        await dialog.ShowAsync();
    }
}
