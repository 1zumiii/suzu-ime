using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>外观包里的场景：编号、内容和它用到的模型（文件名到内容）。安装目录自带的模型不打进包。</summary>
public sealed record PackagedScene(string Id, string Text, IReadOnlyDictionary<string, byte[]> Models);

/// <summary>把用户自己的场景打进外观包，以及从外观包装回来。内置场景每台电脑都有，只记编号。</summary>
public static class ScenePackage
{
    public const long MaxSceneBytes = 256 * 1024;

    /// <summary>
    /// 收集要打包的场景；内置场景或文件不在时返回 null。unsaved 是还没写进文件的内容，没有时传空串。
    /// </summary>
    public static PackagedScene? Collect(string userDir, string id, string unsaved)
    {
        if (id.Length == 0 || !AppearanceSchema.IsValidFileName(id)) return null;
        string dir = Path.Combine(userDir, "scenes"), file = Path.Combine(dir, id + ".json");
        string text = unsaved;
        if (text.Length == 0)
        {
            if (!File.Exists(file) || new FileInfo(file).Length > MaxSceneBytes) return null;
            text = File.ReadAllText(file);
        }
        if (SceneDocument.Parse(id, text) is not { } scene) return null;
        var models = new Dictionary<string, byte[]>(StringComparer.OrdinalIgnoreCase);
        foreach (string name in scene.ModelFiles())
        {
            string path = Path.Combine(dir, name);
            if (AppearanceSchema.IsValidFileName(name) && File.Exists(path)) models[name] = File.ReadAllBytes(path);
            else if (SceneThemes.FindAsset(userDir, name) == null) throw new AppearanceArchive.InvalidArchiveException("找不到场景所需的模型：" + name);
        }
        // 草稿的编号只在本机有意义：按内容起一个自己场景的编号，同样的内容每次打出的包相同
        if (scene.Owner == SceneOwner.Draft)
        {
            string hash = Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(text)))[..6].ToLowerInvariant();
            id = $"my-{scene.BaseId}-{hash}";
        }
        return new(id, text, models);
    }

    /// <summary>
    /// 把外观包里的场景装进用户目录，返回编号。总是存成自己的一份，不会盖掉内置的或已有的场景；
    /// 已经有内容相同的（只是改过名也算）就直接用，反复应用同一个外观不会越存越多。
    /// created 是这次新写的场景文件，没有新写时为 null，供后续步骤失败时清理。
    /// </summary>
    public static string Install(string userDir, PackagedScene package, out string? created)
    {
        created = null;
        SceneDocument scene = SceneDocument.Parse(package.Id, package.Text) ?? throw new AppearanceArchive.InvalidArchiveException("主题包里的场景有误");
        string dir = Path.Combine(userDir, "scenes");
        if (scene.Owner == SceneOwner.Original && SameAsInstalled(userDir, scene, package)) return package.Id;
        foreach (ScenePartId part in scene.Parts.Where(p => p.Kind == ScenePartKind.Model))
        {
            string name = scene.String(part, "file", "");
            if (package.Models.TryGetValue(name, out byte[]? bytes)) scene.SetString(part, "file", SceneModels.Save(dir, bytes));
            else if (SceneThemes.FindAsset(userDir, name) == null) throw new AppearanceArchive.InvalidArchiveException("主题包缺少场景所需的模型");
        }

        string content = scene.TextWithoutName();
        Directory.CreateDirectory(dir);
        foreach (string file in Directory.EnumerateFiles(dir, $"my-{scene.BaseId}-*.json").Append(Path.Combine(dir, $"draft-{scene.BaseId}.json")).Where(File.Exists))
        {
            string id = Path.GetFileNameWithoutExtension(file);
            if (new FileInfo(file).Length <= MaxSceneBytes && SceneDocument.Parse(id, File.ReadAllText(file)) is { } have &&
                have.Owner != SceneOwner.Original && have.TextWithoutName() == content)
            {
                return id;
            }
        }

        SceneDocument own = scene.SaveAs(SceneDocument.UniqueName(scene.Name, SceneThemes.List(userDir).Select(s => s.Name).ToList()));
        created = Path.Combine(dir, own.Id + ".json");
        File.WriteAllText(created + ".tmp", own.Text);
        File.Move(created + ".tmp", created, overwrite: true);
        return own.Id;
    }

    /// <summary>本机已有同编号的只读场景，内容和模型都一样：直接用它，不再存一份。</summary>
    private static bool SameAsInstalled(string userDir, SceneDocument scene, PackagedScene package)
    {
        if (SceneThemes.FindAsset(userDir, package.Id + ".json") is not { } file || new FileInfo(file).Length > MaxSceneBytes) return false;
        if (SceneDocument.Parse(package.Id, File.ReadAllText(file))?.TextWithoutName() != scene.TextWithoutName()) return false;
        return scene.ModelFiles().All(name => SceneThemes.FindAsset(userDir, name) is { } have &&
            (!package.Models.TryGetValue(name, out byte[]? bytes) || File.ReadAllBytes(have).AsSpan().SequenceEqual(bytes)));
    }
}
