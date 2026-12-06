using System.Text.Json;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;

namespace SuzuSettings.Pages;

public sealed record DynamicSettingsNavArg(IPageHost Host, bool SafeOnly);

public sealed partial class DynamicSettingsPage : Page
{
    private sealed class FieldBinding
    {
        public SettingFieldMeta Meta { get; init; } = null!;
        public Control InputControl { get; init; } = null!;
        public TextBlock ErrorText { get; init; } = null!;
    }

    private readonly List<FieldBinding> _bindings = new();
    private IPageHost? _host;
    private bool _safeOnly;
    private bool _suppressAiToggle;

    public DynamicSettingsPage()
    {
        InitializeComponent();
    }

    protected override async void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        if (e.Parameter is DynamicSettingsNavArg arg)
        {
            _host = arg.Host;
            _safeOnly = arg.SafeOnly;
            AiHeaderCard.Visibility = _safeOnly ? Visibility.Collapsed : Visibility.Visible;
            SaveBtn.Content = _safeOnly ? "保存并重新部署" : "保存参数并重新部署";
            await LoadAsync();
        }
    }

    public async Task LoadAsync()
    {
        if (_host == null) return;
        BindAiStatus(_host.CurrentStatus);

        var (fields, values) = await _host.Service.LoadSettingsAsync();
        FieldsContainer.Children.Clear();
        _bindings.Clear();

        string? lastGroup = null;
        foreach (SettingFieldMeta field in fields.Where(f => f.Safe == _safeOnly))
        {
            if (field.Group != lastGroup && !string.IsNullOrEmpty(field.Group))
            {
                var header = new TextBlock
                {
                    Text = field.Group,
                    Style = (Style)Application.Current.Resources["SectionTitleStyle"],
                };
                AutomationProperties.SetHeadingLevel(header, AutomationHeadingLevel.Level2);
                FieldsContainer.Children.Add(header);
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
            FieldsContainer.Children.Add(card);
            _bindings.Add(new FieldBinding { Meta = field, InputControl = inputControl, ErrorText = errorText });
        }
    }

    public void BindAiStatus(ServerStatusInfo? status)
    {
        if (_safeOnly || status == null) return;
        AiStatusSummaryText.Text = $"当前本地 AI 状态：{status.AiLabel}。全程本地离线推理，不上传输入内容。";
        _suppressAiToggle = true;
        AiEnableToggle.IsOn = status.AiState != 0;
        ResetBreakerBtn.Visibility = status.AiState == 4 ? Visibility.Visible : Visibility.Collapsed;
        _suppressAiToggle = false;
    }

    private async void OnSaveClicked(object sender, RoutedEventArgs e)
    {
        if (_host == null) return;
        _host.SetBusy(true);
        try
        {
            foreach (var b in _bindings)
            {
                b.ErrorText.Visibility = Visibility.Collapsed;
                b.ErrorText.Text = "";
            }

            var changes = new Dictionary<string, object?>();
            foreach (var b in _bindings)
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
                        _host.ShowFeedback(InfoBarSeverity.Error, "参数校验未通过", "请修正标红项后再保存，已保留你当前的输入。");
                        return;
                    }
                    changes[b.Meta.Path] = b.Meta.Type == "int" ? (long)Math.Round(nb.Value) : nb.Value;
                }
            }

            SaveResult res = await _host.Service.SaveSettingsAndDeployAsync(changes);
            if (res.Ok)
            {
                _host.ShowFeedback(InfoBarSeverity.Success, "设置已保存并开始重新部署", "新参数将在几秒内部署完成后生效。");
                return;
            }

            foreach (var b in _bindings)
            {
                if (res.FieldErrors.TryGetValue(b.Meta.Path, out string? msg))
                {
                    b.ErrorText.Text = msg;
                    b.ErrorText.Visibility = Visibility.Visible;
                }
            }
            _host.ShowFeedback(InfoBarSeverity.Error, "保存设置未通过", "请检查下方标红的字段提示，你刚才输入的内容已完整保留。");
        }
        finally { _host.SetBusy(false); }
    }

    private async void OnAiEnableToggled(object sender, RoutedEventArgs e)
    {
        if (_suppressAiToggle || _host == null) return;
        var (ok, error) = await _host.Service.SetAiEnabledAsync(AiEnableToggle.IsOn);
        _host.ShowFeedback(
            ok ? InfoBarSeverity.Success : InfoBarSeverity.Warning,
            ok ? "AI 开关已更新" : "AI 状态更新失败",
            ok ? (AiEnableToggle.IsOn ? "已启用本地 AI 重排。" : "已关闭本地 AI 重排，当前按纯 Rime 运行。") : (error ?? "未知错误"));
    }

    private async void OnResetBreakerClicked(object sender, RoutedEventArgs e)
    {
        if (_host == null) return;
        _host.SetBusy(true);
        try
        {
            var (ok, error) = await _host.Service.ResetAiBreakerAsync();
            if (ok)
            {
                _host.ShowFeedback(InfoBarSeverity.Success, "已解除 AI 熔断", "计数已清零，模型将在下次输入时重新启用。");
                await _host.RefreshStatusAsync();
                BindAiStatus(_host.CurrentStatus);
            }
            else
            {
                _host.ShowFeedback(InfoBarSeverity.Error, "解除熔断失败", error ?? "未知错误");
            }
        }
        finally { _host.SetBusy(false); }
    }
}
