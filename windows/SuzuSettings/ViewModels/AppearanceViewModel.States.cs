using System.Text.Json.Nodes;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>画布上让哪个部件停在哪个状态。</summary>
public readonly record struct StateHold(ScenePartId Part, int State);

/// <summary>部件的状态机：几种状态，和从一种换到另一种的条件。格式见 core/render/themes/README.md，规则与 Mac 的 SceneStudio+States.swift 相同。</summary>
public sealed partial class AppearanceViewModel
{
    public const int MaxStates = 12, MaxStateMoves = 32, MaxStateFrames = 64;

    private StateHold? _heldState;

    // ---------------------------------------------------------------- 状态

    private JsonArray? StateList => Prop("states") as JsonArray;
    private JsonArray? MoveList => Prop("next") as JsonArray;

    public IReadOnlyList<string> StateMachineNames => StateList?.Select(s => SceneDocument.TextOf(s?["name"]) ?? "").ToList() ?? (IReadOnlyList<string>)Array.Empty<string>();
    public int StateMoveCount => MoveList?.Count ?? 0;

    /// <summary>图层里能有状态机的部件，和各自有几种状态。</summary>
    public IReadOnlyList<(StructureItem Item, int States)> StateParts => Structure
        .Where(i => i.Element == CanvasElement.ScenePart && i.Part.Kind.Reacts()).Select(i => (i, (_scene?.Prop(i.Part, "states") as JsonArray)?.Count ?? 0)).ToList();

    /// <summary>正在编辑哪个状态，画布上就停在哪个。为空时照切换条件自己走。</summary>
    public int? ShownState
    {
        get => _heldState is { } h && PartKind != ScenePartKind.None && h.Part == SelectedPart && h.State >= 0 && h.State < (StateList?.Count ?? 0) ? h.State : null;
        set
        {
            StateHold? next = value is { } i && PartKind != ScenePartKind.None ? new StateHold(SelectedPart, i) : null;
            if (next == _heldState) return;
            _heldState = next;
            NotifyStates();
        }
    }

    public StateHold? StateHold => ShownState == null ? null : _heldState;

    private void NotifyStates()
    {
        OnPropertyChanged(nameof(StateHold));
        OnPropertyChanged(nameof(ElementFields));
    }

    private static bool InState(string[] path) => path.Length > 2 && path[0] is ("states" or "next");

    /// <summary>引擎只收整张表，改其中一项时在这边改好再写回去。</summary>
    private void SetInState(string[] path, JsonNode? value)
    {
        if (Prop(path[0])?.DeepClone() is not JsonArray list || !int.TryParse(path[1], out int i) || i < 0 || i >= list.Count || list[i] is not JsonObject node) return;
        foreach (string key in path[2..^1])
        {
            if (node[key] is not JsonObject inner) node[key] = inner = new JsonObject();
            node = inner;
        }
        if (value == null) node.Remove(path[^1]);
        else node[path[^1]] = value.DeepClone();
        WriteStates((path[0], list));
    }

    private void WriteStates(params (string Key, JsonNode? Value)[] tables)
    {
        if (!SceneEditable) return;
        SetPart(false, (s, p) => { foreach (var (key, value) in tables) s.SetProp(p, new[] { key }, value); });
        NotifyStates();
        RebuildStructure();
    }

    private JsonArray CopyOf(JsonArray? list) => (JsonArray?)list?.DeepClone() ?? new JsonArray();

