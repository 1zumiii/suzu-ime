using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 改场景时存到哪里。内置的和别人的场景只读，改动存成草稿：每个场景最多一份，立即生效、重启还在，切走再回来仍是改过的样子；
/// 可以恢复默认，或者另存成自己的。自己保存的场景直接改。
/// </summary>
public sealed partial class AppearanceViewModel
{
    private const string NewSceneName = "我的场景";

    /// <summary>当前是自己保存的场景，可以改名。</summary>
    public bool SceneIsOwn => SceneActive && _scene?.Owner == SceneOwner.Own;

    /// <summary>当前是改过的只读场景，可以恢复默认。原来的场景已经不在时没有默认可以恢复。</summary>
    public bool SceneCanRestore => SceneActive && _scene?.Owner == SceneOwner.Draft && SceneAt(SceneIndex)?.DraftId != null;

    /// <summary>“···”里有事可做。</summary>
    public bool SceneHasMenu => SceneAt(SceneIndex) is { Target.Length: > 0 };
    public bool SceneCanSaveAs => SceneEditable;

    /// <summary>自己保存的才能改名；来源已经不在的草稿只能另存或删除。</summary>
    public bool CanRename(SceneEntry scene) => scene.Id.Length > 0 && SceneDocument.Identify(scene.Id).Owner == SceneOwner.Own;

    private void NotifySceneActions()
    {
        OnPropertyChanged(nameof(SceneIsOwn));
        OnPropertyChanged(nameof(SceneCanRestore));
        OnPropertyChanged(nameof(SceneHasMenu));
        OnPropertyChanged(nameof(SceneCanSaveAs));
        OnPropertyChanged(nameof(SceneSummary));
        OnPropertyChanged(nameof(HasOtherScenes));
        OnPropertyChanged(nameof(SceneName));
    }

    /// <summary>没有选场景，但可以从当前的候选框起一份。</summary>
    private bool SceneStartable => _loaded && CanChangeTheme && ScenesDir != null && T("scene_theme").Length == 0;

    /// <summary>改当前场景。只读的先起一份草稿并换上；没有场景时从当前的候选框起。配色等其他设置不变。</summary>
    private void EditScene(Action<SceneDocument> change)
    {
        if (!_loaded) return;
        if (SceneStartable)
        {
            StartScene(SceneDocument.Blank(ToSettings(), NewSceneName).Draft(), change);
            return;
        }
        if (!SceneEditable) return;
        if (_scene!.Owner == SceneOwner.Original)
        {
            AdoptScene(_scene.Draft(), change);
        }
        else
        {
            change(_scene);
            _unsavedScenes[_scene.Id] = _scene.Text;
        }
        ScheduleSave();
    }

    private List<string> SceneNames() => _scenes.Select(s => s.Name).ToList();

    /// <summary>换上刚起的草稿或刚存出来的场景。</summary>
    private void AdoptScene(SceneDocument next, Action<SceneDocument> change)
    {
        if (next.Owner == SceneOwner.Draft) KeepOldDraft(next.Id);
        else _createdScenes.Add(next.Id);
        _droppedScenes.Remove(next.Id);
        _scene = next;
        change(next);
        _unsavedScenes[next.Id] = next.Text;
        SetX("scene_theme", next.Id, save: false);
        RebuildSceneChoices();
        NotifyScene();
    }

    /// <summary>
    /// 从原样重新改起，而这个场景已经有一份草稿（例如应用外观包后又回到原样）：旧的存成自己的场景，不直接盖掉。
    /// </summary>
    private void KeepOldDraft(string id)
    {
        if (!DraftExists(id) || ReadScene(id) is not { } old) return;
        SceneDocument kept = old.SaveAs(SceneDocument.UniqueName(old.Name, SceneNames()));
        _unsavedScenes[kept.Id] = kept.Text;
        if (_settled is { } before) _settled = before with { Drafted = false };
        Feedback.Show(FeedbackSeverity.Informational, "之前的修改已另存", $"在“场景”图层的“以前做的场景”里，名为“{kept.Name}”。");
    }

