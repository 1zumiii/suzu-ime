using System.Text.Json.Nodes;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.Graphics.Imaging;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>贴图导入、部件的通用属性和状态机。与 Mac 的 SceneStudio+Parts、SceneStudio+States 对应。</summary>
public sealed class SpriteTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "suzu-sprite-" + Guid.NewGuid().ToString("N"));
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();

    public SpriteTests() => Directory.CreateDirectory(Path.Combine(_dir, "scenes"));
    public void Dispose() => Directory.Delete(_dir, recursive: true);

    /// <summary>一张纯色 PNG，argb 不预乘。</summary>
    internal static string Picture(string path, int w, int h, uint argb)
    {
        byte[] bgra = Enumerable.Range(0, w * h).SelectMany(_ => new[] { (byte)argb, (byte)(argb >> 8), (byte)(argb >> 16), (byte)(argb >> 24) }).ToArray();
        using var file = new MemoryStream();
        Task.Run(async () =>
        {
            BitmapEncoder encoder = await BitmapEncoder.CreateAsync(BitmapEncoder.PngEncoderId, file.AsRandomAccessStream());
            encoder.SetPixelData(BitmapPixelFormat.Bgra8, BitmapAlphaMode.Straight, (uint)w, (uint)h, 96, 96, bgra);
            await encoder.FlushAsync();
        }).GetAwaiter().GetResult();
        File.WriteAllBytes(path, file.ToArray());
        return path;
    }

    private async Task<AppearanceViewModel> LoadAsync()
    {
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = _dir });
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "light");
        var vm = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.FromMilliseconds(20) };
        await vm.ActivateAsync(CancellationToken.None);
        return vm;
    }

    private static ElementField Field(AppearanceViewModel vm, string effect, string title) => vm.ElementFields.First(f => f.Effect == effect && f.Title == title);
    private static JsonNode Sprite(AppearanceViewModel vm) => JsonNode.Parse(vm.SceneDraft.Text)!["sprites"]![vm.SelectedPart.Index]!;

    [Fact]
    public void Colors_are_kept_when_few_and_merged_when_many()
    {
        byte[] few = { 255, 0, 0, 255, 0, 255, 0, 255, 9, 9, 9, 127, 255, 0, 0, 200 };
        SpriteArt art = SpriteArt.From(few, 2, 2, 1, 0);
        Assert.Equal(new[] { "#FF0000", "#00FF00" }, art.Colors);
        Assert.Equal(new[] { "ab", ".a" }, art.Frames[0]);

        byte[] many = Enumerable.Range(0, 200).SelectMany(i => new byte[] { (byte)i, (byte)(255 - i), 40, 255 }).ToArray();
        Assert.Equal(SpriteArt.MaxColors, SpriteArt.From(many, 20, 10, 1, 0).Colors.Count);
        Assert.Throws<SpriteFailure>(() => SpriteArt.From(new byte[16], 2, 2, 1, 0));
    }

    [Fact]
    public async Task Pictures_become_sprites_and_big_ones_shrink()
    {
        AppearanceViewModel vm = await LoadAsync();
        await vm.ImportSpriteAsync(Picture(Path.Combine(_dir, "大图.png"), 300, 100, 0xFF336699));
        Assert.Equal((ScenePartKind.Sprite, "大图"), (vm.PartKind, vm.PartName));
        var rows = (JsonArray)Sprite(vm)["rows"]!;
        Assert.Equal((42, 128), (rows.Count, rows[0]!.GetValue<string>().Length));
        Assert.DoesNotContain(vm.ElementFields, f => f.Title == "颜色" && f.Effect.Length == 0);

        File.WriteAllText(Path.Combine(_dir, "坏.png"), "不是图片");
        await vm.ReplaceSpriteAsync(Path.Combine(_dir, "坏.png"));
        Assert.Contains("无法读取图片", _feedback.Last.Message);
        Assert.Equal(42, ((JsonArray)Sprite(vm)["rows"]!).Count);
    }

    /// <summary>重新打开的主题里，效果的滑块拖到 0 也留着，能接着拖到另一个方向；移除才消失。</summary>
    [Fact]
    public async Task Effect_sliders_survive_zero_until_removed()
    {
        AppearanceViewModel first = await LoadAsync();
        first.AddPart(ScenePartKind.Ring);
        first.AddEffect("turn");
        first.Select(new(CanvasElement.Text));
        first.AddEffect("blur");
        string id = first.SceneDraft.Id, scene = first.SceneDraft.Text;
        File.WriteAllText(Path.Combine(_dir, "scenes", id + ".json"), scene);
        _service.Appearance = first.ToSettings();
        var vm = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.FromHours(1) };
        await vm.ActivateAsync(CancellationToken.None);

        vm.Select(new(CanvasElement.ScenePart, new(ScenePartKind.Ring, 0)));
        ElementField turn = vm.ElementFields.First(f => f.Effect == "turn" && f.Kind == ElementFieldKind.Slider);
        Assert.Equal(EffectState.Own, vm.EffectOf("turn"));
        turn.Set(0.0);
        Assert.True(turn.Available!());
        turn.Set(-40.0);
        Assert.Equal(-40.0, turn.Get());
        turn.Set(0.0);
        vm.RemoveEffect("turn");
        Assert.False(turn.Available!());

        vm.Select(new(CanvasElement.Text));
        ElementField blur = vm.ElementFields.First(f => f.Effect == "blur");
        blur.Set(0.0);
        Assert.True(blur.Available!());
        vm.RemoveEffect("blur");
        Assert.False(blur.Available!());
    }

    [Fact]
    public async Task Glass_stain_gets_a_color_when_none_was_picked()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.AddPart(ScenePartKind.Ring);
        vm.Select(new(CanvasElement.Panel));
        vm.AddEffect("glass");
        Assert.Equal("#FFFFFF", vm.GlassColor);
        vm.GlassTint = 40;
        Assert.Equal(40, vm.GlassTint);
        Assert.NotEqual("#FFFFFF", vm.GlassColor);
        vm.SetGlassColor("#FF8800");
        vm.GlassTint = 60;
        Assert.Equal("#FF8800", vm.GlassColor);
    }

    [Fact]
    public async Task Common_properties_follow_the_anchor_and_write_only_what_changed()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.AddPart(ScenePartKind.Sprite);
        Assert.DoesNotContain("selected_look", vm.Effects);
        vm.PartAnchor = "item";
        Assert.Contains("selected_look", vm.Effects);
        vm.AddEffect("selected_look");
        Assert.Equal(115.0, Field(vm, "selected_look", "缩放").Get());

        vm.AddEffect("on_select");
        ElementField y = Field(vm, "on_select", "Y 轴位移");
        Assert.Equal(-4.0, y.Get());   // 负的照实显示
        Field(vm, "on_select", "X 轴位移").Set(3.0);
        Assert.Equal("[3,-4]", Sprite(vm)["on"]!["select"]!["move"]!.ToJsonString());
        string before = vm.SceneDraft.Text;
        y.Set(-4.0);   // 控件回传原值
        Assert.Equal(before, vm.SceneDraft.Text);

        vm.AddEffect("stretch");
        Field(vm, "stretch", "中段左边界").Set(90.0);   // 推着右边界走
        Assert.Equal(90.0, Field(vm, "stretch", "中段左边界").Get());
        Assert.Equal(90.0, Field(vm, "stretch", "中段右边界").Get());
        Field(vm, "stretch", "中段右边界").Set(20.0);
        Assert.Equal("[0.2,0.2]", Sprite(vm)["stretch"]!["cut_x"]!.ToJsonString());
        vm.AddEffect("route");
        Field(vm, "route", "周期（0 为静止）").Set(0.2);
        Assert.Equal(0.5, Sprite(vm)["route"]!["period"]!.GetValue<double>());
        Assert.True(vm.SceneMoves);
        vm.RemoveEffect("route");
        Assert.Null(Sprite(vm)["route"]);

        vm.Select(new(CanvasElement.Scene));
        vm.AddEffect("pixelate");
        Field(vm, "pixelate", "文字像素").Set(true);
        Assert.Equal(16.0, Field(vm, "pixelate", "每字格数").Get());
        vm.ElementFields.First(f => f.Title == "紧凑").Set(true);
        Assert.Contains("compact", vm.SceneDraft.Text);

        vm.Select(new(CanvasElement.Panel));
        foreach (string effect in new[] { "scanlines", "noise", "sweep" }) vm.AddEffect(effect);
        Field(vm, "scanlines", "间距").Set(6.0);
        Field(vm, "sweep", "颜色").Set("#112233");
        Assert.Equal((6.0, "#112233"), (Field(vm, "scanlines", "间距").Get(), Field(vm, "sweep", "颜色").Get()));
        Assert.Contains("noise", vm.Effects.Where(e => vm.EffectOf(e) == EffectState.Own));
    }

    [Fact]
    public async Task States_can_be_added_renamed_ordered_and_removed()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.AddPart(ScenePartKind.Sprite);
        vm.SetStates(true);
        Assert.Equal(new[] { "待机", "跳跃" }, vm.StateMachineNames);
        Assert.Equal((2, 2), (vm.StateMoveCount, vm.StateParts.Single().States));
        Assert.Null(vm.StateHold);

        vm.ShownState = 1;
        Assert.Equal(new StateHold(vm.SelectedPart, 1), vm.StateHold);
        ElementField y = Field(vm, "states", "Y 轴位移");
        Assert.Equal(-6.0, y.Get());
        y.Set(-9.0);
        Assert.Equal(-9.0, Sprite(vm)["states"]![1]!["move"]![1]!.GetValue<double>());
        vm.AddState();   // 照着正在编辑的再加一个
        Assert.Equal(new[] { "待机", "跳跃", "跳跃 2" }, vm.StateMachineNames);
        Assert.Equal(2, vm.ShownState);
        Assert.Equal(-9.0, y.Get());

        vm.RenameState(1, "  起跳 ");
        Assert.Equal(("起跳", "起跳"), (vm.MoveEnd(0, "to"), vm.MoveEnd(1, "from")));
        vm.StartWithState(1);
        Assert.Equal(new[] { "起跳", "待机", "跳跃 2" }, vm.StateMachineNames);
        Assert.Equal(0, vm.ShownState);

        vm.AddStateMove();
        vm.SetMoveCue(2, "after");
        vm.SetMoveDelay(2, 4);
        Assert.Equal(("after", 4.0), (vm.MoveCue(2), vm.MoveDelay(2)));
        vm.RaiseStateMove(2);
        Assert.Equal(("after", "end"), (vm.MoveCue(1), vm.MoveCue(2)));
        vm.SetMoveEnd(1, "from", "");
        Assert.Equal("", vm.MoveEnd(1, "from"));
        Assert.DoesNotContain(vm.StateCues, c => c.Value == "leave");
        vm.PartAnchor = "item";
        Assert.Contains(vm.StateCues, c => c.Value == "leave");

        vm.RemoveState(0);   // 提到它的切换一起去掉，剩下“任意状态 → 待机”
        Assert.Equal((2, 1), (vm.StateMachineNames.Count, vm.StateMoveCount));
        vm.RemoveState(0);
        vm.RemoveState(0);   // 至少留一个
        Assert.Single(vm.StateMachineNames);

        vm.Select(new(CanvasElement.Scene));
        Assert.Null(vm.StateHold);
        vm.UndoCommand.Execute(null);
        Assert.Null(vm.StateHold);
    }

    [Fact]
    public async Task State_art_is_appended_without_changing_the_other_states()
    {
        AppearanceViewModel vm = await LoadAsync();
        await vm.ImportSpriteAsync(Picture(Path.Combine(_dir, "a.png"), 4, 4, 0xFFFF0000));
        vm.SetStates(true);
        await vm.ImportStateArtAsync(1, Picture(Path.Combine(_dir, "b.png"), 7, 4, 0xFF00FF00));
        JsonNode sprite = Sprite(vm);
        Assert.Null(sprite["rows"]);
        Assert.Equal(new[] { "..aaaa..", "bbbbbbb." }, sprite["frames"]!.AsArray().Select(f => f![0]!.GetValue<string>()));
        Assert.Equal(("1", "2", 2), (vm.StateFrames(0), vm.StateFrames(1), vm.SpriteFrames));
        vm.SetStateFrames(0, "1-2，1");
        Assert.Equal("1, 2, 1", vm.StateFrames(0));
        vm.SetStateFrames(0, "3");   // 没有第 3 帧
        Assert.Equal("1, 2, 1", vm.StateFrames(0));
    }

    [Theory]
    [InlineData("1-4", "1-4")]
    [InlineData("4-2 7", "4, 3, 2, 7")]
    [InlineData("1、2,3", "1-3")]
    [InlineData("", null)]
    [InlineData("0", null)]
    [InlineData("1-2-3", null)]
    [InlineData("9", null)]
    public void Frame_lists_read_back_as_written(string text, string? expected) =>
        Assert.Equal(expected, AppearanceViewModel.FrameList(text, 8) is { } list ? AppearanceViewModel.FrameText(list) : null);
}
