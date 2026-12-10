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
}
