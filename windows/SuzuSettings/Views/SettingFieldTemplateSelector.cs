using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>按字段视图模型的类型选择模板。</summary>
public sealed class SettingFieldTemplateSelector : DataTemplateSelector
{
    public DataTemplate? BoolTemplate { get; set; }
    public DataTemplate? ToolTemplate { get; set; }
    public DataTemplate? NumberTemplate { get; set; }
    public DataTemplate? KeyTemplate { get; set; }
    public DataTemplate? ChoiceTemplate { get; set; }
    public DataTemplate? ShuangpinTemplate { get; set; }

    protected override DataTemplate? SelectTemplateCore(object item) => item switch
    {
        BoolFieldViewModel b when b.HasKeys && ToolTemplate != null => ToolTemplate,
        BoolFieldViewModel => BoolTemplate,
        NumberFieldViewModel => NumberTemplate,
        KeyFieldViewModel => KeyTemplate,
        ChoiceFieldViewModel c when c.Path == ShuangpinState.SchemePath && ShuangpinTemplate != null => ShuangpinTemplate,
        ChoiceFieldViewModel => ChoiceTemplate,
        _ => base.SelectTemplateCore(item),
    };

    protected override DataTemplate? SelectTemplateCore(object item, DependencyObject container) =>
        SelectTemplateCore(item);
}