    /// <summary>加上时给一套看得出来的：平时不动，换选时跳一下再回来。灯光挪一点看不出来，改为闪亮。</summary>
    public void SetStates(bool on)
    {
        _heldState = null;
        if (!on)
        {
            WriteStates(("next", null), ("states", null));
            return;
        }
        bool light = PartKind == ScenePartKind.Light;
        string rest = "待机", jump = light ? "闪亮" : "跳跃";
        var act = new JsonObject { ["name"] = jump, ["ease"] = 0.1 };
        if (light) act["bright"] = 2.0;
        else act["move"] = new JsonArray(0.0, -6.0);
        WriteStates(
            ("states", new JsonArray(new JsonObject { ["name"] = rest }, act)),
            ("next", new JsonArray(new JsonObject { ["from"] = rest, ["on"] = "select", ["to"] = jump }, new JsonObject { ["from"] = jump, ["on"] = "end", ["to"] = rest })));
    }

    /// <summary>照着正在编辑的那个再加一个。</summary>
    public void AddState()
    {
        IReadOnlyList<string> names = StateMachineNames;
        if (names.Count is 0 or >= MaxStates) return;
        string name = SceneDocument.UniqueName(ShownState is { } now ? names[now] : "状态", names);
        var next = new JsonObject { ["name"] = name };
        if (ShownState is { } from) foreach (var (key, value) in (JsonObject)StateList![from]!) if (key != "name") next[key] = value?.DeepClone();
        JsonArray all = CopyOf(StateList);
        all.Add((JsonNode)next);
        WriteStates(("states", all));
        ShownState = names.Count;
    }

    /// <summary>至少留一个。提到它的切换一起去掉。</summary>
    public void RemoveState(int index)
    {
        IReadOnlyList<string> names = StateMachineNames;
        if (names.Count < 2 || index < 0 || index >= names.Count) return;
        JsonArray all = CopyOf(StateList), moves = CopyOf(MoveList);
        all.RemoveAt(index);
        foreach (JsonNode? m in moves.Where(m => SceneDocument.TextOf(m?["from"]) == names[index] || SceneDocument.TextOf(m?["to"]) == names[index]).ToList()) moves.Remove(m);
        // 先去掉切换：引擎不收提到不存在的状态的切换
        WriteStates(("next", moves), ("states", all));
        ShownState = Math.Min(index, names.Count - 2);
    }

    public void RenameState(int index, string text)
    {
        IReadOnlyList<string> names = StateMachineNames;
        string name = (text ?? "").Trim();
        if (name.Length > 20) name = name[..20].TrimEnd();
        if (index < 0 || index >= names.Count || name.Length == 0 || name == names[index]) return;
        string old = names[index], now = SceneDocument.UniqueName(name, names);
        JsonArray all = CopyOf(StateList), moves = CopyOf(MoveList);
        all[index]!["name"] = now;
        foreach (JsonNode? m in moves)
            foreach (string key in new[] { "from", "to" })
                if (SceneDocument.TextOf(m?[key]) == old) m![key] = now;
        WriteStates(("next", null), ("states", all), ("next", moves));
    }

    /// <summary>起始状态排在第一个。</summary>
    public void StartWithState(int index)
    {
        if (index <= 0 || index >= StateMachineNames.Count) return;
        JsonArray all = CopyOf(StateList);
        JsonNode first = all[index]!;
        all.RemoveAt(index);
        all.Insert(0, first);
        WriteStates(("states", all));
        ShownState = 0;
    }

    // ---------------------------------------------------------------- 切换

    /// <summary>换状态的条件。after 另外带秒数，leave 只有挂在每个候选上才会发生。</summary>
    public IReadOnlyList<(string Name, string Value)> StateCues
    {
        get
        {
            var all = new List<(string, string)> { ("输入", "type"), ("切换候选", "select"), ("翻页", "page"), ("出现", "appear"), ("播放结束", "end"), ("延时", "after") };
            if (PartAnchor == "item" || MoveList?.Any(m => SceneDocument.TextOf(m?["on"]) == "leave") == true) all.Insert(2, ("取消选中", "leave"));
            return all;
        }
    }

    private JsonNode? MoveAt(int i) => MoveList is { } all && i >= 0 && i < all.Count ? all[i] : null;

