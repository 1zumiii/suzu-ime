using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Services;

namespace SuzuSettings.Views;

/// <summary>方寸画廊共用的对话框（方寸绘境右上角“保存到方寸画廊”也复用这里）。</summary>
public static class GalleryDialogs
{
    public static async Task<(string Name, string Author)?> ShowSaveAsync(XamlRoot root, string defaultName)
    {
        var nameBox = new TextBox
        {
            Header = "外观名称",
            Text = defaultName,
            PlaceholderText = "输入外观名称",
        };
        var authorBox = new TextBox
        {
            Header = "作者（可选）",
            PlaceholderText = "例如：你的昵称",
        };
        var panel = new StackPanel { Spacing = 12, MinWidth = 320 };
        panel.Children.Add(new TextBlock
        {
            Text = "将当前样式与引用的图片保存为独立副本，之后修改方寸绘境不会影响已保存的版本。",
            TextWrapping = TextWrapping.Wrap,
            Foreground = (Microsoft.UI.Xaml.Media.Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
        });
        panel.Children.Add(nameBox);
        panel.Children.Add(authorBox);

        var dialog = new ContentDialog
        {
            XamlRoot = root,
            Title = "保存到方寸画廊",
            Content = panel,
            PrimaryButtonText = "保存",
            CloseButtonText = "取消",
            DefaultButton = ContentDialogButton.Primary,
            IsPrimaryButtonEnabled = !string.IsNullOrWhiteSpace(nameBox.Text),
        };
        nameBox.TextChanged += (_, _) => dialog.IsPrimaryButtonEnabled = !string.IsNullOrWhiteSpace(nameBox.Text);
        dialog.Opened += (_, _) => { nameBox.SelectAll(); nameBox.Focus(FocusState.Programmatic); };

        ContentDialogResult result = await dialog.ShowAsync();
        if (result != ContentDialogResult.Primary) return null;
        string name = nameBox.Text.Trim();
        return name.Length == 0 ? null : (name, authorBox.Text.Trim());
    }

    public static async Task<string?> ShowRenameAsync(XamlRoot root, string currentName)
    {
        var nameBox = new TextBox
        {
            Header = "新名称",
            Text = currentName,
            MinWidth = 300,
        };
        var dialog = new ContentDialog
        {
            XamlRoot = root,
            Title = "重命名外观",
            Content = nameBox,
            PrimaryButtonText = "确定",
            CloseButtonText = "取消",
            DefaultButton = ContentDialogButton.Primary,
            IsPrimaryButtonEnabled = !string.IsNullOrWhiteSpace(nameBox.Text),
        };
        nameBox.TextChanged += (_, _) => dialog.IsPrimaryButtonEnabled = !string.IsNullOrWhiteSpace(nameBox.Text);
        dialog.Opened += (_, _) => { nameBox.SelectAll(); nameBox.Focus(FocusState.Programmatic); };

        ContentDialogResult result = await dialog.ShowAsync();
        if (result != ContentDialogResult.Primary) return null;
        string name = nameBox.Text.Trim();
        return name.Length == 0 ? null : name;
    }

    public static async Task<bool> ConfirmDeleteAsync(XamlRoot root, string themeName)
    {
        var dialog = new ContentDialog
        {
            XamlRoot = root,
            Title = "删除外观",
            Content = $"将从方寸画廊移除“{themeName}”。当前正在使用的外观不受影响。",
            PrimaryButtonText = "删除",
            CloseButtonText = "取消",
            DefaultButton = ContentDialogButton.Close,
        };
        return await dialog.ShowAsync() == ContentDialogResult.Primary;
    }

    /// <summary>返回 (Applied, CustomUrl)。Applied=false 表示用户取消；Applied=true 且 CustomUrl=null 表示恢复官方源。</summary>
    public static async Task<(bool Applied, Uri? CustomUrl)> ShowSourceAsync(XamlRoot root, OnlineGallery online, int themeCount, string onlineError)
    {
        var officialRadio = new RadioButton { Content = "官方源", IsChecked = !online.IsCustomSource };
        var customRadio = new RadioButton { Content = "自定义", IsChecked = online.IsCustomSource };
        var defaultUrlText = new TextBlock
        {
            Text = OnlineGallery.DefaultCatalogUrl.ToString(),
            FontFamily = new Microsoft.UI.Xaml.Media.FontFamily("Consolas"),
            FontSize = 11,
            TextWrapping = TextWrapping.Wrap,
            IsTextSelectionEnabled = true,
            Foreground = (Microsoft.UI.Xaml.Media.Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
        };
        var urlBox = new TextBox
        {
            PlaceholderText = "画廊索引地址（catalog.json）",
            Text = online.IsCustomSource ? online.CatalogUrl.ToString() : "",
            Visibility = online.IsCustomSource ? Visibility.Visible : Visibility.Collapsed,
        };
        var customHint = new TextBlock
        {
            Text = "填写画廊源里 catalog.json 的完整地址。只有带官方签名的外观才会显示官方标识。",
            FontSize = 12,
            TextWrapping = TextWrapping.Wrap,
            Foreground = (Microsoft.UI.Xaml.Media.Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            Visibility = online.IsCustomSource ? Visibility.Visible : Visibility.Collapsed,
        };
        var statusText = new TextBlock
        {
            FontSize = 12,
            TextWrapping = TextWrapping.Wrap,
            Foreground = (Microsoft.UI.Xaml.Media.Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            Text = string.IsNullOrEmpty(onlineError) ? $"已连接，{themeCount} 个外观" : $"无法连接：{onlineError}",
        };

        var panel = new StackPanel { Spacing = 10, MinWidth = 360 };
        panel.Children.Add(officialRadio);
        panel.Children.Add(defaultUrlText);
        panel.Children.Add(customRadio);
        panel.Children.Add(urlBox);
        panel.Children.Add(customHint);
        panel.Children.Add(statusText);

        var dialog = new ContentDialog
        {
            XamlRoot = root,
            Title = "下载源",
            Content = panel,
            PrimaryButtonText = "应用",
            CloseButtonText = "取消",
            DefaultButton = ContentDialogButton.Primary,
        };

        void UpdateState()
        {
            bool useCustom = customRadio.IsChecked == true;
            defaultUrlText.Visibility = useCustom ? Visibility.Collapsed : Visibility.Visible;
            urlBox.Visibility = useCustom ? Visibility.Visible : Visibility.Collapsed;
            customHint.Visibility = useCustom ? Visibility.Visible : Visibility.Collapsed;
            dialog.IsPrimaryButtonEnabled = !useCustom || TryParseWebUrl(urlBox.Text, out _);
        }

        officialRadio.Checked += (_, _) => UpdateState();
        customRadio.Checked += (_, _) => UpdateState();
        urlBox.TextChanged += (_, _) => UpdateState();
        UpdateState();

        if (await dialog.ShowAsync() != ContentDialogResult.Primary) return (false, null);
        if (customRadio.IsChecked != true) return (true, null);
        return TryParseWebUrl(urlBox.Text, out Uri? url) ? (true, url) : (false, null);
    }

    private static bool TryParseWebUrl(string raw, out Uri? uri)
    {
        uri = null;
        string s = raw.Trim();
        return Uri.TryCreate(s, UriKind.Absolute, out Uri? parsed)
            && (parsed.Scheme == Uri.UriSchemeHttp || parsed.Scheme == Uri.UriSchemeHttps)
            && !string.IsNullOrEmpty(parsed.Host)
            && (uri = parsed) != null;
    }
}
