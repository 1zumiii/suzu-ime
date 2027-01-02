using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>主题库和下拉框里的一个场景。改过的只读场景仍是一项，DraftId 是那份修改的编号。</summary>
public sealed record SceneEntry(string Id, string Name, string? DraftId, bool CanDelete)
{
    public string Label => DraftId == null ? Name : Name + " · 已修改";

    /// <summary>选中这一项时用哪个场景：有修改就用修改过的。“无”是空串。</summary>
    public string Target => DraftId ?? Id;
}

/// <summary>外观页的场景主题：底板、投影和文字颜色由数据文件决定，见 core/render/themes/README.md。</summary>
public sealed partial class AppearanceViewModel
{
    private const string NoScene = "无";

    private IReadOnlyList<SceneEntry> _scenes = new[] { new SceneEntry("", NoScene, null, false) };

    /// <summary>每一项的显示名称，第一项是“无”。</summary>
    [ObservableProperty]
    private IReadOnlyList<string> _sceneChoices = new[] { NoScene };

    /// <summary>重建列表。当前主题的文件不在了也保留一项，免得悄悄改掉用户的选择。</summary>
    private void RebuildSceneChoices()
    {
        string current = T("scene_theme");
        List<SceneThemeInfo> all = SceneThemes.List(UserDir).Where(t => !_droppedScenes.Contains(t.Id) && !_unsavedScenes.ContainsKey(t.Id))
            .Concat(_unsavedScenes.Select(s => SceneThemes.Read(s.Value, s.Key))).OrderBy(t => t.Name, StringComparer.CurrentCulture).ToList();
        ILookup<bool, SceneThemeInfo> kinds = all.ToLookup(t => SceneDocument.Identify(t.Id).Owner == SceneOwner.Draft);
        var drafts = kinds[true].ToDictionary(t => SceneDocument.Identify(t.Id).BaseId, StringComparer.OrdinalIgnoreCase);
        string? DraftOf(string id) => drafts.Remove(id, out SceneThemeInfo? d) ? d.Id : null;

        var list = new List<SceneEntry> { new("", NoScene, DraftOf(SceneDocument.BlankId), false) };
        list.AddRange(kinds[false].Select(t => new SceneEntry(t.Id, t.Name, DraftOf(t.Id), SceneDocument.Identify(t.Id).Owner == SceneOwner.Own)));
        list.AddRange(drafts.Values.Select(t => new SceneEntry(t.Id, t.Name, null, true)));   // 原来的场景已经不在了
        if (current.Length > 0 && !list.Any(e => Uses(e, current))) list.Add(new(current, current, null, false));
        if (!list.SequenceEqual(_scenes))
        {
            _scenes = list;
            SceneChoices = list.Select(t => t.Label).ToList();
        }
        OnPropertyChanged(nameof(SceneIndex));
        NotifySceneActions();
    }

    private static bool Uses(SceneEntry e, string id) =>
        e.Id.Equals(id, StringComparison.OrdinalIgnoreCase) || e.DraftId?.Equals(id, StringComparison.OrdinalIgnoreCase) == true;

    public int SceneIndex
    {
        get
        {
            string current = T("scene_theme");
            for (int i = 0; i < _scenes.Count; ++i)
            {
                if (Uses(_scenes[i], current)) return i;
            }
            return 0;
        }
        set
        {
            // 下拉框换列表时会短暂给 -1
            if (value < 0 || value >= _scenes.Count || value == SceneIndex) return;
            SetX("scene_custom_colors", false, save: false);   // 换了场景就先用它自己的颜色
            SetX("scene_theme", _scenes[value].Target);
        }
    }

    /// <summary>除了正在用的，还有自己做过的场景。</summary>
    public bool HasOtherScenes => _scenes.Any(e => e.CanDelete && !Uses(e, T("scene_theme")));

    /// <summary>第 index 项。</summary>
    public SceneEntry? SceneAt(int index) => index >= 0 && index < _scenes.Count ? _scenes[index] : null;

    public string SceneSummary => SceneChoices[SceneIndex];

    /// <summary>选了场景主题但文件缺失或内容有误，候选窗按普通样式显示。由预览的结果得知。</summary>
    [ObservableProperty]
    private bool _sceneFailed;

    partial void OnSceneFailedChanged(bool value) => NotifyScene();

