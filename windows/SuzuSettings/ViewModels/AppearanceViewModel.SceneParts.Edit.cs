using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>新增、复制和删除场景里的部件，导入模型。都能撤销。</summary>
public sealed partial class AppearanceViewModel
{
    /// <summary>新增一个灯光、光环或光晕，放在看得见的默认位置并选中它。</summary>
    public void AddPart(ScenePartKind kind)
    {
        double? ambient = null;
        AddPart(kind, s =>
            // 空白场景的第一盏灯：连环境光一起配好，否则浅色底板上看不出变化
            kind == ScenePartKind.Light && s.FollowsUserColors && LightUp(s, ref ambient) is { Kind: ScenePartKind.Light } first ? first : s.Add(kind));
        NoteLight(ambient);
    }

    /// <summary>新增一个模型。file 是场景目录或安装目录里的 .glb 文件名。</summary>
    public void AddModel(string file, string name, SceneModels.Glass look = default)
    {
        double? ambient = null;
        AddPart(ScenePartKind.Model, s =>
        {
            LightUp(s, ref ambient);
            return s.AddModel(file, name, look);
        });
        NoteLight(ambient);
    }

    /// <summary>导入一个 .glb 并放进场景。check 由引擎检查内容，返回 null 表示可用，否则是原因。</summary>
    public async Task ImportModelAsync(string path, Func<byte[], string?> check)
    {
        if (!CanAdd(ScenePartKind.Model) || ScenesDir is not { } dir) return;
        const string title = "模型没有导入";
        try
        {
            if (new FileInfo(path).Length > SceneModels.MaxBytes)
            {
                Feedback.Show(FeedbackSeverity.Error, title, "文件太大，最多 8 MB。");
                return;
            }
            var (file, reason, look) = await RunSkinJobAsync(() => Task.Run(() =>
            {
                byte[] bytes = File.ReadAllBytes(path);
                return check(bytes) is { } why ? ("", why, default) : (SceneModels.Save(dir, bytes), "", SceneModels.ReadGlass(bytes));
            }));
            if (file.Length == 0)
            {
                Feedback.Show(FeedbackSeverity.Error, title, SceneModels.Explain(reason));
                return;
            }
            string name = Path.GetFileNameWithoutExtension(path).Trim();
            AddModel(file, name.Length > 40 ? name[..40] : name, look);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Feedback.Show(FeedbackSeverity.Error, title, ex.Message);
        }
    }

    public void DuplicatePart()
    {
        if (PartKind is var kind && kind == ScenePartKind.None) return;
        ScenePartId part = SelectedPart;
        AddPart(kind, s => s.Duplicate(part));
    }

    /// <summary>删掉选中的部件，选了几个就删几个，撤销时算一步。</summary>
    public void DeletePart()
    {
        if (PartKind == ScenePartKind.None || !SceneEditable) return;
        ScenePartId[] parts = SelectedParts.OrderByDescending(p => p.Index).ToArray();   // 后面的部件序号会前移，从后往前删
        Select(new(CanvasElement.Scene));
        EditScene(s => { foreach (ScenePartId p in parts) s.Delete(p); });
        PartsChanged();
    }

    private void AddPart(ScenePartKind kind, Func<SceneDocument, ScenePartId> add)
    {
        if (!CanAdd(kind)) return;
        ScenePartId added = default;
        EditScene(s => added = add(s));
        if (added.Kind == ScenePartKind.None) return;
        PartsChanged();
        Select(new(CanvasElement.ScenePart, added));
    }

    private bool CanAdd(ScenePartKind kind)
    {
        if (SceneStartable) return true;   // 从当前的候选框起一份空白场景
        if (!SceneEditable)
        {
            if (!SkinBusy) Feedback.Show(FeedbackSeverity.Informational, "这个场景打不开", "先在主题库里换一个主题，再往里添加。");
            return false;
        }
        int max = SceneDocument.Limit(kind);
        if (_scene!.Parts.Count(p => p.Kind == kind) < max) return true;
        Feedback.Show(FeedbackSeverity.Informational, $"{SceneDocument.KindName(kind)}已经有 {max} 个", "隐藏的也算在内。删掉一个再添加。");
        return false;
    }

    private void PartsChanged()
    {
        RebuildStructure();
        NotifyScenePart();
    }
}
