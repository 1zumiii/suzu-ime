using System.IO.Compression;
using SuzuSettings.Services;
using Xunit;

namespace SuzuSettings.Tests;

public sealed class DiagnosticsBundleTests : IDisposable
{
    private readonly string _dir = Directory.CreateTempSubdirectory("suzu-diag-").FullName;
    public void Dispose() => Directory.Delete(_dir, recursive: true);

    [Fact]
    public void Bundle_has_logs_and_state_but_nothing_typed()
    {
        string logs = Path.Combine(_dir, "logs"), user = Path.Combine(_dir, "rime"), zip = Path.Combine(_dir, "out.zip");
        Directory.CreateDirectory(Path.Combine(logs, "settings-hang"));
        Directory.CreateDirectory(user);
        string profile = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        File.WriteAllText(Path.Combine(user, "input_log.jsonl"), "secret");
        File.WriteAllText(Path.Combine(user, "custom_phrase.txt"), "secret");
        File.WriteAllText(Path.Combine(logs, "settings-hang", "a.dmp"), "secret");
        File.WriteAllText(Path.Combine(logs, "rime.suzu.windows.1.WARNING.log"), "2.3 及以前的引擎留下的");
        File.WriteAllText(Path.Combine(user, "suzu_appearance.json"), "{}");
        File.WriteAllText(Path.Combine(logs, "settings-diagnostics.log.old"), "很久以前的");
        File.SetLastWriteTimeUtc(Path.Combine(logs, "settings-diagnostics.log.old"), DateTime.UtcNow.AddDays(-30));
        File.WriteAllText(Path.Combine(logs, "tip_diag.log"), "first line\n" + string.Concat(Enumerable.Repeat("0123456789\n", DiagnosticsBundle.MaxLogBytes / 11 + 10)));

        // 服务正开着写自己的日志
        using var open = new FileStream(Path.Combine(logs, "suzu_server.log"), FileMode.Create, FileAccess.Write, FileShare.ReadWrite);
        open.Write(System.Text.Encoding.UTF8.GetBytes($"dir={profile}\\AppData json={profile.Replace("\\", "\\\\")}"));
        open.Flush();
        // 打不开的跳过，不影响其余的
        using var locked = new FileStream(Path.Combine(logs, "settings-errors.log"), FileMode.Create, FileAccess.Write, FileShare.None);

        DiagnosticsBundle.Write(zip, logs, user, "版本 1");
        using ZipArchive z = ZipFile.OpenRead(zip);
        string Text(string name)
        {
            using var r = new StreamReader(z.GetEntry(name)!.Open());
            return r.ReadToEnd();
        }
        Assert.Equal(new[] { "suzu_appearance.json", "suzu_server.log", "tip_diag.log", "说明.txt" },
            z.Entries.Select(e => e.FullName).Where(n => n != "crashes.txt").Order(StringComparer.Ordinal));
        Assert.Equal("dir=%USERPROFILE%\\AppData json=%USERPROFILE%", Text("suzu_server.log"));
        Assert.StartsWith("版本 1", Text("说明.txt"));
        Assert.Contains("settings-errors.log", Text("说明.txt"));
        string tail = Text("tip_diag.log");
        Assert.StartsWith("0123456789\n", tail);
        Assert.InRange(tail.Length, DiagnosticsBundle.MaxLogBytes - 20, DiagnosticsBundle.MaxLogBytes);
        Assert.Empty(Directory.GetFiles(_dir, "*.tmp"));
    }
}