    /// <summary>正按场景显示。此时描边和阴影由场景决定，对应的设置不显示。</summary>
    public bool SceneActive => T("scene_theme").Length > 0 && !SceneFailed;
    public bool SceneInactive => !SceneActive;
    public bool SceneMoves => SceneActive && CurrentScene?.HasMotion == true;

    /// <summary>场景的颜色跟随用户的配色，改颜色和没有场景时一样。</summary>
    public bool SceneFollowsColors => SceneActive && CurrentScene?.FollowsUserColors == true;
    public bool SceneOwnsColors => SceneActive && !SceneFollowsColors;
    public bool SceneKeepsColors => !SceneOwnsColors;
    public string PresetHint => SceneOwnsColors ? "将更改配色、圆角和间距，并移除场景效果。" : "将更改配色、圆角和间距。";

    /// <summary>用户改过场景的颜色，可以恢复。</summary>
    public bool SceneRecolored => SceneOwnsColors && F("scene_custom_colors");

    private (string Text, SceneThemeInfo Info)? _sceneInfo;

    /// <summary>当前场景的颜色等信息，含还没保存的改动。</summary>
    private SceneThemeInfo? CurrentScene
    {
        get
        {
            if (_scene is not { } s) return T("scene_theme") is { Length: > 0 } id ? new(id, id) : null;
            if (_sceneInfo is not { } known || !ReferenceEquals(known.Text, s.Text)) _sceneInfo = known = (s.Text, SceneThemes.Read(s.Text, s.Id));
            return known.Info;
        }
    }

    /// <summary>场景自己的颜色；主题没有指定的沿用用户的配色。没有启用场景或已自定义时为 null。</summary>
    private AppearanceColors? OwnSceneColors()
    {
        if (!SceneOwnsColors || F("scene_custom_colors") || CurrentScene?.Colors is not { } c) return null;
        AppearanceColors user = UserColors;
        return new(c.Panel ?? user.PanelBackground, c.Highlight ?? user.HighlightBackground, c.Text ?? user.Text,
            c.HighlightText ?? user.HighlightText, c.Label ?? user.Label, c.Comment ?? user.Comment);
    }

    /// <summary>第一次在场景下改颜色：先把场景的颜色整套接过来，没改的看上去不变。</summary>
    private void AdoptSceneColors()
    {
        if (OwnSceneColors() is not { } own) return;
        _customColors = own;
        if (CurrentScene?.Colors.Label != null) SetX("color_pager", "", save: false);   // 场景里箭头用序号的颜色
        SetX("color_ai_badge", "", save: false);
        foreach (string k in new[] { "color_highlight_label", "color_highlight_comment", "color_highlight_marker", "label_color_from", "comment_color_from" }) SetX(k, AppearanceExtras.DefaultOf(k), save: false);
        SetX("scene_custom_colors", true, save: false);
        Theme = "custom";
    }

    public void ResetSceneColors() => SetX("scene_custom_colors", false);

    /// <summary>灯光、投影、动画速度，都以主题原样为 100%。</summary>
    public double SceneLightPercent
    {
        get => Math.Round(N("scene_light") * 100);
        set => SetNumber("scene_light", value / 100);
    }

    public double SceneShadowPercent
    {
        get => Math.Round(N("scene_shadow") * 100);
        set => SetNumber("scene_shadow", value / 100);
    }

    public double SceneSpeedPercent
    {
        get => Math.Round(N("scene_speed") * 100);
        set => SetNumber("scene_speed", value / 100);
    }

    // ---------------------------------------------------------------- 排版和氛围

    private const string CardGrid = "card_grid";
    private static readonly string[] SceneTemplates = { "", "classic", "pill", CardGrid, "minimal_inline" };

    /// <summary>排版样式：0 默认，1 常规，2 胶囊，3 独立卡片，4 极简。</summary>
    public int SceneTemplateIndex
    {
        get => Math.Max(0, Array.IndexOf(SceneTemplates, _scene?.Template ?? ""));
        set
        {
            if (value < 0 || value >= SceneTemplates.Length || value == SceneTemplateIndex) return;
            SetWhole(false, s =>
            {
                s.Template = SceneTemplates[value];
                if (s.Template == CardGrid) s.SetSlot(SceneDocument.Item, true);   // 没有卡片时这个排版看不出来
            });
            NotifyMaterial();
        }
    }

    public string SceneAmbientColor => _scene?.AmbientColor ?? "#FFFFFF";

