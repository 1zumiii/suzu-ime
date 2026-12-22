using System.Text;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 场景里的灯光、模型、光环和光晕。改动写进场景文件；内置场景第一次改动时自动另存一份自己的，之后都改这一份。
/// </summary>
public sealed partial class AppearanceViewModel
{
    /// <summary>当前场景的内容；没有选场景或文件读不出来时为 null。</summary>
    private SceneDocument? _scene;

    /// <summary>改过、还没写进文件的场景：编号到内容。随外观一起保存。</summary>
    private readonly Dictionary<string, string> _unsavedScenes = new(StringComparer.OrdinalIgnoreCase);

    /// <summary>这次打开后另存出来的。撤销到另存之前时一并删掉，不在资源库里留下没用过的场景。</summary>
    private readonly HashSet<string> _createdScenes = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> _droppedScenes = new(StringComparer.OrdinalIgnoreCase);

    private string? ScenesDir => UserDir is { } dir ? Path.Combine(dir, "scenes") : null;

    /// <summary>可以改场景里的部件。</summary>
    public bool SceneEditable => SceneActive && CanChangeTheme && _scene != null && ScenesDir != null;

    /// <summary>当前是自己的场景，可以改名和删除。</summary>
    public bool SceneIsOwn => SceneActive && _scene?.IsOwn == true;

    /// <summary>给预览用的场景内容，让还没保存的改动立即显示。不是自己的场景时为空。</summary>
    public (string Id, string Text) SceneDraft => _scene is { IsOwn: true } s ? (s.Id, s.Text) : ("", "");

    public string SceneName
    {
        get => _scene?.Name ?? "";
        set
        {
            string name = (value ?? "").Trim();
            if (!SceneIsOwn || name.Length is 0 or > 40 || name == SceneName)
            {
                OnPropertyChanged(nameof(SceneName));
                return;
            }
            EditScene(s => s.Name = name);
            RebuildSceneChoices();
            OnPropertyChanged(nameof(SceneSummary));
            OnPropertyChanged(nameof(SceneName));
        }
    }

    // ---------------------------------------------------------------- 读取、另存、写回

    /// <summary>让 <see cref="_scene"/> 跟上当前选的场景。reload 时重读文件（没保存的改动优先）。</summary>
    private void SyncScene(bool reload = false)
    {
        string id = T("scene_theme");
        if (!reload && string.Equals(_scene?.Id ?? "", id, StringComparison.OrdinalIgnoreCase)) return;
        string? before = _scene?.BaseId;
        int count = _scene?.Parts.Count ?? 0;
        _scene = id.Length == 0 ? null : ReadScene(id);
        // 换成别的场景，或者撤销了增删之后，同一个序号就不是原来那个部件了
        if (SelectedElement == CanvasElement.ScenePart && (_scene?.BaseId != before || _scene?.Parts.Count != count || _scene?.Parts.Contains(SelectedPart) != true))
            Select(new(CanvasElement.Scene));
        RebuildStructure();
        NotifyScenePart();
        OnPropertyChanged(nameof(SceneName));
    }