    private bool DraftExists(string id) =>
        !_droppedScenes.Contains(id) && (_unsavedScenes.ContainsKey(id) || (ScenesDir is { } dir && File.Exists(Path.Combine(dir, id + ".json"))));

    /// <summary>这个场景（或它的来源）现在有没有草稿，记进撤销记录。</summary>
    private static string DraftIdFor(string id) =>
        SceneDocument.DraftIdOf(id.Length == 0 ? SceneDocument.BlankId : SceneDocument.Identify(id).BaseId);

    /// <summary>不再要的场景：下次保存时删掉文件，在那之前撤销还能找回。</summary>
    private void DropScene(string id)
    {
        if (!DraftExists(id)) return;
        _droppedScenes.Add(id);
        _unsavedScenes.Remove(id);
    }

    /// <summary>新建一份空白场景：只有原版候选框，颜色跟随当前配色，样子和普通样式一样。</summary>
    public void NewScene()
    {
        if (!_loaded || !CanChangeTheme || ScenesDir == null) return;
        StartScene(SceneDocument.Blank(ToSettings(), NewSceneName).SaveAs(SceneDocument.UniqueName(NewSceneName, SceneNames())), _ => { });
        Select(new(CanvasElement.Scene));
    }

    private void StartScene(SceneDocument blank, Action<SceneDocument> change)
    {
        SetX("scene_custom_colors", false, save: false);
        AdoptScene(blank, change);
        NotifyScenePart();
        ScheduleSave();
        if (HasBackground && DecorationsEnabled)
            Feedback.Show(FeedbackSeverity.Informational, "已切换到场景", "背景图片在场景里不显示。撤销即可回到原来的样子。");
    }

    /// <summary>丢掉对当前场景的修改，回到原样。可以撤销。</summary>
    public void RestoreScene()
    {
        if (!SceneCanRestore || !CanChangeTheme) return;
        string back = SceneAt(SceneIndex)!.Id;
        DropScene(_scene!.Id);
        SetX("scene_custom_colors", false, save: false);
        SetX("scene_theme", back, save: false);
        RebuildSceneChoices();
        ScheduleSave();
    }

    /// <summary>去掉场景效果，回到普通样式；场景文件还在。可以撤销。</summary>
    public void RemoveScene()
    {
        if (!_loaded || !CanChangeTheme || T("scene_theme").Length == 0) return;
        SetX("scene_custom_colors", false, save: false);
        SetX("scene_theme", "", save: false);
        RebuildSceneChoices();
        ScheduleSave();
    }

    /// <summary>“另存为”的默认名称。</summary>
    public string SuggestedSceneName => SceneDocument.UniqueName(SceneName, SceneNames());

    /// <summary>把当前场景存成自己的一份并换上。改过的只读场景随之恢复原样。可以撤销。</summary>
    public void SaveSceneAs(string name)
    {
        name = name.Trim();
        if (!SceneCanSaveAs || name.Length is 0 or > 40) return;
        SceneDocument from = _scene!;
        SceneDocument own = from.SaveAs(SceneDocument.UniqueName(name, SceneNames()));
        if (SceneCanRestore) DropScene(from.Id);
        AdoptScene(own, _ => { });
        NotifyScenePart();
        ScheduleSave();
    }

    /// <summary>删掉自己保存的一个场景。正在用时换回它的来源。</summary>
    public async Task DeleteSceneAsync(string? id = null)
    {
        id ??= T("scene_theme");
        if (!_loaded || !CanChangeTheme || _scenes.FirstOrDefault(e => Uses(e, id)) is not { CanDelete: true }) return;
        if (T("scene_theme").Equals(id, StringComparison.OrdinalIgnoreCase))
        {
            string from = SceneDocument.Identify(id).BaseId;
            SceneEntry? back = _scenes.FirstOrDefault(e => e.Id.Equals(from == SceneDocument.BlankId ? "" : from, StringComparison.OrdinalIgnoreCase));
            SetX("scene_theme", back?.Target ?? "", save: false);
            _unsavedScenes.Remove(id);
            if (!await SaveNowAsync()) return;
        }
        DeleteSceneFile(id);
        ResetHistory();   // 撤销记录里可能还引用着删掉的场景
        PruneModels();
        RebuildSceneChoices();
    }