    public void SetSceneAmbientColor(string hex)
    {
        if (AppearanceHex.Normalize(hex) is not { Length: >= 7 } c) return;
        SetWhole(c[..7].Equals(SceneAmbientColor, StringComparison.OrdinalIgnoreCase), s => s.AmbientColor = c[..7]);
    }

    public double SceneAmbientPercent
    {
        get => Math.Round((_scene?.AmbientIntensity ?? 0) * 100);
        set => SetWhole(double.IsNaN(value) || value == SceneAmbientPercent, s => s.AmbientIntensity = Math.Round(value / 100, 4));
    }

    public double SceneGlarePercent
    {
        get => Math.Round((_scene?.Glare ?? 0) * 100);
        set => SetWhole(double.IsNaN(value) || value == SceneGlarePercent, s => s.Glare = Math.Round(value / 100, 4));
    }

    // ---------------------------------------------------------------- 输入码和推理标识的颜色

    /// <summary>没有单独设时，输入码同候选文字，推理标识同注释。</summary>
    public string ScenePreeditColor => _scene?.TextColor("preedit") ?? DisplayColors.Text;
    public string SceneMarkerColor =>
        MarkerFollowsComment ? DisplayColors.Comment : _scene?.TextColor("marker") ?? DisplayColors.Comment;

    /// <summary>改过场景的注释颜色后，推理标识跟着注释走（与候选窗 ApplySceneColors 相同）。</summary>
    private bool MarkerFollowsComment => SceneRecolored && _scene?.TextColor("comment") is { } own &&
        !own.Equals(DisplayColors.Comment, StringComparison.OrdinalIgnoreCase);

    public void SetSceneTextColor(string key, string hex)
    {
        if (AppearanceHex.Normalize(hex) is not { Length: >= 7 } c) return;
        c = c[..7];
        string comment = DisplayColors.Comment;
        bool pin = key == "marker" && MarkerFollowsComment && comment.Length == 7;
        SetWhole(c.Equals(key == "marker" ? SceneMarkerColor : ScenePreeditColor, StringComparison.OrdinalIgnoreCase), s =>
        {
            s.SetTextColor(key, c);
            if (pin) s.SetTextColor("comment", comment);   // 场景的注释颜色和现在的一致，标识才用得上自己的颜色
        });
    }

    private void SetWhole(bool same, Action<SceneDocument> change)
    {
        if (same || !SceneEditable) return;
        EditScene(change);
        NotifyWhole();
        OnPropertyChanged(nameof(SceneDraft));
    }

    private void NotifyWhole()
    {
        OnPropertyChanged(nameof(SceneTemplateIndex));
        OnPropertyChanged(nameof(ScenePreeditColor));
        OnPropertyChanged(nameof(SceneMarkerColor));
        OnPropertyChanged(nameof(SceneAmbientColor));
        OnPropertyChanged(nameof(SceneAmbientPercent));
        OnPropertyChanged(nameof(SceneGlarePercent));
        OnPropertyChanged(nameof(SceneContact));
        OnPropertyChanged(nameof(ReflectsEnvironment));
        OnPropertyChanged(nameof(EnvironmentStrength));
        OnPropertyChanged(nameof(EnvironmentRecolored));
        OnPropertyChanged(nameof(WindowTurn));
        OnPropertyChanged(nameof(WindowSize));
        OnPropertyChanged(nameof(EnvironmentSoft));
    }

    private void NotifyScene()
    {
        SyncScene();
        NotifyWhole();
        OnPropertyChanged(nameof(SceneEditable));
        NotifySceneActions();
        RebuildStructure();
        OnPropertyChanged(nameof(SceneActive));
        OnPropertyChanged(nameof(SceneInactive));
        OnPropertyChanged(nameof(SceneOwnsColors));
        OnPropertyChanged(nameof(SceneKeepsColors));
        OnPropertyChanged(nameof(PresetHint));
        OnPropertyChanged(nameof(SceneMoves));
        OnPropertyChanged(nameof(HasMotionSettings));
        OnPropertyChanged(nameof(NoMotionSettings));
        OnPropertyChanged(nameof(SceneRecolored));
        OnPropertyChanged(nameof(DisplayColors));
        OnPropertyChanged(nameof(AiBadgeDisplayColor));
        OnPropertyChanged(nameof(PagerDisplayColor));
        NotifyMaterial();
    }
}