    /// <summary>空的起点为任意状态。</summary>
    public string MoveEnd(int i, string key) => SceneDocument.TextOf(MoveAt(i)?[key]) ?? "";
    public void SetMoveEnd(int i, string key, string name)
    {
        if (MoveAt(i) != null && name != MoveEnd(i, key)) SetProp(new[] { "next", i.ToString(), key }, name.Length == 0 ? null : name);
    }

    public string MoveCue(int i) => MoveAt(i) == null ? "after" : SceneDocument.TextOf(MoveAt(i)?["on"]) ?? "after";
    public void SetMoveCue(int i, string cue)
    {
        if (MoveAt(i) == null || cue == MoveCue(i)) return;
        JsonArray all = CopyOf(MoveList);
        var move = (JsonObject)all[i]!;
        move.Remove(cue == "after" ? "on" : "after");
        if (cue == "after") move["after"] = 3.0;
        else move["on"] = cue;
        WriteStates(("next", all));
    }

    public double MoveDelay(int i) => SceneDocument.NumberOf(MoveAt(i)?["after"]) ?? 3;
    public void SetMoveDelay(int i, double seconds)
    {
        if (MoveCue(i) == "after" && double.IsFinite(seconds) && seconds != MoveDelay(i)) SetProp(new[] { "next", i.ToString(), "after" }, Math.Clamp(seconds, 0.05, 600));
    }

    public void AddStateMove()
    {
        IReadOnlyList<string> names = StateMachineNames;
        if (names.Count == 0 || StateMoveCount >= MaxStateMoves) return;
        string from = names[ShownState ?? 0], to = from == names[0] ? names.ElementAtOrDefault(1) ?? names[0] : names[0];
        JsonArray all = CopyOf(MoveList);
        all.Add((JsonNode)new JsonObject { ["from"] = from, ["on"] = "type", ["to"] = to });
        WriteStates(("next", all));
    }

    public void RemoveStateMove(int i)
    {
        if (MoveAt(i) == null) return;
        JsonArray all = CopyOf(MoveList);
        all.RemoveAt(i);
        WriteStates(("next", all));
    }

    /// <summary>几条都对得上时先看上面的。</summary>
    public void RaiseStateMove(int i)
    {
        if (i < 1 || MoveAt(i) == null) return;
        JsonArray all = CopyOf(MoveList);
        JsonNode move = all[i]!;
        all.RemoveAt(i);
        all.Insert(i - 1, move);
        WriteStates(("next", all));
    }

    // ---------------------------------------------------------------- 状态的画面

    /// <summary>界面上从 1 数起，连着的写成 1-4。</summary>
    public string StateFrames(int i) => Prop("states", i.ToString(), "frames") is JsonArray list
        ? FrameText(list.Select(n => (int)(SceneDocument.NumberOf(n) ?? 0) + 1).ToList()) : SpriteFrames > 1 ? $"1-{SpriteFrames}" : "1";

    public void SetStateFrames(int i, string text)
    {
        if (text != StateFrames(i) && FrameList(text, SpriteFrames) is { } list) SetProp(new[] { "states", i.ToString(), "frames" }, new JsonArray(list.Select(n => (JsonNode)(double)(n - 1)).ToArray()));
        OnPropertyChanged(nameof(ElementFields));   // 没被接受时让输入框恢复原样
    }

    public static string FrameText(IReadOnlyList<int> list)
    {
        var all = new List<string>();
        for (int i = 0, j; i < list.Count; i = j + 1)
        {
            for (j = i; j + 1 < list.Count && list[j + 1] == list[j] + 1; ) j++;
            all.Add(j - i > 1 ? $"{list[i]}-{list[j]}" : string.Join(", ", list.Skip(i).Take(j - i + 1)));
        }
        return string.Join(", ", all);
    }

