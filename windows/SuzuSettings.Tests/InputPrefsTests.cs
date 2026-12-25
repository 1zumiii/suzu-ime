using SuzuSettings.Services;
using Xunit;

namespace SuzuSettings.Tests;

public sealed class InputPrefsTests
{
    [Fact]
    public void Both_switches_default_off_and_are_saved_at_once()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-input-prefs-" + Guid.NewGuid().ToString("N")), file = Path.Combine(dir, "input_prefs.json");
        try
        {
            var prefs = new InputPrefs(dir);
            Assert.False(prefs.EnglishFocusHint || prefs.EnglishIdleRevert);
            Assert.False(Directory.Exists(dir));                    // 只看一眼不产生文件
            prefs.EnglishIdleRevert = true;
            Assert.Equal("""{"englishFocusHint":false,"englishIdleRevert":true}""", File.ReadAllText(file));
            var again = new InputPrefs(dir);
            Assert.Equal((false, true), (again.EnglishFocusHint, again.EnglishIdleRevert));
            File.WriteAllText(file, "{");
            Assert.False(new InputPrefs(dir).EnglishIdleRevert);
        }
        finally
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, true);
        }
    }
}
