using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>动态设置里的一个字段。不同字段类型对应不同的子类，视图用模板选择器区分。</summary>
public abstract partial class SettingFieldViewModel : ObservableObject
{
    protected SettingFieldViewModel(SettingFieldMeta meta, string? groupHeader)
    {
        Meta = meta;
        GroupHeader = groupHeader ?? "";
    }

    public SettingFieldMeta Meta { get; }
    public string Path => Meta.Path;
    public string Label => Meta.Label;
    public string Help => Meta.Help;
    public bool HasHelp => !string.IsNullOrEmpty(Meta.Help);

    /// <summary>输入工具的触发词示例，以键帽形式紧跟标题显示。</summary>
    public string Keys => string.Join("  ", Meta.Keys ?? Array.Empty<string>());
    public IReadOnlyList<string> KeyTokens => Meta.Keys ?? Array.Empty<string>();
    public bool HasKeys => Keys.Length > 0;

    /// <summary>设备不满足要求（核心 describe 里 available 为 false）：控件置灰，说明已换成原因。</summary>
    public bool IsAvailable => Meta.Available;

    /// <summary>实验功能（核心 describe 里 experimental 为 true）：卡片左侧加橙色标记。</summary>
    public bool IsExperimental => Meta.Experimental;

    /// <summary>仅分组内的第一个字段携带分组标题，其余为空串。</summary>
    public string GroupHeader { get; }
    public bool HasGroupHeader => GroupHeader.Length > 0;

    /// <summary>同组的字段拼成一张卡片：这一段是不是卡片的第一行、最后一行。</summary>
    [ObservableProperty]
    private bool _startsCard = true;

    [ObservableProperty]
    private bool _endsCard = true;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasError))]
    private string _errorMessage = "";

    public bool HasError => ErrorMessage.Length > 0;

    /// <summary>卡片是否显示。只对某些选项有意义的字段（如“双拼显示按键字母”）不适用时隐藏。</summary>
    [ObservableProperty]
    private bool _isShown = true;

    public void ClearError() => ErrorMessage = "";

    /// <summary>用户改了值。页面据此自动保存，不再要求点“保存”。</summary>
    public event EventHandler? ValueChanged;

    protected void RaiseValueChanged()
    {
        if (!_applyingServerValue) ValueChanged?.Invoke(this, EventArgs.Empty);
    }

    private bool _applyingServerValue;

    /// <summary>
    /// 用服务端读到的值更新控件，不当作用户改动（不触发 <see cref="ValueChanged"/>、不保存）。
    /// 返回值是否有变化。
    /// </summary>
    public bool ApplyServerValue(IReadOnlyDictionary<string, JsonElement> values)
    {
        _applyingServerValue = true;
        try
        {
            return ApplyServerValueCore(values);
        }
        finally
        {
            _applyingServerValue = false;
        }
    }

    protected abstract bool ApplyServerValueCore(IReadOnlyDictionary<string, JsonElement> values);

    internal static bool ReadBool(SettingFieldMeta meta, IReadOnlyDictionary<string, JsonElement> values) =>
        values.TryGetValue(meta.Path, out var v) ? v.ValueKind == JsonValueKind.True : meta.Default != 0;

    internal static string ReadKey(SettingFieldMeta meta, IReadOnlyDictionary<string, JsonElement> values) =>
        values.TryGetValue(meta.Path, out var s) && s.ValueKind == JsonValueKind.String
            ? s.GetString() ?? meta.DefaultText
            : meta.DefaultText;

    internal static double ReadNumber(SettingFieldMeta meta, IReadOnlyDictionary<string, JsonElement> values) =>
        values.TryGetValue(meta.Path, out var n) && n.ValueKind == JsonValueKind.Number ? n.GetDouble() : meta.Default;

    /// <summary>读取当前输入并校验。返回 false 时 <see cref="ErrorMessage"/> 已被设置。</summary>
    public abstract bool TryCollect(out object? value);

    /// <summary>当前值是否等于服务端给出的默认值。</summary>
    public abstract bool IsDefault { get; }

    /// <summary>恢复为默认值；值有变化时照常触发 <see cref="ValueChanged"/>。</summary>
    public abstract void ResetToDefault();

    /// <summary>按字段元数据与服务端当前值创建对应类型的字段视图模型。</summary>
    public static SettingFieldViewModel Create(
        SettingFieldMeta meta,
        IReadOnlyDictionary<string, JsonElement> values,
        string? groupHeader)
    {
        if (meta.Type == "bool") return new BoolFieldViewModel(meta, groupHeader, ReadBool(meta, values));
        if (meta.Type == "key") return new KeyFieldViewModel(meta, groupHeader, ReadKey(meta, values));
        if (meta.Type == "choice" && meta.Options is { Count: > 0 })
            return new ChoiceFieldViewModel(meta, groupHeader, ChoiceFieldViewModel.ReadIndex(meta, values));
        return new NumberFieldViewModel(meta, groupHeader, ReadNumber(meta, values));
    }
}