    /// <summary>写得不对时为 null。</summary>
    public static IReadOnlyList<int>? FrameList(string text, int most)
    {
        var all = new List<int>();
        foreach (string word in (text ?? "").Split(new[] { ',', '，', '、', ' ' }, StringSplitOptions.RemoveEmptyEntries))
        {
            string[] ends = word.Split('-');
            if (ends.Length > 2 || !int.TryParse(ends[0], out int a) || !int.TryParse(ends[^1], out int b) || a < 1 || a > most || b < 1 || b > most) return null;
            for (int n = a; ; n += Math.Sign(b - a))
            {
                all.Add(n);
                if (n == b) break;
            }
        }
        return all.Count is 0 or > MaxStateFrames ? null : all;
    }

    /// <summary>图片接在已有的帧后面，给这个状态用。</summary>
    public async Task ImportStateArtAsync(int state, string path)
    {
        if (PartKind != ScenePartKind.Sprite || !SceneEditable) return;
        ScenePartId part = SelectedPart;
        if (await ReadSpriteAsync(path) is not { } art || !SceneEditable || PartKind != ScenePartKind.Sprite || SelectedPart != part) return;
        try
        {
            // 接不上时在改到一半之前就会报错，先在副本上试
            if (!art.Give(_scene!.Draft(), part, state)) return;
        }
        catch (SpriteFailure ex)
        {
            SpriteNotImported(ex.Message);
            return;
        }
        SetPart(false, (s, p) => art.Give(s, p, state));
        NotifyStates();
    }

    // ---------------------------------------------------------------- 属性栏

    /// <summary>切到画布下面的“状态机”。</summary>
    public event Action? StateMachineRequested;

    private IEnumerable<ElementField> StateFields(ScenePartKind kind)
    {
        bool Editing() => ShownState != null;
        Func<string[]> path = () => new[] { "states", (ShownState ?? 0).ToString() };
        yield return new()
        {
            Title = "当前状态", Kind = ElementFieldKind.Choice, Get = () => (ShownState ?? -1).ToString(), Set = v => ShownState = int.Parse((string)v) is >= 0 and int i ? i : null,
            ChoicesNow = () => StateMachineNames.Select((n, i) => (i == 0 ? $"{n}（默认）" : n, i.ToString())).Prepend(("自动运行", "-1")).ToList(),
        };
        var own = new List<ElementField>
        {
            new()
            {
                Title = "名称", Kind = ElementFieldKind.Text, Longest = 20, Get = () => ShownState is { } i ? StateMachineNames[i] : "",
                Set = v =>
                {
                    if (ShownState is { } i) RenameState(i, (string)v);
                    OnPropertyChanged(nameof(ElementFields));
                },
            },
        };
        if (kind == ScenePartKind.Sprite)
        {
            own.Add(new()
            {
                Title = "帧序列", TitleNow = () => $"帧序列（共 {SpriteFrames} 帧）", Kind = ElementFieldKind.Text, Longest = 240,
                Get = () => ShownState is { } i ? StateFrames(i) : "",
                Set = v =>
                {
                    if (ShownState is { } i) SetStateFrames(i, (string)v);
                },
            });
            own.Add(PropRow("播放速度", Under(path, "fps"), () => PropNumber(new[] { "fps" }, 0), 0, 30, 0.5, "帧/秒"));
            own.Add(PropSwitch("循环播放", Under(path, "loop"), true));
            own.Add(Act("", new ElementButton("导入帧…", () =>
            {
                if (ShownState is { } i) PickInto(file => ImportStateArtAsync(i, file));
            })));
        }
        own.AddRange(PoseFields(path, kind));
        own.Add(PropRow("过渡时长", Under(path, "ease"), () => 0.12, 0, 5, 0.01, "s"));
        own.Add(Feel(Under(path, "feel")));
        own.AddRange(PoseDetails(path, kind));
        foreach (ElementField f in own) yield return When(f, Editing);
        yield return Act("", new ElementButton("在底部面板编辑状态机", () => StateMachineRequested?.Invoke()));
    }
}