    // ---------------------------------------------------------------- 主灯

    /// <summary>选材质、加模型时顺带放的主灯：在哪个场景里，原来的环境光。说明一直显示到选中别的元素。</summary>
    private (string Scene, double Ambient)? _addedLight;

    private static readonly ScenePartId FirstLight = new(ScenePartKind.Light, 0);

    public bool LightAdded => _addedLight is { } l && _scene is { } s && s.Id == l.Scene && s.Parts.Count(p => p.Kind == ScenePartKind.Light) == 1;

    public string LightNotice => _addedLight is { } l && _scene is { } s && l.Ambient != s.AmbientIntensity
        ? $"已添加主灯，环境光从 {l.Ambient * 100:0}% 调到 {s.AmbientIntensity * 100:0}%。" : "已添加主灯。";

    /// <summary>没有灯又需要灯时放一盏，返回放在哪；ambient 是放之前的环境光。</summary>
    private static ScenePartId LightUp(SceneDocument s, ref double? ambient)
    {
        double before = s.AmbientIntensity;
        ScenePartId added = s.AddMainLight();
        if (added.Kind == ScenePartKind.Light) ambient = before;
        return added;
    }

    /// <summary>最近一次顺带放的主灯和当时的环境光，换回不需要灯的材质时据此还原。</summary>
    private (string Scene, string Light, double Before, double After)? _autoLight;

    /// <summary>
    /// 顺带放的主灯不再需要时去掉，环境光调回原来的。灯或环境光自己调过、又加了别的灯或模型、别处还有要灯的材质时不动。
    /// </summary>
    private void DropAutoLight(SceneDocument s)
    {
        if (_autoLight is not { } l || l.Scene != s.Id || s.AmbientIntensity != l.After || s.PartText(FirstLight) != l.Light) return;
        if (s.Parts.Count(p => p.Kind == ScenePartKind.Light) != 1 || s.Parts.Any(p => p.Kind == ScenePartKind.Model)) return;
        if (new[] { SceneDocument.Panel, SceneDocument.Item, SceneDocument.Header, SceneDocument.Selected }.Any(slot => s.HasSlot(slot) &&
            (s.MaterialNumber(slot, "thickness") > 0 || s.MaterialNumber(slot, "roughness") < 1))) return;
        s.Delete(FirstLight);
        s.AmbientIntensity = l.Before;
        _autoLight = null;
    }

    private void NoteLight(double? ambient)
    {
        if (ambient is { } before && _scene is { } lit) _autoLight = (lit.Id, lit.PartText(FirstLight), before, lit.AmbientIntensity);
        _addedLight = ambient is { } a && _scene is { } s ? (s.Id, a) : null;
        NotifyLight();
    }

    private void NotifyLight()
    {
        OnPropertyChanged(nameof(LightAdded));
        OnPropertyChanged(nameof(LightNotice));
        OnPropertyChanged(nameof(MaterialNeedsLight));
    }

    /// <summary>当前材质要有灯才看得出来，而场景里没有。</summary>
    public bool MaterialNeedsLight => HasMaterial && SceneEditable && _scene!.Unlit &&
        (Raw("roughness") < 1 || Raw("thickness") > 0 || Raw("grain") > 0 || Raw("metal") > 0);

    public void AddMainLight()
    {
        if (!SceneEditable || !_scene!.Unlit) return;
        double? ambient = null;
        EditScene(s => LightUp(s, ref ambient));
        PartsChanged();
        NoteLight(ambient);
    }

    /// <summary>去掉刚才顺带放的主灯，环境光调回原来的。</summary>
    public void RemoveAddedLight()
    {
        if (!LightAdded || _addedLight is not { } l) return;
        EditScene(s =>
        {
            s.Delete(FirstLight);
            if (s.AmbientIntensity != l.Ambient) s.AmbientIntensity = l.Ambient;
        });
        PartsChanged();
        NoteLight(null);
    }
}