public sealed partial class BoolFieldViewModel : SettingFieldViewModel
{
    public BoolFieldViewModel(SettingFieldMeta meta, string? groupHeader, bool isOn)
        : base(meta, groupHeader)
    {
        _isOn = isOn && meta.Available;
    }

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShownOn))]
    private bool _isOn;

    partial void OnIsOnChanged(bool value) => RaiseValueChanged();

    /// <summary>开关上显示的状态：置灰（依赖不满足）时显示为关，保存的 <see cref="IsOn"/> 不变，条件满足后恢复。</summary>
    public bool ShownOn
    {
        get => IsOn && DependencyMet;
        set
        {
            if (DependencyMet) IsOn = value;
            else OnPropertyChanged();   // 置灰时控件被拨动也退回显示为关
        }
    }

    /// <summary>依赖的其他设置是否满足（如“增强英文识别”只在混输模式为“大小写”时生效）。不满足时开关置灰，值保留。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CanEdit))]
    [NotifyPropertyChangedFor(nameof(ShownOn))]
    private bool _dependencyMet = true;

    public bool CanEdit => IsAvailable && DependencyMet;

    public void Toggle()
    {
        if (CanEdit) IsOn = !IsOn;
    }

    /// <summary>并进本卡片、以一行复选框显示的同组开关（如模糊音的各组声母）。它们仍是页面里独立保存的字段。</summary>
    public IReadOnlyList<BoolFieldViewModel> InlineOptions { get; internal set; } = Array.Empty<BoolFieldViewModel>();
    public bool HasInlineOptions => InlineOptions.Count > 0;

    public override bool IsDefault => IsOn == (Meta.Default != 0);

    public override void ResetToDefault() => IsOn = Meta.Default != 0;

    protected override bool ApplyServerValueCore(IReadOnlyDictionary<string, JsonElement> values)
    {
        // 不可用的开关一律显示为关：核心在这台设备上也不会启用它
        bool v = ReadBool(Meta, values) && Meta.Available;
        if (v == IsOn) return false;
        IsOn = v;
        return true;
    }

    public override bool TryCollect(out object? value)
    {
        value = IsOn;
        return true;
    }
}

