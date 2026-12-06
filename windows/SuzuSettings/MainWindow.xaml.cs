using System.Diagnostics;
using System.Text.Json;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.Graphics;
using Windows.Storage.Pickers;
using WinRT.Interop;

namespace SuzuSettings;

public sealed partial class MainWindow : Window
{
    private sealed class SettingFieldMeta
    {
        public string Group { get; init; } = "";
        public string Path { get; init; } = "";
        public string Type { get; init; } = "bool";
        public double Min { get; init; }
        public double Max { get; init; }
        public double Step { get; init; } = 1;
        public string Label { get; init; } = "";
        public string Help { get; init; } = "";
        public bool Safe { get; init; }
    }

    private sealed class FieldBinding
    {
        public SettingFieldMeta Meta { get; init; } = new();
        public Control InputControl { get; init; } = null!;
        public TextBlock ErrorText { get; init; } = null!;
    }

    private readonly List<FieldBinding> _featureBindings = new();
    private readonly List<FieldBinding> _aiBindings = new();
    private bool _suppressEvents;
    private string _userDir = "";
    private string _logsDir = "";

    public MainWindow()
    {
        InitializeComponent();

        // 原生 Windows 11 Mica 材质与沉浸式标题栏
        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);

        ConfigureWindowSize();

        // 自动预填常见小狼毫目录（仅作为只读源目录建议）
        string defaultWeasel = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Rime");
        MigrationSourceBox.Text = defaultWeasel;

        NavView.SelectedItem = NavAppearance;
        UpdateAppearancePreview();

