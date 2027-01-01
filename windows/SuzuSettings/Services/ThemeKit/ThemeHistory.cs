using System.Text.Json;
using System.Text.Json.Nodes;

namespace SuzuSettings.Services.ThemeKit;

public sealed partial class ThemeWorkshop
{
    // 和 Mac 一样，只记录场景和外观。按内容命名的模型留在草稿目录中供重做使用。
    private sealed record Snapshot(string Scene, string Settings)
    {
        public static Snapshot Capture(ThemeDraft draft) => new(draft.Scene.Text, AppearanceFormat.Serialize(draft.Settings));

        public void Restore(ThemeDraft draft)
        {
            using var json = JsonDocument.Parse(Settings);
            var look = AppearanceFormat.Parse(json.RootElement);
            if (look.Extras.Text("scene_theme") != draft.Scene.Id || SceneDocument.Parse(draft.Scene.Id, Scene) is not { } doc)
                throw new ThemeFailure("历史记录与当前草稿不匹配");
            Write(draft with { Scene = doc, Settings = look });
        }
    }

    private sealed record Entry(string Operation, Snapshot Snapshot);
    private sealed record Timeline(List<Entry> Entries, int Cursor)
    {
        public static Timeline Read(Snapshot current, string path)
        {
            if (File.Exists(path))
            {
                var saved = JsonSerializer.Deserialize<Timeline>(File.ReadAllText(path));
                if (saved?.Entries == null || saved.Cursor < 0 || saved.Cursor >= saved.Entries.Count ||
                    saved.Entries.Any(e => e?.Snapshot?.Scene == null || e.Snapshot.Settings == null))
                    throw new ThemeFailure("草稿历史记录损坏");
                if (saved.Entries[saved.Cursor].Snapshot == current) return saved;
            }
            return new(new List<Entry> { new("起点", current) }, 0);
        }

        public void Save(string path) => Replace(path, JsonSerializer.Serialize(this, Plain));

        public string Summary()
        {
            var past = Entries.Skip(1).Take(Cursor).Reverse().Select(e => e.Operation);
            var future = Entries.Skip(Cursor + 1).Select(e => e.Operation);
            static string Group(string title, int count, IEnumerable<string> items) =>
                string.Join("\n", items.Select((text, i) => $"{i + 1}. {text}").Prepend($"可{title} {count} 步"));
            return Group("撤销", Cursor, past) + "\n" + Group("重做", Entries.Count - Cursor - 1, future);
        }
    }

    internal FileStream LockDraft(string name) =>
        new(Path.Combine(FolderOf(name), ".history.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);

    private static string HistoryLabel(string operation, JsonObject args)
    {
        List<string> keys;
        switch (operation)
        {
            case "edit":
                keys = args["ops"]!.AsArray().Select(op => op!["op"]!.GetValue<string>()).ToList();
                break;
            case "set":
                keys = args["values"]!.AsObject().Select(p => p.Value?.GetValueKind() == JsonValueKind.Number
                    ? $"{p.Key}={p.Value.ToJsonString()}" : p.Key).ToList();
                break;
            case "import":
                return args["file"]!.GetValue<string>().EndsWith(".glb", StringComparison.OrdinalIgnoreCase) ? "import 模型" : "import 贴图";
            default: return "write 替换场景";
        }
        string suffix = keys.Count > 3 ? $" 等 {keys.Count} 项" : "";
        return operation + " " + string.Join("、", keys.Take(3)) + suffix;
    }

    internal T Record<T>(string name, string operation, JsonObject args, Func<T> body)
    {
        var draft = Open(name);
        string path = Path.Combine(draft.Folder, "history.json");
        var before = Snapshot.Capture(draft);
        var history = Timeline.Read(before, path);
        try
        {
            T result = body();
            var after = Snapshot.Capture(Open(name));
            if (after != before)
            {
                var entries = history.Entries.Take(history.Cursor + 1).TakeLast(100).ToList();
                entries.Add(new(HistoryLabel(operation, args), after));
                new Timeline(entries, entries.Count - 1).Save(path);
            }
            return result;
        }
        catch
        {
            if (Snapshot.Capture(Open(name)) != before) before.Restore(draft);
            throw;
        }
    }

    internal string History(string name, string action, int steps)
    {
        var draft = Open(name);
        string path = Path.Combine(draft.Folder, "history.json");
        var before = Snapshot.Capture(draft);
        var history = Timeline.Read(before, path);
        if (action == "list") return history.Summary();
        int target = history.Cursor + (action == "undo" ? -steps : steps);
        if (target < 0 || target >= history.Entries.Count) throw new ThemeFailure("指定步数超出范围。\n" + history.Summary());
        history = history with { Cursor = target };
        try
        {
            history.Entries[target].Snapshot.Restore(draft);
            history.Save(path);
        }
        catch
        {
            if (Snapshot.Capture(Open(name)) != before) before.Restore(draft);
            throw;
        }
        return $"已{(action == "undo" ? "撤销" : "重做")} {steps} 步。\n" + history.Summary();
    }
}
