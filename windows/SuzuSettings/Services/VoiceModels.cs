using System.IO.Compression;
using System.Security.Cryptography;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>语音输入的按键：单独的修饰键（分左右），或 F 键、组合键。Mods 是 RegisterHotKey 的 MOD_* 组合。</summary>
public readonly record struct VoiceKey(int Vk, int Mods = 0)
{
    public const int Alt = 1, Control = 2, Shift = 4;

    public static readonly VoiceKey Standard = new(0xA3);

    public string Label => Vk switch
    {
        0xA0 => "左 Shift",
        0xA1 => "右 Shift",
        0xA2 => "左 Ctrl",
        0xA3 => "右 Ctrl",
        _ => RimeKeyNames.FromKey(Vk, (Mods & Control) != 0, (Mods & Alt) != 0, (Mods & Shift) != 0) is { } name
            ? RimeKeyNames.Display(name) : $"键 {Vk}",
    };
}

/// <summary>
/// 语音输入用到的文件，设置程序下载，输入法服务读取（SuzuServer/src/voice_host.cpp 里的大小须一致）。
/// 放在 %LOCALAPPDATA%\Suzu\voice。纠错用的 PG200 与打字共用。
/// </summary>
public static class VoiceModels
{
    private const long SpeechSize = 49_852_403, PausesSize = 2_204_103;
    private const long LanguageSize = 52_811_488, VocabSize = 20_573;

    /// <summary>识别与断句两个模型当作一套“权重加词表”，用模型下载器一次下完。大小和校验值是压缩包的。</summary>
    public static readonly ModelCatalogItem Package = new(
        "voice", "千言万语", "zh.tzf.gz", 37_248_428, false, false,
        "TelegramMessenger/TinyASR", "e536ec4abc61625b162a37275b9bdb6b23c1cc5d/models",   // 文件在仓库的 models 目录里
        1_936_861, false, "silero_vad.onnx.gz",
        "533cd1ccf30fc6f4e0308dfa81f80f0323bacc51a927c1850a24e7a8e176bb59",
        "4f4fd094f7d05a852d037c5c190c91fd2c0b87047f4f788da63ad7322e7fbc13");

    public static long PackageBytes => Package.SizeBytes + Package.VocabSizeBytes;

    public static string DataDir => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu");

    public static bool HasSpeech(string dataDir) =>
        HasSize(Path.Combine(dataDir, "voice", "zh.tzf"), SpeechSize) &&
        HasSize(Path.Combine(dataDir, "voice", "silero_vad.onnx"), PausesSize);

    /// <summary>依次找模型库、单模型下载和用户自己放的那份，顺序与服务相同。</summary>
    public static bool HasLanguageModel(string dataDir, string userDir)
    {
        const string name = "suzu-uer6-pg200.q8_0.gguf";
        string library = Path.Combine(userDir, "pleroma"), single = Path.Combine(dataDir, "models");
        return new[]
        {
            (Path.Combine(library, name), Path.Combine(library, "suzu-uer.vocab.txt")),
            (Path.Combine(single, name), Path.Combine(single, "PG200.vocab.txt")),
            (Path.Combine(userDir, "suzu.gguf"), Path.Combine(userDir, "suzu.vocab.txt")),
        }.Any(p => HasSize(p.Item1, LanguageSize) && HasSize(p.Item2, VocabSize));
    }

    public static async Task InstallAsync(
        IModelDownloadService downloader, string dataDir, IProgress<double>? progress, CancellationToken cancellationToken)
    {
        var (speech, pauses) = await downloader.DownloadAiModelAsync(Package, progress, cancellationToken);
        string dir = Path.Combine(dataDir, "voice");
        Directory.CreateDirectory(dir);
        try
        {
            await UnpackAsync(speech, Package.Sha256, Path.Combine(dir, "zh.tzf"), SpeechSize, cancellationToken);
            await UnpackAsync(pauses, Package.VocabSha256, Path.Combine(dir, "silero_vad.onnx"), PausesSize, cancellationToken);
        }
        catch (InvalidDataException)
        {
            downloader.DiscardPartial(Package);   // 坏文件不能接着用，下次从头下
            throw new InvalidOperationException("文件不完整，请重新下载。");
        }
        downloader.DiscardPartial(Package);
    }

    private static async Task UnpackAsync(string packed, string sha256, string target, long size, CancellationToken cancellationToken)
    {
        string next = target + ".tmp";
        try
        {
            await using (FileStream input = File.OpenRead(packed))
            {
                string actual = Convert.ToHexString(await SHA256.HashDataAsync(input, cancellationToken));
                if (!actual.Equals(sha256, StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException();
                input.Position = 0;
                await using var gzip = new GZipStream(input, CompressionMode.Decompress);
                await using FileStream output = File.Create(next);
                await gzip.CopyToAsync(output, cancellationToken);
                if (output.Length != size) throw new InvalidDataException();
            }
            File.Move(next, target, overwrite: true);
        }
        finally
        {
            File.Delete(next);
        }
    }

    /// <summary>只删语音自己的文件，PG200 留着。</summary>
    public static void Remove(string dataDir)
    {
        string dir = Path.Combine(dataDir, "voice");
        if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
    }

    private static bool HasSize(string path, long size) => new FileInfo(path) is { Exists: true } f && f.Length == size;
}