        Activated += OnFirstActivated;
    }

    private bool _initialized;

    private async void OnFirstActivated(object sender, WindowActivatedEventArgs args)
    {
        if (_initialized) return;
        _initialized = true;
        await RefreshAllAsync();
    }

    private void ConfigureWindowSize()
    {
        try
        {
            IntPtr hwnd = WindowNative.GetWindowHandle(this);
            WindowId windowId = Win32Interop.GetWindowIdFromWindow(hwnd);
            AppWindow appWindow = AppWindow.GetFromWindowId(windowId);
            appWindow.Resize(new SizeInt32(980, 700));
        }
        catch
        {
            // 非致命，保留系统默认尺寸
        }
    }

    private void SetBusy(bool busy)
    {
        BusyRing.IsActive = busy;
        BusyRing.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
        RefreshBtn.IsEnabled = !busy;
    }

    private void ShowFeedback(InfoBarSeverity severity, string title, string message)
    {
        FeedbackBar.Severity = severity;
        FeedbackBar.Title = title;
        FeedbackBar.Message = message;
        FeedbackBar.IsOpen = true;
    }

    private void OnNavSelectionChanged(NavigationView sender, NavigationViewSelectionChangedEventArgs args)
    {
        if (args.SelectedItem is not NavigationViewItem item) return;
        string tag = item.Tag?.ToString() ?? "appearance";

        PageAppearance.Visibility = tag == "appearance" ? Visibility.Visible : Visibility.Collapsed;
        PageFeatures.Visibility = tag == "features" ? Visibility.Visible : Visibility.Collapsed;
        PageAi.Visibility = tag == "ai" ? Visibility.Visible : Visibility.Collapsed;
        PageModels.Visibility = tag == "models" ? Visibility.Visible : Visibility.Collapsed;
        PageMigration.Visibility = tag == "migration" ? Visibility.Visible : Visibility.Collapsed;
        PageStatus.Visibility = tag == "status" ? Visibility.Visible : Visibility.Collapsed;

        (PageTitleText.Text, PageSubtitleText.Text) = tag switch
        {
            "appearance" => ("外观", "调整候选栏的排版方向、字号与显示密度，上方卡片实时预览效果。"),
            "features" => ("输入功能", "开关输入时的辅助体验。保存后自动重新部署生效。"),
            "ai" => ("AI 与排序", "调整本地 AI 重排与个人习惯权重。保存后重新部署生效。"),
            "models" => ("模型管理", "管理本地量化排序模型与词表，安装前自动校验 SHA-256。"),
            "migration" => ("从小狼毫迁移", "只读复制用户词库、自定义配置与模型，绝不改动原有小狼毫数据。"),
            "status" => ("状态与诊断", "查看 SuzuServer 运行状态、数据目录与手动维护操作。"),
            _ => ("设置", ""),
        };
    }

    private async void OnRefreshClicked(object sender, RoutedEventArgs e)
    {
        await RefreshAllAsync();
    }

    private async Task RefreshAllAsync()
    {
        SetBusy(true);
        try
        {
            ControlInvokeReply statusReply = await ControlClient.InvokeAsync(
                Program.CustomControlPipe, "status.get");

            if (statusReply.Status != ControlStatus.Ok)
            {
                ConnectionBadgeText.Text = "服务未连接";
                ShowFeedback(
                    InfoBarSeverity.Warning,
                    "无法连接到 SuzuServer",
                    $"控制通道返回 {statusReply.Status}。请确认 SuzuServer 正在运行后点击右上角“刷新”。");
                return;
            }

            ApplyStatusJson(statusReply.ResultJson ?? "{}");

            await LoadAppearanceAsync();
            await LoadSettingsSchemaAndValuesAsync();
            await LoadModelsAsync();
        }
        finally
        {
            SetBusy(false);
        }
    }

    private void ApplyStatusJson(string json)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            JsonElement root = doc.RootElement;
            string instanceId = root.TryGetProperty("instance_id", out var v1) ? v1.GetString() ?? "—" : "—";
            string role = root.TryGetProperty("role", out var v2) ? v2.GetString() ?? "writer" : "writer";
            bool coreReady = root.TryGetProperty("core_ready", out var v3) && v3.GetBoolean();
            int deployState = root.TryGetProperty("deploy_state", out var v4) ? v4.GetInt32() : -1;
            int aiState = root.TryGetProperty("ai_state", out var v5) ? v5.GetInt32() : 0;

            _userDir = root.TryGetProperty("user_dir", out var vu) ? vu.GetString() ?? "" : "";
            _logsDir = root.TryGetProperty("logs_dir", out var vl) ? vl.GetString() ?? "" : "";
            string sharedDir = root.TryGetProperty("shared_dir", out var vs) ? vs.GetString() ?? "" : "";
            string modelsDir = root.TryGetProperty("models_dir", out var vm) ? vm.GetString() ?? "" : "";

            ConnectionBadgeText.Text = role == "writer" ? "服务在线" : "只读会话";

            StatusInstanceText.Text = instanceId;
            StatusRoleText.Text = role == "writer" ? "主写入实例（可保存设置与词库）" : "只读实例（多会话隔离）";
            StatusCoreText.Text = coreReady ? "已就绪" : "未加载（等待核心库）";
            StatusDeployText.Text = deployState switch
            {
                0 => "空闲（已就绪）",
                1 => "正在部署…",
                2 => "上次部署失败（已回退上一版配置）",
                _ => "未知",
            };

            string aiLabel = aiState switch
            {
                0 => "已关闭",
                1 => "未安装模型",
                2 => "加载模型中…",
                3 => "运行正常",
                4 => "已触发保护熔断（按纯 Rime 运行）",
                5 => "系统繁忙，暂缓推理",
                _ => $"状态 {aiState}",
            };
            StatusAiText.Text = aiLabel;
            AiStatusSummaryText.Text = $"当前本地 AI 状态：{aiLabel}。全程本地离线推理，不上传输入内容。";

            _suppressEvents = true;
            AiEnableToggle.IsOn = aiState != 0;
            ResetBreakerBtn.Visibility = aiState == 4 ? Visibility.Visible : Visibility.Collapsed;
            _suppressEvents = false;

            StatusDirsText.Text =
                $"用户目录：{_userDir}\n模型目录：{modelsDir}\n共享资源：{sharedDir}\n日志目录：{_logsDir}";
        }
        catch
        {
            ConnectionBadgeText.Text = "状态解析异常";
        }
    }

    // ------------------------------------------------------------------ 外观页

    private async Task LoadAppearanceAsync()
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(
            Program.CustomControlPipe, "appearance.read");
        if (reply.Status != ControlStatus.Ok || string.IsNullOrEmpty(reply.ResultJson)) return;

        try
        {
            using JsonDocument doc = JsonDocument.Parse(reply.ResultJson);
            JsonElement root = doc.RootElement;
            _suppressEvents = true;

            string layout = root.TryGetProperty("layout", out var vl) ? vl.GetString() ?? "horizontal" : "horizontal";
            AppearanceLayoutBox.SelectedIndex = layout == "vertical" ? 1 : 0;

            double fontSize = root.TryGetProperty("font_size", out var vf) ? vf.GetDouble() : 16;
            AppearanceFontSlider.Value = Math.Clamp(fontSize, 12, 24);
            AppearanceFontValueText.Text = $"{(int)AppearanceFontSlider.Value} pt";

            double pageSize = root.TryGetProperty("page_size", out var vp) ? vp.GetDouble() : 5;
            AppearancePageSizeBox.Value = Math.Clamp(pageSize, 3, 9);

            bool showComment = !root.TryGetProperty("show_comment", out var vc) || vc.GetBoolean();
            AppearanceCommentToggle.IsOn = showComment;

            string theme = root.TryGetProperty("theme", out var vt) ? vt.GetString() ?? "system" : "system";
            AppearanceThemeBox.SelectedIndex = theme switch
            {
                "light" => 1,
                "dark" => 2,
                _ => 0,
            };

            _suppressEvents = false;
            UpdateAppearancePreview();
        }
        catch
        {
            _suppressEvents = false;
        }
    }

    private void OnAppearanceControlChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!_suppressEvents) UpdateAppearancePreview();
    }

    private void OnAppearanceSliderChanged(object sender, Microsoft.UI.Xaml.Controls.Primitives.RangeBaseValueChangedEventArgs e)
    {
        if (AppearanceFontValueText != null)
        {
            AppearanceFontValueText.Text = $"{(int)e.NewValue} pt";
        }
        if (!_suppressEvents) UpdateAppearancePreview();
    }

    private void OnAppearanceNumberChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
    {
        if (!_suppressEvents) UpdateAppearancePreview();
    }

    private void OnAppearanceToggled(object sender, RoutedEventArgs e)
    {
        if (!_suppressEvents) UpdateAppearancePreview();
    }

    private void UpdateAppearancePreview()
    {
        if (PreviewCandidatesPanel == null) return;

        bool vertical = AppearanceLayoutBox.SelectedIndex == 1;
        double fontSize = AppearanceFontSlider.Value;
        int count = (int)Math.Clamp(double.IsNaN(AppearancePageSizeBox.Value) ? 5 : AppearancePageSizeBox.Value, 3, 9);
        bool showComment = AppearanceCommentToggle.IsOn;

        PreviewCandidatesPanel.Orientation = vertical ? Orientation.Vertical : Orientation.Horizontal;
        PreviewCandidatesPanel.Spacing = vertical ? 6 : 14;
        PreviewCandidatesPanel.Children.Clear();

        string[] words = { "你好世界", "你好", "拟好", "泥嚎", "你豪", "妮好", "霓虹", "逆行", "泥河" };
        string[] comments = { "AI 首选", "常用", "", "", "", "", "", "", "" };

        for (int i = 0; i < count && i < words.Length; i++)
        {
            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
            row.Children.Add(new TextBlock
            {
                Text = $"{i + 1}.",
                FontSize = Math.Max(11, fontSize - 2),
                VerticalAlignment = VerticalAlignment.Center,
                Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            });
            row.Children.Add(new TextBlock
            {
                Text = words[i],
                FontSize = fontSize,
                FontWeight = i == 0 ? Microsoft.UI.Text.FontWeights.SemiBold : Microsoft.UI.Text.FontWeights.Normal,
                VerticalAlignment = VerticalAlignment.Center,
                Foreground = i == 0
                    ? (Brush)Application.Current.Resources["AccentTextFillColorPrimaryBrush"]
                    : (Brush)Application.Current.Resources["TextFillColorPrimaryBrush"],
            });
            if (showComment && !string.IsNullOrEmpty(comments[i]))
            {
                row.Children.Add(new TextBlock
                {
                    Text = comments[i],
                    FontSize = Math.Max(10, fontSize - 4),
                    VerticalAlignment = VerticalAlignment.Center,
                    Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
                });
            }
            PreviewCandidatesPanel.Children.Add(row);
        }
    }

    private async void OnSaveAppearanceClicked(object sender, RoutedEventArgs e)
    {
        SetBusy(true);
        try
        {
            string layout = AppearanceLayoutBox.SelectedIndex == 1 ? "vertical" : "horizontal";
            int fontSize = (int)AppearanceFontSlider.Value;
            int pageSize = (int)Math.Clamp(double.IsNaN(AppearancePageSizeBox.Value) ? 5 : AppearancePageSizeBox.Value, 3, 9);
            bool showComment = AppearanceCommentToggle.IsOn;
            string theme = AppearanceThemeBox.SelectedIndex switch
            {
                1 => "light",
                2 => "dark",
                _ => "system",
            };

            string payload = JsonSerializer.Serialize(new
            {
                layout,
                font_size = fontSize,
                page_size = pageSize,
                show_comment = showComment,
                theme,
            });

            ControlInvokeReply reply = await ControlClient.InvokeAsync(
                Program.CustomControlPipe, "appearance.write", payload);
            if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0)
            {
                ShowFeedback(InfoBarSeverity.Success, "外观设置已保存", "候选栏外观参数已由服务端安全落盘。");
            }
            else
            {
                ShowFeedback(InfoBarSeverity.Error, "保存外观失败", reply.ResultJson ?? reply.ErrorDetail ?? reply.Status.ToString());
            }
        }
        finally
        {
            SetBusy(false);
        }
    }

    // ------------------------------------------------------------------ 共享设置（输入功能 + AI 排序）

    private async Task LoadSettingsSchemaAndValuesAsync()
    {
        ControlInvokeReply descReply = await ControlClient.InvokeAsync(
            Program.CustomControlPipe, "settings.describe");
        ControlInvokeReply valReply = await ControlClient.InvokeAsync(
            Program.CustomControlPipe, "settings.read");

        if (descReply.Status != ControlStatus.Ok || descReply.ActionStatus != 0 ||
            string.IsNullOrEmpty(descReply.ResultJson))
        {
            return;
        }

        var values = new Dictionary<string, JsonElement>();
        if (valReply.Status == ControlStatus.Ok && valReply.ActionStatus == 0 &&
            !string.IsNullOrEmpty(valReply.ResultJson))
        {
            try
            {
                using JsonDocument vdoc = JsonDocument.Parse(valReply.ResultJson);
                foreach (JsonProperty prop in vdoc.RootElement.EnumerateObject())
                {
                    values[prop.Name] = prop.Value.Clone();
                }
            }
            catch
            {
                // 忽略异常，回落到字段默认值
            }
        }

        var fields = new List<SettingFieldMeta>();
        try
        {
            using JsonDocument ddoc = JsonDocument.Parse(descReply.ResultJson);
            JsonElement arr = ddoc.RootElement.ValueKind == JsonValueKind.Array
                ? ddoc.RootElement
                : ddoc.RootElement.TryGetProperty("fields", out var f) ? f : default;

            if (arr.ValueKind == JsonValueKind.Array)
            {
                foreach (JsonElement item in arr.EnumerateArray())
                {
                    fields.Add(new SettingFieldMeta
                    {
                        Group = item.TryGetProperty("group", out var g) ? g.GetString() ?? "" : "",
                        Path = item.TryGetProperty("path", out var p) ? p.GetString() ?? "" : "",
                        Type = item.TryGetProperty("type", out var t) ? t.GetString() ?? "bool" : "bool",
                        Min = item.TryGetProperty("min", out var mn) ? mn.GetDouble() : 0,
                        Max = item.TryGetProperty("max", out var mx) ? mx.GetDouble() : 100,
                        Step = item.TryGetProperty("step", out var st) ? st.GetDouble() : 1,
                        Label = item.TryGetProperty("label", out var lb) ? lb.GetString() ?? "" : "",
                        Help = item.TryGetProperty("help", out var hp) ? hp.GetString() ?? "" : "",
                        Safe = item.TryGetProperty("safe", out var sf) && sf.GetBoolean(),
                    });
                }
            }
        }
        catch
        {
            return;
        }

        BuildDynamicSettingsSection(FeaturesContainer, _featureBindings, fields.Where(f => f.Safe), values);
        BuildDynamicSettingsSection(AiParamsContainer, _aiBindings, fields.Where(f => !f.Safe), values);
    }

    private void BuildDynamicSettingsSection(
        StackPanel container,
        List<FieldBinding> bindings,
        IEnumerable<SettingFieldMeta> fields,
        Dictionary<string, JsonElement> values)
    {
        container.Children.Clear();
        bindings.Clear();

        string? lastGroup = null;
        foreach (SettingFieldMeta field in fields)
        {
            if (field.Group != lastGroup && !string.IsNullOrEmpty(field.Group))
            {
                var header = new TextBlock
                {
                    Text = field.Group,
                    Style = (Style)Application.Current.Resources["SectionTitleStyle"],
                };
                AutomationProperties.SetHeadingLevel(header, AutomationHeadingLevel.Level2);
                container.Children.Add(header);
                lastGroup = field.Group;
            }

            var card = new Border { Style = (Style)Application.Current.Resources["SettingsCardStyle"] };
            var outer = new StackPanel { Spacing = 6 };
            var grid = new Grid { ColumnSpacing = 16 };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            var labelStack = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            labelStack.Children.Add(new TextBlock
            {
                Text = field.Label,
                Style = (Style)Application.Current.Resources["CardTitleStyle"],
            });
            if (!string.IsNullOrEmpty(field.Help))
            {
                labelStack.Children.Add(new TextBlock
                {
                    Text = field.Help,
                    Style = (Style)Application.Current.Resources["CardDescriptionStyle"],
                });
            }
            Grid.SetColumn(labelStack, 0);
            grid.Children.Add(labelStack);

            Control inputControl;
            if (field.Type == "bool")
            {
                bool cur = values.TryGetValue(field.Path, out var v) && v.ValueKind == JsonValueKind.True;
                var toggle = new ToggleSwitch
                {
                    IsOn = cur,
                    OnContent = "开启",
                    OffContent = "关闭",
                    VerticalAlignment = VerticalAlignment.Center,
                };
                AutomationProperties.SetName(toggle, field.Label);
                inputControl = toggle;
            }
            else
            {
                double cur = values.TryGetValue(field.Path, out var v) && v.ValueKind == JsonValueKind.Number
                    ? v.GetDouble()
                    : field.Min;
                var nb = new NumberBox
                {
                    Minimum = field.Min,
                    Maximum = field.Max,
                    SmallChange = field.Step > 0 ? field.Step : 1,
                    Value = cur,
                    SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Inline,
                    Width = 140,
                    VerticalAlignment = VerticalAlignment.Center,
                };
                AutomationProperties.SetName(nb, field.Label);
                inputControl = nb;
            }

            Grid.SetColumn(inputControl, 1);
            grid.Children.Add(inputControl);
            outer.Children.Add(grid);

            var errorText = new TextBlock
            {
                FontSize = 12,
                Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"],
                Visibility = Visibility.Collapsed,
                TextWrapping = TextWrapping.Wrap,
            };
            outer.Children.Add(errorText);

            card.Child = outer;
            container.Children.Add(card);
            bindings.Add(new FieldBinding { Meta = field, InputControl = inputControl, ErrorText = errorText });
        }
    }

    private async Task SaveSettingsBindingsAsync(List<FieldBinding> bindings)
    {
        SetBusy(true);
        try
        {
            foreach (var b in bindings)
            {
                b.ErrorText.Visibility = Visibility.Collapsed;
                b.ErrorText.Text = "";
            }

            var changes = new Dictionary<string, object?>();
            foreach (var b in bindings)
            {
                if (b.InputControl is ToggleSwitch ts)
                {
                    changes[b.Meta.Path] = ts.IsOn;
                }
                else if (b.InputControl is NumberBox nb)
                {
                    if (double.IsNaN(nb.Value))
                    {
                        b.ErrorText.Text = "请输入有效数值";
                        b.ErrorText.Visibility = Visibility.Visible;
                        ShowFeedback(InfoBarSeverity.Error, "参数校验未通过", "请修正标红项后再保存，已保留你当前的输入。");
                        return;
                    }
                    changes[b.Meta.Path] = b.Meta.Type == "int" ? (long)Math.Round(nb.Value) : nb.Value;
                }
            }

            string payload = JsonSerializer.Serialize(changes);
            ControlInvokeReply reply = await ControlClient.InvokeAsync(
                Program.CustomControlPipe, "settings.write", payload);

            if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0)
            {
                await ControlClient.InvokeAsync(Program.CustomControlPipe, "core.deploy");
                ShowFeedback(InfoBarSeverity.Success, "设置已保存并开始重新部署", "新参数将在几秒内部署完成后生效。");
                return;
            }

            // 校验失败时保留用户输入，逐项在对应字段下显示错误
            if (!string.IsNullOrEmpty(reply.ResultJson))
            {
                try
                {
                    using JsonDocument edoc = JsonDocument.Parse(reply.ResultJson);
                    foreach (var b in bindings)
                    {
                        if (edoc.RootElement.TryGetProperty(b.Meta.Path, out var errEl))
                        {
                            b.ErrorText.Text = errEl.GetString() ?? "校验未通过";
                            b.ErrorText.Visibility = Visibility.Visible;
                        }
                    }
                }
                catch { }
            }

            ShowFeedback(
                InfoBarSeverity.Error,
                "保存设置未通过",
                "请检查下方标红的字段提示，你刚才输入的内容已完整保留。");
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async void OnSaveFeaturesClicked(object sender, RoutedEventArgs e)
    {
        await SaveSettingsBindingsAsync(_featureBindings);
    }

    private async void OnSaveAiParamsClicked(object sender, RoutedEventArgs e)
    {
        await SaveSettingsBindingsAsync(_aiBindings);
    }

    private async void OnAiEnableToggled(object sender, RoutedEventArgs e)
    {
        if (_suppressEvents) return;
        string payload = JsonSerializer.Serialize(new { enabled = AiEnableToggle.IsOn });
        ControlInvokeReply reply = await ControlClient.InvokeAsync(
            Program.CustomControlPipe, "ai.set_enabled", payload);
        if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0)
        {
            ShowFeedback(InfoBarSeverity.Success, "AI 开关已更新", AiEnableToggle.IsOn ? "已启用本地 AI 重排。" : "已关闭本地 AI 重排，当前按纯 Rime 运行。");
        }
        else
        {
            ShowFeedback(InfoBarSeverity.Warning, "AI 状态更新失败", reply.ResultJson ?? reply.Status.ToString());
        }
    }

    private async void OnResetBreakerClicked(object sender, RoutedEventArgs e)
    {
        SetBusy(true);
        try
        {
            ControlInvokeReply reply = await ControlClient.InvokeAsync(
                Program.CustomControlPipe, "ai.reset_breaker");
            if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0)
            {
                ShowFeedback(InfoBarSeverity.Success, "已解除 AI 熔断", "计数已清零，模型将在下次输入时重新启用。");
                await RefreshAllAsync();
            }
            else
            {
                ShowFeedback(InfoBarSeverity.Error, "解除熔断失败", reply.ResultJson ?? reply.Status.ToString());
            }
        }
        finally
        {
            SetBusy(false);
        }
    }

    // ------------------------------------------------------------------ 模型管理页

    private async Task LoadModelsAsync()
    {
        ModelsContainer.Children.Clear();
        ControlInvokeReply reply = await ControlClient.InvokeAsync(
            Program.CustomControlPipe, "models.list");

        if (reply.Status != ControlStatus.Ok || reply.ActionStatus != 0 || string.IsNullOrEmpty(reply.ResultJson))
        {
            ModelsContainer.Children.Add(new TextBlock
            {
                Text = "暂未读取到模型名录（请确认安装目录 share/models.json 存在且服务已就绪）。",
                Style = (Style)Application.Current.Resources["CardDescriptionStyle"],
            });
            return;
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(reply.ResultJson);
            if (!doc.RootElement.TryGetProperty("models", out var arr) || arr.ValueKind != JsonValueKind.Array)
            {
                return;
            }

            foreach (JsonElement item in arr.EnumerateArray())
            {
                string id = item.GetProperty("id").GetString() ?? "";
                string title = item.GetProperty("title").GetString() ?? id;
                string file = item.GetProperty("file").GetString() ?? "";
                long sizeBytes = item.TryGetProperty("size", out var sz) ? sz.GetInt64() : 0;
                bool installed = item.TryGetProperty("installed", out var ins) && ins.GetBoolean();
                bool active = item.TryGetProperty("active", out var act) && act.GetBoolean();
                string sizeMb = $"{sizeBytes / (1024.0 * 1024.0):F1} MB";

                var card = new Border { Style = (Style)Application.Current.Resources["SettingsCardStyle"] };
                var grid = new Grid { ColumnSpacing = 16 };
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

                var info = new StackPanel { Spacing = 4 };
                var titleRow = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
                titleRow.Children.Add(new TextBlock { Text = title, Style = (Style)Application.Current.Resources["CardTitleStyle"] });
                titleRow.Children.Add(new Border
                {
                    Padding = new Thickness(8, 2, 8, 2),
                    CornerRadius = new CornerRadius(10),
                    Background = (Brush)Application.Current.Resources["SubtleFillColorSecondaryBrush"],
                    Child = new TextBlock
                    {
                        Text = active ? "使用中" : (installed ? "已安装" : "未安装"),
                        FontSize = 11,
                        Foreground = active
                            ? (Brush)Application.Current.Resources["AccentTextFillColorPrimaryBrush"]
                            : (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
                    },
                });
                info.Children.Add(titleRow);
                info.Children.Add(new TextBlock
                {
                    Text = $"标识：{id}  ·  文件：{file}  ·  体积：{sizeMb}",
                    Style = (Style)Application.Current.Resources["CardDescriptionStyle"],
                });
                Grid.SetColumn(info, 0);
                grid.Children.Add(info);

                var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, VerticalAlignment = VerticalAlignment.Center };
                var installBtn = new Button { Content = installed ? "重新校验安装" : "从本地文件安装" };
                installBtn.Click += async (_, _) => await InstallModelFromFileAsync(id, title);
                actions.Children.Add(installBtn);

                if (installed && !active)
                {
                    var activateBtn = new Button
                    {
                        Content = "切换使用",
                        Style = (Style)Application.Current.Resources["AccentButtonStyle"],
                    };
                    activateBtn.Click += async (_, _) => await ActivateModelAsync(id, title);
                    actions.Children.Add(activateBtn);
                }

                Grid.SetColumn(actions, 1);
                grid.Children.Add(actions);

                card.Child = grid;
                ModelsContainer.Children.Add(card);
            }
        }
        catch
        {
            // 忽略解析异常
        }
    }

    private async Task InstallModelFromFileAsync(string modelId, string title)
    {
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, WindowNative.GetWindowHandle(this));
        picker.FileTypeFilter.Add(".gguf");
        picker.FileTypeFilter.Add("*");

        var picked = await picker.PickSingleFileAsync();
        if (picked == null) return;

        SetBusy(true);
        try
        {
            string payload = JsonSerializer.Serialize(new
            {
                model_id = modelId,
                staged_model_path = picked.Path,
                staged_vocab_path = "",
            });
            ControlInvokeReply reply = await ControlClient.InvokeAsync(
                Program.CustomControlPipe, "models.install_staged", payload, 15000);
            if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0)
            {
                ShowFeedback(InfoBarSeverity.Success, $"模型 {title} 安装成功", "已通过 SHA-256 完整性校验并原子写入本地模型目录。");
                await LoadModelsAsync();
            }
            else
            {
                ShowFeedback(InfoBarSeverity.Error, $"模型 {title} 校验未通过", reply.ResultJson ?? reply.Status.ToString());
            }
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async Task ActivateModelAsync(string modelId, string title)
    {
        SetBusy(true);
        try
        {
            string payload = JsonSerializer.Serialize(new { model_id = modelId });
            ControlInvokeReply reply = await ControlClient.InvokeAsync(
                Program.CustomControlPipe, "models.activate", payload);
            if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0)
            {
                ShowFeedback(InfoBarSeverity.Success, $"已切换至 {title}", "建议点击重新部署使新模型立即生效。");
                await LoadModelsAsync();
            }
            else
            {
                ShowFeedback(InfoBarSeverity.Error, "切换模型失败", reply.ResultJson ?? reply.Status.ToString());
            }
        }
        finally
        {
            SetBusy(false);
        }
    }

    // ------------------------------------------------------------------ 小狼毫迁移页

    private async void OnBrowseMigrationSourceClicked(object sender, RoutedEventArgs e)
    {
        var picker = new FolderPicker();
        InitializeWithWindow.Initialize(picker, WindowNative.GetWindowHandle(this));
        picker.FileTypeFilter.Add("*");
        var folder = await picker.PickSingleFolderAsync();
        if (folder != null)
        {
            MigrationSourceBox.Text = folder.Path;
        }
    }

    private async void OnPreviewMigrationClicked(object sender, RoutedEventArgs e)
    {
        string src = MigrationSourceBox.Text.Trim();
        if (string.IsNullOrEmpty(src))
        {
            ShowFeedback(InfoBarSeverity.Warning, "请先选择源目录", "请输入或浏览小狼毫用户数据目录（通常为 %APPDATA%\\Rime）。");
            return;
        }

        SetBusy(true);
        try
        {
            string payload = JsonSerializer.Serialize(new { source_dir = src });
            ControlInvokeReply reply = await ControlClient.InvokeAsync(
                Program.CustomControlPipe, "migration.preview", payload, 10000);

            if (reply.Status != ControlStatus.Ok || reply.ActionStatus != 0 || string.IsNullOrEmpty(reply.ResultJson))
            {
                MigrationPreviewCard.Visibility = Visibility.Collapsed;
                ShowFeedback(InfoBarSeverity.Warning, "未扫描到可迁移目录", "请确认该目录存在且包含小狼毫用户数据。");
                return;
            }

            using JsonDocument doc = JsonDocument.Parse(reply.ResultJson);
            JsonElement root = doc.RootElement;
            int total = root.GetProperty("total_files").GetInt32();
            int dicts = root.GetProperty("user_dict_files").GetInt32();
            int configs = root.GetProperty("custom_config_files").GetInt32();
            int models = root.GetProperty("model_files").GetInt32();
            int conflicts = root.GetProperty("conflict_files").GetInt32();
            long bytes = root.GetProperty("total_bytes").GetInt64();
            double mb = bytes / (1024.0 * 1024.0);

            MigrationPreviewSummary.Text =
                $"共发现 {total} 个可复制文件（约 {mb:F2} MB）：用户词库 {dicts} 个，自定义配置 {configs} 个，模型文件 {models} 个。其中 {conflicts} 个在 Suzu 目录已有同名文件。";
            MigrationPreviewCard.Visibility = Visibility.Visible;
            ShowFeedback(InfoBarSeverity.Informational, "扫描完成", "确认要复制的项目后点击“开始安全迁移”。");
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async void OnExecuteMigrationClicked(object sender, RoutedEventArgs e)
    {
        string src = MigrationSourceBox.Text.Trim();
        if (string.IsNullOrEmpty(src)) return;

        SetBusy(true);
        try
        {
            string payload = JsonSerializer.Serialize(new
            {
                source_dir = src,
                include_user_dicts = MigCheckDicts.IsChecked == true,
                include_custom_configs = MigCheckConfigs.IsChecked == true,
                include_models = MigCheckModels.IsChecked == true,
                overwrite_existing = MigOverwriteToggle.IsOn,
            });
            ControlInvokeReply reply = await ControlClient.InvokeAsync(
                Program.CustomControlPipe, "migration.execute", payload, 30000);

            if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0 && !string.IsNullOrEmpty(reply.ResultJson))
            {
                using JsonDocument doc = JsonDocument.Parse(reply.ResultJson);
                int copied = doc.RootElement.GetProperty("copied_files").GetInt32();
                int skipped = doc.RootElement.GetProperty("skipped_files").GetInt32();
                ShowFeedback(
                    InfoBarSeverity.Success,
                    "迁移已完成",
                    $"已安全复制 {copied} 个文件，去重跳过 {skipped} 个文件。原小狼毫目录未做任何改动。");
            }
            else
            {
                ShowFeedback(InfoBarSeverity.Error, "迁移未完成", reply.ResultJson ?? reply.Status.ToString());
            }
        }
        finally
        {
            SetBusy(false);
        }
    }

    // ------------------------------------------------------------------ 状态与诊断页

    private async void OnDeployClicked(object sender, RoutedEventArgs e)
    {
        SetBusy(true);
        try
        {
            ControlInvokeReply reply = await ControlClient.InvokeAsync(
                Program.CustomControlPipe, "core.deploy");
            if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0)
            {
                ShowFeedback(InfoBarSeverity.Success, "已触发重新部署", "SuzuServer 正在后台重新编译方案与词库。");
            }
            else
            {
                ShowFeedback(InfoBarSeverity.Error, "触发部署失败", reply.ResultJson ?? reply.Status.ToString());
            }
        }
        finally
        {
            SetBusy(false);
        }
    }

    private async void OnSyncClicked(object sender, RoutedEventArgs e)
    {
        SetBusy(true);
        try
        {
            ControlInvokeReply reply = await ControlClient.InvokeAsync(
                Program.CustomControlPipe, "core.sync");
            if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0)
            {
                ShowFeedback(InfoBarSeverity.Success, "已开始同步用户词库", "同步操作正在后台进行。");
            }
            else
            {
                ShowFeedback(InfoBarSeverity.Error, "同步失败", reply.ResultJson ?? reply.Status.ToString());
            }
        }
        finally
        {
            SetBusy(false);
        }
    }

    private void OnOpenUserDirClicked(object sender, RoutedEventArgs e) => OpenFolderIfExists(_userDir);
    private void OnOpenLogsDirClicked(object sender, RoutedEventArgs e) => OpenFolderIfExists(_logsDir);

    private void OpenFolderIfExists(string path)
    {
        if (string.IsNullOrEmpty(path) || !Directory.Exists(path))
        {
            ShowFeedback(InfoBarSeverity.Warning, "目录暂不存在", "请先等待服务初始化完成。");
            return;
        }
        Process.Start(new ProcessStartInfo("explorer.exe", path) { UseShellExecute = true });
    }
}