    private SceneDocument? ReadScene(string id)
    {
        if (_unsavedScenes.TryGetValue(id, out string? text)) return SceneDocument.Parse(id, text);
        try
        {
            return SceneThemes.Find(UserDir, id) is { } file ? SceneDocument.Parse(id, File.ReadAllText(file)) : null;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    /// <summary>改当前场景。不是自己的先另存一份并换上；配色等其他设置不变。</summary>
    private void EditScene(Action<SceneDocument> change)
    {
        if (!_loaded) return;
        if (SceneStartable)
        {
            StartScene(change);
            return;
        }
        if (!SceneEditable) return;
        if (!_scene!.IsOwn)
        {
            AdoptScene(_scene.Fork(SceneNames()), change);
        }
        else
        {
            change(_scene);
            _unsavedScenes[_scene.Id] = _scene.Text;
        }
        ScheduleSave();
    }

    private List<string> SceneNames() => _scenes.Select(s => s.Name).ToList();

    /// <summary>换上一份刚另存出来的场景。</summary>
    private void AdoptScene(SceneDocument own, Action<SceneDocument> change)
    {
        _scene = own;
        _createdScenes.Add(own.Id);
        change(own);
        _unsavedScenes[own.Id] = own.Text;
        SetX("scene_theme", own.Id, save: false);
        RebuildSceneChoices();
        NotifyScene();
        OnPropertyChanged(nameof(SceneSummary));
        OnPropertyChanged(nameof(SceneName));
    }

    /// <summary>没有选场景，但可以从当前的候选框起一份。</summary>
    private bool SceneStartable => _loaded && CanChangeTheme && ScenesDir != null && T("scene_theme").Length == 0;

    /// <summary>新建一份空白场景：只有原版候选框，颜色跟随当前配色，样子和普通样式一样。</summary>
    public void NewScene()
    {
        if (!_loaded || !CanChangeTheme || ScenesDir == null) return;
        StartScene(_ => { });
        Select(new(CanvasElement.Scene));
    }

    private void StartScene(Action<SceneDocument> change)
    {
        double border = BorderPerSide ? BorderSides.Max(N) : BorderWidth;
        var look = new BlankLook(border, BorderColor, T("shadow_mode") != "none", HighlightShadow);
        SetX("scene_custom_colors", false, save: false);
        AdoptScene(SceneDocument.Blank(look, SceneNames()), change);
        NotifyScenePart();
        ScheduleSave();
        if (HasBackground && DecorationsEnabled)
            Feedback.Show(FeedbackSeverity.Informational, "已新建场景", "背景图片在场景里不显示。撤销即可回到原来的样子。");
    }

    /// <summary>保存外观，先写它引用的场景文件：反过来的话，候选窗会短暂找不到场景。</summary>
    private async Task<(bool Ok, string? Error)> SaveLookAsync(Models.AppearanceSettings settings)
    {
        try
        {
            await FlushScenesAsync();
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return (false, "场景文件写入失败：" + ex.Message);
        }
        var (ok, error) = await _service.SaveAppearanceAsync(settings);
        if (ok)
        {
            foreach (string id in _droppedScenes.ToList()) DeleteSceneFile(id);
            _droppedScenes.Clear();
        }
        return (ok, error);
    }

    private async Task FlushScenesAsync()
    {
        foreach (var (id, text) in _unsavedScenes.ToList())
        {
            if (ScenesDir is not { } dir) break;
            await Task.Run(() => WriteScene(dir, id, text));
            if (_unsavedScenes.TryGetValue(id, out string? now) && ReferenceEquals(now, text)) _unsavedScenes.Remove(id);
        }
    }

    /// <summary>当前用的自制场景，打进外观包用；内置场景返回 null。</summary>
    private Func<PackagedScene?> SceneToPackage()
    {
        string id = T("scene_theme"), unsaved = SceneDraft.Text;
        return () => UserDir is { } dir ? ScenePackage.Collect(dir, id, unsaved) : null;
    }

    private static void WriteScene(string dir, string id, string text)
    {
        Directory.CreateDirectory(dir);
        string path = Path.Combine(dir, id + ".json"), tmp = path + ".tmp";
        File.WriteAllText(tmp, text, new UTF8Encoding(false));
        File.Move(tmp, path, overwrite: true);
    }

    private void DeleteSceneFile(string id)
    {
        _unsavedScenes.Remove(id);
        try
        {
            if (ScenesDir is { } dir) File.Delete(Path.Combine(dir, id + ".json"));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            // 删不掉只是资源库里多一项，用户可以再删
        }
    }

    /// <summary>删掉当前这份自己的场景，换回它原来的场景。</summary>
    public async Task DeleteSceneAsync()
    {
        if (!SceneIsOwn || !SceneEditable) return;
        string id = _scene!.Id, back = _scene.BaseId;
        SetX("scene_theme", _scenes.Any(s => s.Id.Equals(back, StringComparison.OrdinalIgnoreCase)) ? back : "", save: false);
        _unsavedScenes.Remove(id);
        if (!await SaveNowAsync()) return;
        DeleteSceneFile(id);
        ResetHistory();   // 撤销记录里还引用着删掉的场景
        PruneModels();
        RebuildSceneChoices();
    }

    // ---------------------------------------------------------------- 选中的部件

    /// <summary><see cref="SelectedElement"/> 为 ScenePart 时，选中的是哪一个。</summary>
    public ScenePartId SelectedPart { get; private set; }

    public ScenePartKind PartKind => SelectedElement == CanvasElement.ScenePart ? SelectedPart.Kind : ScenePartKind.None;

    /// <summary>画布上灯光标记的颜色。</summary>
    public string PartColorOf(ScenePartId part) => _scene?.String(part, "color", "#FFFFFF") ?? "#FFFFFF";

    /// <summary>拖动部件，参数见 <see cref="SceneDocument.Move"/>。</summary>
    public void MovePart(ScenePartId part, double x, double y, double w, double h)
    {
        EditSceneParts(part, (s, p) => s.Move(p, x, y, w, h));
        NotifyScenePart();
    }

    // ---------------------------------------------------------------- 一体的部件

    /// <summary>位置、大小、倾斜和跟随，与重合的部件一起改。选中别的部件时恢复为打开。</summary>
    [ObservableProperty]
    private bool _partLinked = true;

    private IReadOnlyList<ScenePartId> LinkedParts =>
        PartKind != ScenePartKind.None && _scene != null ? _scene.Linked(SelectedPart) : Array.Empty<ScenePartId>();

    public bool PartHasLinks => LinkedParts.Count > 0;
    public string PartLinkSummary => "位置、大小和倾斜：" + string.Join("、", LinkedParts.Select(p => _scene!.NameOf(p)));

    /// <summary>画布点选用，见 <see cref="SceneDocument.IsSparse"/>。</summary>
    public bool IsSparsePart(ScenePartId part) => _scene?.IsSparse(part) == true;

    private void EditSceneParts(ScenePartId part, Action<SceneDocument, ScenePartId> change)
    {
        EditScene(s =>
        {
            List<ScenePartId> all = PartLinked ? s.Linked(part).Prepend(part).ToList() : new() { part };
            foreach (ScenePartId p in all) change(s, p);
        });
    }

    private void SetPartShown(ScenePartId part, bool shown)
    {
        if (_scene == null || _scene.IsHidden(part) != shown) return;
        EditScene(s => s.SetHidden(part, !shown));
        NotifyScenePart();
    }

    /// <summary>清理没有场景在用的已导入模型。只在没有撤销记录时做，撤销可能还要用到它们。</summary>
    private void PruneModels()
    {
        if (ScenesDir is { } dir && _undo.Count == 0 && _redo.Count == 0) SceneModels.Prune(dir, _unsavedScenes.Values);
    }

    private static readonly string[] PartProperties =
    {
        nameof(PartHasLinks), nameof(PartLinkSummary), nameof(PartName), nameof(PartArc), nameof(PartHasArc), nameof(PartTrail),
        nameof(SceneMoves), nameof(HasMotionSettings), nameof(NoMotionSettings),
        nameof(PartKind), nameof(PartShown), nameof(PartAnchorIndex), nameof(PartColor), nameof(PartStrength), nameof(PartHeight),
        nameof(PartSize), nameof(PartTilt), nameof(PartTurn), nameof(PartLayerIndex), nameof(PartScaleX), nameof(PartScaleY),
        nameof(PartFixedSize), nameof(PartProportional), nameof(PartDiameter), nameof(PartLine), nameof(PartOpacity),
        nameof(PartFront), nameof(PartBack), nameof(SceneDraft),
        nameof(PartLightWidth), nameof(PartLightHeight), nameof(PartIsHalo), nameof(PartPulsePhase), nameof(PartSwayPhaseX), nameof(PartSwayPhaseY),
        nameof(PartRingGlow), nameof(PartCount), nameof(PartStart), nameof(PartTicks), nameof(PartYaw), nameof(PartRoll),
        nameof(PartMotionSummary), nameof(PartPulses), nameof(PartPulseAmount), nameof(PartPulsePeriod), nameof(PartSways), nameof(PartSwaysByRatio),
        nameof(PartSwaysByDistance), nameof(PartSwayX), nameof(PartSwayY), nameof(PartSwayPeriod),
    };

    private void NotifyScenePart()
    {
        foreach (string name in PartProperties) OnPropertyChanged(name);
        NotifyMaterial();
    }

    private double PartNumber(string key, double fallback, int index = -1) => _scene?.Number(SelectedPart, key, fallback, index) ?? fallback;

    /// <summary>改选中部件的一项。控件回传同样的值时什么也不做，免得只是看一眼就另存了一份。</summary>
    private void SetPart(bool same, Action<SceneDocument, ScenePartId> change, bool shared = false)
    {
        if (same || PartKind == ScenePartKind.None) return;
        ScenePartId part = SelectedPart;
        if (shared) EditSceneParts(part, change);
        else EditScene(s => change(s, part));
        NotifyScenePart();
    }

    private void SetPartNumber(double now, double value, string key, double unit = 1, bool shared = false) =>
        SetPart(double.IsNaN(value) || now == value, (s, p) => s.SetNumber(p, key, Math.Round(value * unit, 4)), shared);

    private void SetPartItem(double now, double value, string key, int index, double unit, params double[] defaults) =>
        SetPart(double.IsNaN(value) || now == value, (s, p) => s.SetNumber(p, key, index, Math.Round(value * unit, 4), defaults),
            shared: key == "size");

    /// <summary>部件的名字；清空就按种类和序号叫。</summary>
    public string PartName
    {
        get => PartKind != ScenePartKind.None && _scene?.Parts.Contains(SelectedPart) == true ? _scene.NameOf(SelectedPart) : "";
        set
        {
            string name = (value ?? "").Trim();
            SetPart(name == PartName, (s, p) =>
            {
                if (name.Length == 0) s.Remove(p, "name");
                else s.SetString(p, "name", name);
            });
            RebuildStructure();
            OnPropertyChanged(nameof(PartName));   // 去掉了首尾空格或清空时，让输入框显示实际的名字
        }
    }

    public bool PartShown
    {
        get => _scene?.IsHidden(SelectedPart) != true;
        set
        {
            if (PartKind != ScenePartKind.None) SetPartShown(SelectedPart, value);
        }
    }

    /// <summary>跟随：0 候选框，1 选中候选。</summary>
    public int PartAnchorIndex
    {
        get => _scene?.String(SelectedPart, "anchor", "panel") == "selected" ? 1 : 0;
        set => SetPart(value is not (0 or 1) || value == PartAnchorIndex, (s, p) => s.SetString(p, "anchor", value == 1 ? "selected" : "panel"), shared: true);
    }

    public string PartColor => PartColorOf(SelectedPart);

    /// <summary>场景的颜色没有不透明度，取色器给的只留前六位。</summary>
    public void SetPartColor(string hex)
    {
        if (Models.AppearanceHex.Normalize(hex) is not { Length: >= 7 } c) return;
        c = c[..7];
        SetPart(c.Equals(PartColor, StringComparison.OrdinalIgnoreCase), (s, p) => s.SetString(p, "color", c));
    }

    /// <summary>灯光亮度，百分比。</summary>
    public double PartStrength
    {
        get => Math.Round(PartNumber("intensity", 1) * 100);
        set => SetPartNumber(PartStrength, value, "intensity", 0.01);
    }

    /// <summary>灯光离候选框的高度：越高照得越匀，越低明暗越分明。</summary>
    public double PartHeight
    {
        get => Math.Round(PartNumber("position", 60, 2));
        set => SetPartItem(PartHeight, value, "position", 2, 1, 0.5, 0, 60);
    }

    /// <summary>发光面的宽高：越大光越柔，0 为一个点。</summary>
    public double PartLightWidth
    {
        get => PartKind == ScenePartKind.Light ? Math.Round(PartNumber("size", 0, 0)) : 0;
        set => SetPartItem(PartKind == ScenePartKind.Light ? PartLightWidth : value, value, "size", 0, 1, 0, 0);
    }

    public double PartLightHeight
    {
        get => PartKind == ScenePartKind.Light ? Math.Round(PartNumber("size", 0, 1)) : 0;
        set => SetPartItem(PartKind == ScenePartKind.Light ? PartLightHeight : value, value, "size", 1, 1, 0, 0);
    }

    public double PartSize
    {
        get => Math.Round(PartNumber("size", 24));
        set => SetPartNumber(PartSize, value, "size");
    }

    /// <summary>光环在画面里倾斜；模型前后倾。</summary>
    public double PartTilt
    {
        get => Math.Round(PartKind == ScenePartKind.Model ? PartNumber("rotation", 0, 0) : PartNumber("tilt", 0));
        set
        {
            if (PartKind == ScenePartKind.Model) SetPartItem(PartTilt, value, "rotation", 0, 1, 0, 0, 0);
            else SetPartNumber(PartTilt, value, "tilt", shared: true);
        }
    }

    /// <summary>每秒转多少度，负数为反方向。</summary>
    public double PartTurn
    {
        get => Math.Round(PartKind == ScenePartKind.Model ? PartNumber("spin", 0, 1) : PartNumber("speed", 0));
        set
        {
            if (PartKind == ScenePartKind.Model) SetPartItem(PartTurn, value, "spin", 1, 1, 0, 0, 0);
            else SetPartNumber(PartTurn, value, "speed");
        }
    }

    /// <summary>模型在候选框的前面还是后面。</summary>
    public int PartLayerIndex
    {
        get => _scene?.String(SelectedPart, "layer", "front") == "back" ? 1 : 0;
        set => SetPart(value is not (0 or 1) || value == PartLayerIndex, (s, p) => s.SetString(p, "layer", value == 1 ? "back" : "front"));
    }

    /// <summary>光环和光晕的宽高，相对所跟随的矩形的百分比。</summary>
    public double PartScaleX
    {
        get => PartScale(0);
        set => SetPartItem(PartScaleX, value, "size", 0, 0.01, 1, 1);
    }

    public double PartScaleY
    {
        get => PartScale(1);
        set => SetPartItem(PartScaleY, value, "size", 1, 0.01, 1, 1);
    }

    private double PartScale(int index) =>
        PartKind is ScenePartKind.Ring or ScenePartKind.Halo ? Math.Round(PartNumber("size", 1, index) * 100) : 100;

    /// <summary>光晕是固定大小，不随候选框变。</summary>
    public bool PartFixedSize
    {
        get => PartKind == ScenePartKind.Halo && _scene?.Has(SelectedPart, "diameter") == true;
        set => SetPart(PartKind != ScenePartKind.Halo || value == PartFixedSize, (s, p) =>
        {
            if (value) s.SetNumber(p, "diameter", 60);
            else s.Remove(p, "diameter");
        });
    }

    public bool PartIsHalo => PartKind == ScenePartKind.Halo;
    public bool PartProportional => PartKind is ScenePartKind.Ring or ScenePartKind.Halo && !PartFixedSize;

    public double PartDiameter
    {
        get => Math.Round(PartNumber("diameter", 60));
        set => SetPart(double.IsNaN(value) || !PartFixedSize || value == PartDiameter, (s, p) => s.SetNumber(p, "diameter", value));
    }

    public double PartLine
    {
        get => PartNumber("width", 1);
        set => SetPartNumber(PartLine, value, "width");
    }

    /// <summary>光环每一段的长度，360 度是整圈。画成刻度的光环没有长度。</summary>
    public double PartArc
    {
        get => Math.Round(PartNumber("arc", 360));
        set => SetPartNumber(PartArc, value, "arc");
    }

    public bool PartHasArc => PartKind == ScenePartKind.Ring && PartNumber("ticks", 0) == 0;

    /// <summary>光环沿转动方向的后面逐渐变淡，像流星。</summary>
    public bool PartTrail
    {
        get => _scene?.Flag(SelectedPart, "trail") == true;
        set => SetPart(value == PartTrail, (s, p) => s.SetFlag(p, "trail", value));
    }

    // ---------------------------------------------------------------- 光环的细节

    /// <summary>向外的柔光，0 为没有。</summary>
    public double PartRingGlow
    {
        get => PartNumber("glow", 0);
        set => SetPart(double.IsNaN(value) || value == PartRingGlow, (s, p) => SetOrRemove(s, p, "glow", value));
    }

    /// <summary>沿环等分成几段。</summary>
    public double PartCount
    {
        get => Math.Round(PartNumber("count", 1));
        set => SetPartNumber(PartCount, Math.Max(1, Math.Round(value)), "count");
    }

    public double PartStart
    {
        get => Math.Round(PartNumber("start", 0));
        set => SetPartNumber(PartStart, value, "start");
    }

    /// <summary>大于 0 时画成这么长的刻度。</summary>
    public double PartTicks
    {
        get => PartNumber("ticks", 0);
        set => SetPart(double.IsNaN(value) || value == PartTicks, (s, p) => SetOrRemove(s, p, "ticks", value));
    }

    private static void SetOrRemove(SceneDocument s, ScenePartId p, string key, double value)
    {
        if (value > 0) s.SetNumber(p, key, value);
        else s.Remove(p, key);
    }

    /// <summary>模型绕竖轴、在画面里转过的角度。</summary>
    public double PartYaw
    {
        get => Math.Round(PartNumber("rotation", 0, 1));
        set => SetPartItem(PartYaw, value, "rotation", 1, 1, 0, 0, 0);
    }

    public double PartRoll
    {
        get => Math.Round(PartNumber("rotation", 0, 2));
        set => SetPartItem(PartRoll, value, "rotation", 2, 1, 0, 0, 0);
    }

    public void CenterPart(int axis) => SetPart(false, (s, p) => s.Center(p, axis), shared: true);

    // ---------------------------------------------------------------- 呼吸和摆动

    public string PartMotionSummary => Listed((PartPulses, "呼吸"), (PartSways, "摆动"));

    public bool PartPulses
    {
        get => PartKind != ScenePartKind.None && _scene?.Has(SelectedPart, "pulse") == true;
        set => SetPart(value == PartPulses, (s, p) => s.SetMove(p, "pulse", value));
    }

    public double PartPulseAmount
    {
        get => Math.Round(MoveNumber("pulse", "amount") * 100);
        set => SetMoveNumber(PartPulseAmount, value, "pulse", "amount", 0.01);
    }

    public double PartPulsePeriod
    {
        get => MoveNumber("pulse", "period");
        set => SetMoveNumber(PartPulsePeriod, value, "pulse", "period", 1);
    }

    /// <summary>几个部件用同样的周期时，错开起点；一个周期是 360 度。</summary>
    public double PartPulsePhase
    {
        get => Math.Round(MoveNumber("pulse", "phase"));
        set => SetMoveNumber(PartPulsePhase, value, "pulse", "phase", 1);
    }

    public double PartSwayPhaseX
    {
        get => Math.Round(MoveNumber("motion", "phase", 0));
        set => SetMoveNumber(PartSwayPhaseX, value, "motion", "phase", 1, 0);
    }

    public double PartSwayPhaseY
    {
        get => Math.Round(MoveNumber("motion", "phase", 1));
        set => SetMoveNumber(PartSwayPhaseY, value, "motion", "phase", 1, 1);
    }

    public bool PartSways
    {
        get => PartKind != ScenePartKind.None && _scene?.Has(SelectedPart, "motion") == true;
        set => SetPart(value == PartSways, (s, p) => s.SetMove(p, "motion", value));
    }

    /// <summary>灯光按跟随矩形的百分比摆，其余按 px；界面上是两组滑块，只显示对应的一组。</summary>
    public bool PartSwaysByRatio => PartSways && PartKind == ScenePartKind.Light;
    public bool PartSwaysByDistance => PartSways && PartKind != ScenePartKind.Light;
    private double SwayUnit => PartKind == ScenePartKind.Light ? 0.01 : 1;

    public double PartSwayX
    {
        get => Math.Round(MoveNumber("motion", "amplitude", 0) / SwayUnit, 1);
        set => SetMoveNumber(PartSwayX, value, "motion", "amplitude", SwayUnit, 0);
    }

    public double PartSwayY
    {
        get => Math.Round(MoveNumber("motion", "amplitude", 1) / SwayUnit, 1);
        set => SetMoveNumber(PartSwayY, value, "motion", "amplitude", SwayUnit, 1);
    }

    public double PartSwayPeriod
    {
        get => MoveNumber("motion", "period");
        set => SetMoveNumber(PartSwayPeriod, value, "motion", "period", 1);
    }

    private double MoveNumber(string group, string key, int index = -1) => _scene?.MoveNumber(SelectedPart, group, key, 0, index) ?? 0;

    private void SetMoveNumber(double now, double value, string group, string key, double unit, int index = -1) =>
        SetPart(double.IsNaN(value) || now == value, (s, p) => s.SetMoveNumber(p, group, key, Math.Round(value * unit, 4), index));

    public double PartOpacity
    {
        get => Math.Round(PartKind == ScenePartKind.Halo ? PartNumber("opacity", 1) * 100 : 100);
        set => SetPartNumber(PartOpacity, value, "opacity", 0.01);
    }

    /// <summary>光环前半圈和后半圈的不透明度。</summary>
    public double PartFront
    {
        get => Math.Round(PartNumber("opacity", 1, 1) * 100);
        set => SetPartItem(PartFront, value, "opacity", 1, 0.01, 1, 1);
    }

    public double PartBack
    {
        get => Math.Round(PartNumber("opacity", 1, 0) * 100);
        set => SetPartItem(PartBack, value, "opacity", 0, 0.01, 1, 1);
    }
}
