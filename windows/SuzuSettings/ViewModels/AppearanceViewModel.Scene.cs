using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>外观页的场景主题：底板、投影和文字颜色由数据文件决定，见 core/render/themes/README.md。</summary>
public sealed partial class AppearanceViewModel
{
    private const string NoScene = "无";

    private IReadOnlyList<SceneThemeInfo> _scenes = Array.Empty<SceneThemeInfo>();

    [ObservableProperty]
    private IReadOnlyList<string> _sceneChoices = new[] { NoScene };

    /// <summary>重建下拉项。当前主题的文件不在了也保留一项，免得悄悄改掉用户的选择。</summary>
    private void RebuildSceneChoices()
    {
        string current = T("scene_theme");
        var list = SceneThemes.List(UserDir).ToList();
        if (current.Length > 0 && !list.Any(t => t.Id.Equals(current, StringComparison.OrdinalIgnoreCase)))
        {
            list.Add(new(current, current));
        }
        if (!list.SequenceEqual(_scenes))
        {
            _scenes = list;
            SceneChoices = list.Select(t => t.Name).Prepend(NoScene).ToList();
        }
        OnPropertyChanged(nameof(SceneIndex));
    }

    public int SceneIndex
    {
        get
        {
            string current = T("scene_theme");
            for (int i = 0; i < _scenes.Count; ++i)
            {
                if (_scenes[i].Id.Equals(current, StringComparison.OrdinalIgnoreCase)) return i + 1;
            }
            return 0;
        }
        set
        {
            // 下拉框换列表时会短暂给 -1
            if (value < 0 || value > _scenes.Count || value == SceneIndex) return;
            SetX("scene_theme", value == 0 ? "" : _scenes[value - 1].Id);
        }
    }

    public string SceneSummary => SceneChoices[SceneIndex];

    /// <summary>选了场景主题但文件缺失或内容有误，候选窗按普通样式显示。由预览的结果得知。</summary>
    [ObservableProperty]
    private bool _sceneFailed;
}
