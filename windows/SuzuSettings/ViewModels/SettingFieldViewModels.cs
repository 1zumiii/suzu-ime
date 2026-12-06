using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;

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

    /// <summary>仅分组内的第一个字段携带分组标题，其余为空串。</summary>
    public string GroupHeader { get; }
    public bool HasGroupHeader => GroupHeader.Length > 0;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasError))]
    private string _errorMessage = "";

    public bool HasError => ErrorMessage.Length > 0;

    public void ClearError() => ErrorMessage = "";

    /// <summary>用户改了值。页面据此自动保存，不再要求点“保存”。</summary>
    public event EventHandler? ValueChanged;

    protected void RaiseValueChanged() => ValueChanged?.Invoke(this, EventArgs.Empty);

    /// <summary>读取当前输入并校验。返回 false 时 <see cref="ErrorMessage"/> 已被设置。</summary>
    public abstract bool TryCollect(out object? value);

    /// <summary>按字段元数据与服务端当前值创建对应类型的字段视图模型。</summary>
    public static SettingFieldViewModel Create(
        SettingFieldMeta meta,
        IReadOnlyDictionary<string, JsonElement> values,
        string? groupHeader)
    {
        if (meta.Type == "bool")
        {
            bool cur = values.TryGetValue(meta.Path, out var v)
                ? v.ValueKind == JsonValueKind.True
                : meta.Default != 0;
            return new BoolFieldViewModel(meta, groupHeader, cur);
        }

        double number = values.TryGetValue(meta.Path, out var n) && n.ValueKind == JsonValueKind.Number
            ? n.GetDouble()
            : meta.Default;
        return new NumberFieldViewModel(meta, groupHeader, number);
    }
}

public sealed partial class BoolFieldViewModel : SettingFieldViewModel
{
    public BoolFieldViewModel(SettingFieldMeta meta, string? groupHeader, bool isOn)
        : base(meta, groupHeader)
    {
        _isOn = isOn;
    }

    [ObservableProperty]
    private bool _isOn;

    partial void OnIsOnChanged(bool value) => RaiseValueChanged();

    public override bool TryCollect(out object? value)
    {
        value = IsOn;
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

    /// <summary>数值框内容，用户清空时为 NaN。</summary>
    [ObservableProperty]
    private double _number;

    partial void OnNumberChanged(double value) => RaiseValueChanged();

    public override bool TryCollect(out object? value)
    {
        if (double.IsNaN(Number))
        {
            ErrorMessage = InvalidNumberMessage;
            value = null;
            return false;
        }
        value = IsInteger ? (object)(long)Math.Round(Number) : Number;
        return true;
    }
}
