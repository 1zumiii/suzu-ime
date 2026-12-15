using SuzuSettings.Services;
using Xunit;

namespace SuzuSettings.Tests;

public class GrammarSwitchTests
{
    [Fact]
    public void Off_writes_patch_and_on_removes_it()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-grammar-" + Guid.NewGuid().ToString("N"));
        try
        {
            Assert.True(GrammarSwitch.IsEnabled(dir));
            GrammarSwitch.SetEnabled(dir, false);
            Assert.False(GrammarSwitch.IsEnabled(dir));
            string text = File.ReadAllText(Path.Combine(dir, GrammarSwitch.PatchFileName));
            Assert.Contains("grammar/language: \"\"", text);
            GrammarSwitch.SetEnabled(dir, true);
            Assert.True(GrammarSwitch.IsEnabled(dir));
            GrammarSwitch.SetEnabled(dir, true);
        }
        finally
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Auto_patch_from_core_counts_as_enabled()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-grammar-" + Guid.NewGuid().ToString("N"));
        try
        {
            Directory.CreateDirectory(dir);
            File.WriteAllText(Path.Combine(dir, GrammarSwitch.PatchFileName),
                GrammarSwitch.AutoMarker + "\r\npatch:\n  grammar/language: \"\"\n");
            Assert.True(GrammarSwitch.IsEnabled(dir));
            GrammarSwitch.SetEnabled(dir, false);
            Assert.False(GrammarSwitch.IsEnabled(dir));
        }
        finally
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, true);
        }
    }
}