/// <summary>快捷键字段：值是 Rime 键名（例如 Control+d）。点“录制”后按下的下一个组合键即为新值，Esc 取消。</summary>
public sealed partial class KeyFieldViewModel : SettingFieldViewModel
{
    public KeyFieldViewModel(SettingFieldMeta meta, string? groupHeader, string keySpec)
        : base(meta, groupHeader)
    {
        _keySpec = keySpec;
    }

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(DisplayText))]
    [NotifyPropertyChangedFor(nameof(CanReset))]
    [NotifyPropertyChangedFor(nameof(CanClear))]
    private string _keySpec;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(DisplayText))]
    [NotifyPropertyChangedFor(nameof(RecordButtonText))]
    private bool _isRecording;

    public string DisplayText => IsRecording ? "按下快捷键…"
        : KeySpec.Length == 0 ? "未设置" : RimeKeyNames.Display(KeySpec);
    public string RecordButtonText => IsRecording ? "取消" : "录制";
    public bool CanReset => (Meta.DefaultText.Length > 0 || Meta.Clearable) && KeySpec != Meta.DefaultText;
    public bool IsClearable => Meta.Clearable;
    public bool CanClear => Meta.Clearable && KeySpec.Length > 0;

    /// <summary>录制时按下、还没碰过别的键的修饰键；松开时仍是它，才录成单独的修饰键。</summary>
    private string? _lone;

    public void ToggleRecording()
    {
        ClearError();
        _lone = null;
        IsRecording = !IsRecording;
    }

    public void Clear()
    {
        IsRecording = false;
        ClearError();
        if (CanClear) SetKey("");
    }

    public void ResetDefault()
    {
        IsRecording = false;
        ClearError();
        if (CanReset) SetKey(Meta.DefaultText);
    }

    public override bool IsDefault => !CanReset;

    public override void ResetToDefault() => ResetDefault();

    protected override bool ApplyServerValueCore(IReadOnlyDictionary<string, JsonElement> values)
    {
        string v = ReadKey(Meta, values);
        if (v == KeySpec || IsRecording) return false;
        KeySpec = v;
        return true;
    }

    /// <summary>录制时的按键（Win32 虚拟键码）。返回 true 表示已处理（按键不再交给按钮本身）。</summary>
    public bool HandleKey(int key, bool ctrl, bool alt, bool shift, bool win)
    {
        if (!IsRecording) return false;
        if (RimeKeyNames.IsModifier(key))
        {
            string? name = RimeKeyNames.ModifierName(key);
            bool others = win || (ctrl && name != "Control") || (alt && name != "Alt") || (shift && name != "Shift");
            _lone = others ? null : name;
            return true;
        }
        _lone = null;
        if (key == RimeKeyNames.Escape && !ctrl && !alt && !shift)
        {
            IsRecording = false;
            return true;
        }
        if (win)
        {
            ErrorMessage = "不支持 Win 组合键，请改用 Ctrl、Alt 或 Shift。";
            return true;
        }
        string? spec = RimeKeyNames.FromKey(key, ctrl, alt, shift);
        if (spec == null)
        {
            ErrorMessage = "该按键暂不支持，请按其他快捷键。";
            return true;
        }
        ClearError();
        IsRecording = false;
        SetKey(spec);
        return true;
    }

    /// <summary>录制时松开按键。中间没按别的键的单独修饰键在这里录下。返回 true 表示已处理。</summary>
    public bool HandleKeyUp(int key)
    {
        if (!IsRecording || !RimeKeyNames.IsModifier(key)) return false;
        string? name = RimeKeyNames.ModifierName(key);
        bool alone = name != null && name == _lone;
        _lone = null;
        if (!alone || !Meta.LoneModifier) return true;
        if (name == "Alt")
        {
            ErrorMessage = "单独按 Alt 会打开应用的菜单，请改用 Shift、Ctrl 或组合键。";
            return true;
        }
        ClearError();
        IsRecording = false;
        SetKey(name!);
        return true;
    }

    private void SetKey(string spec)
    {
        if (spec == KeySpec) return;
        KeySpec = spec;
        RaiseValueChanged();
    }

    public override bool TryCollect(out object? value)
    {
        value = KeySpec;
        return true;
    }
}

/// <summary>下拉框字段：值是选项下标（核心 describe 里 type 为 choice，options 给出各项文字）。</summary>
public sealed partial class ChoiceFieldViewModel : SettingFieldViewModel
{
    public ChoiceFieldViewModel(SettingFieldMeta meta, string? groupHeader, int index)
        : base(meta, groupHeader)
    {
        _selectedIndex = index;
        _lastIndex = index;
    }

    public IReadOnlyList<string> Options => Meta.Options ?? Array.Empty<string>();

    internal static int ToIndex(SettingFieldMeta meta, double v)
    {
        int n = meta.Options?.Count ?? 0;
        if (n == 0 || double.IsNaN(v)) return 0;
        return Math.Clamp((int)Math.Round(v), 0, n - 1);
    }

    /// <summary>服务端的值对应第几项。取值是名字、而这一项已经没有了时，为第一项。</summary>
    internal static int ReadIndex(SettingFieldMeta meta, IReadOnlyDictionary<string, JsonElement> values) =>
        meta.Values is { } names ? Math.Max(0, names.ToList().IndexOf(ReadKey(meta, values))) : ToIndex(meta, ReadNumber(meta, values));

