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
            Assert.Equal("""{"englishFocusHint":false,"englishIdleRevert":true,"windowScale":1,"voiceInput":false,"voiceKey":163,"voiceMods":0}""", File.ReadAllText(file));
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

    [Fact]
    public void Window_size_is_kept_in_range_and_saved_with_the_switches()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-input-prefs-" + Guid.NewGuid().ToString("N")), file = Path.Combine(dir, "input_prefs.json");
        try
        {
            var prefs = new InputPrefs(dir);
            Assert.Equal(100, prefs.WindowPercent);
            prefs.EnglishFocusHint = true;
            prefs.WindowPercent = 85;
            Assert.Equal("""{"englishFocusHint":true,"englishIdleRevert":false,"windowScale":0.85,"voiceInput":false,"voiceKey":163,"voiceMods":0}""", File.ReadAllText(file));
            Assert.Equal((85, true), (new InputPrefs(dir).WindowPercent, new InputPrefs(dir).EnglishFocusHint));
            int told = 0;
            prefs.PropertyChanged += (_, _) => told++;
            prefs.WindowPercent = double.NaN;                       // 清空数字框：值不变，但要通知界面变回来
            Assert.Equal((85, 1), (prefs.WindowPercent, told));
            prefs.WindowPercent = 300;
            Assert.Equal(150, prefs.WindowPercent);
            File.WriteAllText(file, """{"windowScale":"big"}""");
            Assert.Equal(100, new InputPrefs(dir).WindowPercent);
        }
        finally
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Voice_switch_and_key_are_saved_with_the_others()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-input-prefs-" + Guid.NewGuid().ToString("N")), file = Path.Combine(dir, "input_prefs.json");
        try
        {
            var prefs = new InputPrefs(dir);
            Assert.Equal((false, VoiceKey.Standard), (prefs.VoiceInput, prefs.VoiceKey));
            prefs.EnglishFocusHint = true;
            prefs.VoiceInput = true;
            prefs.VoiceKey = new VoiceKey('D', VoiceKey.Control | VoiceKey.Alt);
            var again = new InputPrefs(dir);
            Assert.Equal((true, true, prefs.VoiceKey), (again.EnglishFocusHint, again.VoiceInput, again.VoiceKey));
            Assert.Equal("Ctrl+Alt+D", again.VoiceKey.Label);
            File.WriteAllText(file, """{"voiceInput":true,"voiceKey":999}""");
            Assert.Equal((true, "右 Ctrl"), (new InputPrefs(dir).VoiceInput, new InputPrefs(dir).VoiceKey.Label));
        }
        finally
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, true);
        }
    }
}