    private int DefaultIndex => Meta.Values is { } names ? Math.Max(0, names.ToList().IndexOf(Meta.DefaultText)) : ToIndex(Meta, Meta.Default);

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CurrentHelp))]
    [NotifyPropertyChangedFor(nameof(HasCurrentHelp))]
    private int _selectedIndex;

    /// <summary>当前选项的说明（核心 describe 的 option_help）；没有时用字段的说明。</summary>
    public string CurrentHelp
    {
        get
        {
            if (HelpOverride != null) return HelpOverride;
            int i = SelectedIndex >= 0 ? SelectedIndex : _lastIndex;
            return Meta.OptionHelp is { } h && i < h.Count ? h[i] : Meta.Help;
        }
    }

    /// <summary>卡片上还有别的选择盖过本字段时（选了形码），改用的说明。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CurrentHelp))]
    [NotifyPropertyChangedFor(nameof(HasCurrentHelp))]
    private string? _helpOverride;

    public bool HasCurrentHelp => CurrentHelp.Length > 0;

    /// <summary>最近一次有效的下标。下拉框重建时会短暂给出 -1，这时保存仍用它。</summary>
    private int _lastIndex;

    partial void OnSelectedIndexChanged(int value)
    {
        if (value < 0) return;
        _lastIndex = value;
        RaiseValueChanged();
    }

    public override bool IsDefault => (SelectedIndex >= 0 ? SelectedIndex : _lastIndex) == DefaultIndex;

    public override void ResetToDefault() => SelectedIndex = DefaultIndex;

    protected override bool ApplyServerValueCore(IReadOnlyDictionary<string, JsonElement> values)
    {
        int v = ReadIndex(Meta, values);
        if (v == SelectedIndex) return false;
        SelectedIndex = v;
        return true;
    }

    public override bool TryCollect(out object? value)
    {
        int i = ToIndex(Meta, SelectedIndex >= 0 ? SelectedIndex : _lastIndex);
        value = Meta.Values is { } names && i < names.Count ? names[i] : (long)i;
        return true;
    }
}

public sealed partial class NumberFieldViewModel : SettingFieldViewModel
{
    public const string InvalidNumberMessage = "请输入有效数值";

    public NumberFieldViewModel(SettingFieldMeta meta, string? groupHeader, double number)
        : base(meta, groupHeader)
    {
        _number = number;
    }

    public double Minimum => Meta.Min;
    public double Maximum => Meta.Max;
    public double SmallChange => Meta.Step > 0 ? Meta.Step : 1;
    public bool IsInteger => Meta.Type == "int";

    /// <summary>数值框的占位与悬停提示：写明默认值和范围，不用上下箭头。</summary>
    public string Placeholder => $"默认 {Fmt(Meta.Default)}，范围 {Fmt(Meta.Min)}～{Fmt(Meta.Max)}";

    private static string Fmt(double v) => v.ToString("0.###", System.Globalization.CultureInfo.InvariantCulture);

    /// <summary>数值框内容，用户清空时为 NaN。</summary>
    [ObservableProperty]
    private double _number;

    partial void OnNumberChanged(double value) => RaiseValueChanged();

    /// <summary>用户填的数超出允许范围（数值框不自动夹值）。</summary>
    public bool IsOutOfRange => !double.IsNaN(Number) && Maximum > Minimum
        && (Number < Minimum - 1e-9 || Number > Maximum + 1e-9);

    public override bool IsDefault => !double.IsNaN(Number) && Math.Abs(Number - Meta.Default) < 1e-9;

    public override void ResetToDefault()
    {
        ClearError();
        Number = Meta.Default;
    }

    protected override bool ApplyServerValueCore(IReadOnlyDictionary<string, JsonElement> values)
    {
        double v = ReadNumber(Meta, values);
        if (Number.Equals(v)) return false;
        Number = v;
        return true;
    }

    public override bool TryCollect(out object? value)
    {
        if (double.IsNaN(Number))
        {
            ErrorMessage = InvalidNumberMessage;
            value = null;
            return false;
        }
        // 数值框不自动夹值（ValidationMode=Disabled），超范围在这里拦下，不保存也不改用户输入。
        if (IsOutOfRange)
        {
            ErrorMessage = $"超出范围 {Fmt(Minimum)}～{Fmt(Maximum)}";
            value = null;
            return false;
        }
        value = IsInteger ? (object)(long)Math.Round(Number) : Number;
        return true;
    }
}
