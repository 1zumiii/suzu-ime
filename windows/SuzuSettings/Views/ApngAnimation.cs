using System.Buffers.Binary;
using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Graphics.Imaging;
using Windows.Storage.Streams;

namespace SuzuSettings.Views;

/// <summary>
/// 解码 APNG 动图帧序列，供设置页预览播放（WinUI 的 BitmapImage 只画 APNG 第一帧）。
/// 算法与 SuzuSkin 的 DecodeApng 一致：按 fcTL/IDAT/fdAT 拆帧，用系统 WIC 解码每帧并按 dispose/blend 合成到画布。
/// 普通静态 PNG（无 acTL）返回 null，调用方直接走 BitmapImage。
/// </summary>
internal sealed class ApngFrames
{
    private const uint MaxSide = 4096;
    private const long MaxTotalPixels = 64L * 1024 * 1024;
    private const int MaxFrames = 120;
    private const int MaxCacheEntries = 16;
    private static readonly byte[] PngSig = [137, 80, 78, 71, 13, 10, 26, 10];
    private static readonly Dictionary<string, (DateTime Mtime, ApngFrames Frames)> s_cache = new(StringComparer.OrdinalIgnoreCase);

    public required IReadOnlyList<ImageSource> Frames { get; init; }
    public required IReadOnlyList<TimeSpan> Delays { get; init; }
    public double TotalSeconds { get; private set; }

    /// <summary>按连续时钟计算当前帧及距下一帧的剩余时间，避免重建控件时跳回第 0 帧。</summary>
    public ImageSource FrameAt(double elapsedSeconds, out TimeSpan nextDelay)
    {
        if (Frames.Count <= 1 || !(TotalSeconds > 0))
        {
            nextDelay = TimeSpan.FromMilliseconds(100);
            return Frames[0];
        }
        double t = elapsedSeconds % TotalSeconds;
        if (t < 0) t += TotalSeconds;
        double acc = 0;
        for (int i = 0; i < Frames.Count; i++)
        {
            double d = Delays[i].TotalSeconds;
            acc += d;
            if (t < acc)
            {
                nextDelay = TimeSpan.FromSeconds(Math.Max(0.016, acc - t));
                return Frames[i];
            }
        }
        nextDelay = Delays[^1];
        return Frames[^1];
    }

    /// <summary>同步读取已解码的 APNG 缓存，命中时避免异步闪白。</summary>
    public static ApngFrames? TryGetCached(string path)
    {
        try
        {
            if (path.Length == 0 || !File.Exists(path)) return null;
            DateTime mtime = File.GetLastWriteTimeUtc(path);
            if (s_cache.TryGetValue(path, out var hit) && hit.Mtime == mtime) return hit.Frames;
        }
        catch
        {
        }
        return null;
    }

    private sealed record Chunk(string Type, int DataOffset, int DataLength);

    private sealed class RawFrame
    {
        public uint W, H, X, Y;
        public ushort DelayNum, DelayDen;
        public byte Dispose, Blend;
        public readonly List<byte[]> DataParts = [];
    }

    /// <summary>快速检查文件头里有没有 acTL 块（非 APNG 直接跳过，不触发异步解码）。</summary>
    public static bool IsApngFile(string path)
    {
        try
        {
            if (path.Length == 0 || !File.Exists(path)) return false;
            using FileStream fs = File.OpenRead(path);
            byte[] header = new byte[Math.Min(fs.Length, 4096)];
            int read = fs.Read(header, 0, header.Length);
            if (read < 33 || !header.AsSpan(0, 8).SequenceEqual(PngSig)) return false;
            int pos = 8;
            while (pos + 12 <= read)
            {
                uint len = BinaryPrimitives.ReadUInt32BigEndian(header.AsSpan(pos, 4));
                ReadOnlySpan<byte> type = header.AsSpan(pos + 4, 4);
                if (type.SequenceEqual("acTL"u8)) return true;
                if (type.SequenceEqual("IDAT"u8) || type.SequenceEqual("IEND"u8)) return false;
                long next = (long)pos + 12 + len;
                if (next > read) return false;
                pos = (int)next;
            }
            return false;
        }
        catch
        {
            return false;
        }
    }

    /// <summary>异步解码 APNG；不是多帧 APNG 或解码失败时返回 null。</summary>
    public static async Task<ApngFrames?> LoadAsync(string path, CancellationToken ct)
    {
        if (TryGetCached(path) is { } cached) return cached;
        DateTime mtime = default;
        byte[] bytes;
        try
        {
            mtime = File.GetLastWriteTimeUtc(path);
            bytes = await File.ReadAllBytesAsync(path, ct);
        }
        catch
        {
            return null;
        }
        if (bytes.Length < 33 || !bytes.AsSpan(0, 8).SequenceEqual(PngSig)) return null;

        List<Chunk> chunks = ParseChunks(bytes);
        if (chunks.Count == 0 || chunks[0].Type != "IHDR" || chunks[0].DataLength < 13) return null;

        bool hasActl = false;
        foreach (Chunk c in chunks)
        {
            if (c.Type == "IDAT") break;
            if (c.Type == "acTL") { hasActl = true; break; }
        }
        if (!hasActl) return null;

        uint cwU = BinaryPrimitives.ReadUInt32BigEndian(bytes.AsSpan(chunks[0].DataOffset, 4));
        uint chU = BinaryPrimitives.ReadUInt32BigEndian(bytes.AsSpan(chunks[0].DataOffset + 4, 4));
        if (cwU == 0 || chU == 0 || cwU > MaxSide || chU > MaxSide) return null;
        int cw = (int)cwU, ch = (int)chU;

        long fit = MaxTotalPixels / ((long)cw * ch);
        int limit = (int)Math.Min(MaxFrames, Math.Max(0, fit - 1));
        if (limit < 2) return null;

        var extras = new List<Chunk>();
        var rawFrames = new List<RawFrame>();
        RawFrame? current = null;

        foreach (Chunk c in chunks)
        {
            if (c.Type is "PLTE" or "tRNS")
            {
                extras.Add(c);
            }
            else if (c.Type == "fcTL" && c.DataLength >= 26)
            {
                if (rawFrames.Count >= limit) break;
                int o = c.DataOffset;
                current = new RawFrame
                {
                    W = BinaryPrimitives.ReadUInt32BigEndian(bytes.AsSpan(o + 4, 4)),
                    H = BinaryPrimitives.ReadUInt32BigEndian(bytes.AsSpan(o + 8, 4)),
                    X = BinaryPrimitives.ReadUInt32BigEndian(bytes.AsSpan(o + 12, 4)),
                    Y = BinaryPrimitives.ReadUInt32BigEndian(bytes.AsSpan(o + 16, 4)),
                    DelayNum = BinaryPrimitives.ReadUInt16BigEndian(bytes.AsSpan(o + 20, 2)),
                    DelayDen = BinaryPrimitives.ReadUInt16BigEndian(bytes.AsSpan(o + 22, 2)),
                    Dispose = bytes[o + 24],
                    Blend = bytes[o + 25],
                };
                rawFrames.Add(current);
            }
            else if (c.Type == "IDAT" && current != null)
            {
                current.DataParts.Add(bytes.AsSpan(c.DataOffset, c.DataLength).ToArray());
            }
            else if (c.Type == "fdAT" && c.DataLength >= 4 && current != null)
            {
                current.DataParts.Add(bytes.AsSpan(c.DataOffset + 4, c.DataLength - 4).ToArray());
            }
        }
        if (rawFrames.Count < 2) return null;

        byte[] canvas = new byte[cw * ch * 4];
        byte[]? saved = null;
        var bitmaps = new List<ImageSource>(rawFrames.Count);
        var delays = new List<TimeSpan>(rawFrames.Count);

        for (int i = 0; i < rawFrames.Count; i++)
        {
            ct.ThrowIfCancellationRequested();
            RawFrame fr = rawFrames[i];
            if (fr.W == 0 || fr.H == 0 || fr.W > MaxSide || fr.H > MaxSide || fr.DataParts.Count == 0) break;

            byte[] framePng = BuildSinglePng(bytes, chunks[0], extras, fr);
            (byte[] bgra, int fw, int fh)? decoded = await DecodeBgraAsync(framePng);
            if (decoded is not { } dec) break;

            byte dispose = fr.Dispose;
            if (i == 0 && dispose == 2) dispose = 1;
            if (dispose == 2)
            {
                saved ??= new byte[canvas.Length];
                System.Buffer.BlockCopy(canvas, 0, saved, 0, canvas.Length);
            }

            DrawFrameBgra(canvas, cw, ch, dec.bgra, dec.fw, dec.fh, (int)fr.X, (int)fr.Y, fr.Blend == 1);

            var wb = new WriteableBitmap(cw, ch);
            using (Stream pixelStream = wb.PixelBuffer.AsStream())
            {
                pixelStream.Write(canvas, 0, canvas.Length);
            }
            wb.Invalidate();
            bitmaps.Add(wb);

            double den = fr.DelayDen == 0 ? 100.0 : fr.DelayDen;
            double sec = fr.DelayNum / den;
            if (sec < 0.02) sec = 0.1;
            delays.Add(TimeSpan.FromSeconds(Math.Clamp(sec, 0.02, 10.0)));

            if (dispose == 1)
            {
                ClearRect(canvas, cw, ch, (int)fr.X, (int)fr.Y, dec.fw, dec.fh);
            }
            else if (dispose == 2 && saved != null)
            {
                System.Buffer.BlockCopy(saved, 0, canvas, 0, canvas.Length);
            }
        }

        if (bitmaps.Count < 2) return null;
        double total = 0;
        foreach (TimeSpan d in delays) total += d.TotalSeconds;
        var result = new ApngFrames { Frames = bitmaps, Delays = delays, TotalSeconds = total };
        if (s_cache.Count >= MaxCacheEntries) s_cache.Clear();
        s_cache[path] = (mtime, result);
        return result;
    }

    private static List<Chunk> ParseChunks(byte[] bytes)
    {
        var list = new List<Chunk>();
        int pos = 8;
        while (pos + 12 <= bytes.Length)
        {
            uint len = BinaryPrimitives.ReadUInt32BigEndian(bytes.AsSpan(pos, 4));
            if (len > int.MaxValue || pos + 12L + len > bytes.Length) break;
            string type = System.Text.Encoding.ASCII.GetString(bytes, pos + 4, 4);
            list.Add(new Chunk(type, pos + 8, (int)len));
            pos += 12 + (int)len;
            if (type == "IEND") break;
        }
        return list;
    }

    private static byte[] BuildSinglePng(byte[] src, Chunk ihdrChunk, List<Chunk> extras, RawFrame fr)
    {
        using var ms = new MemoryStream();
        ms.Write(PngSig, 0, PngSig.Length);

        byte[] hdr = src.AsSpan(ihdrChunk.DataOffset, 13).ToArray();
        BinaryPrimitives.WriteUInt32BigEndian(hdr.AsSpan(0, 4), fr.W);
        BinaryPrimitives.WriteUInt32BigEndian(hdr.AsSpan(4, 4), fr.H);
        WriteChunk(ms, "IHDR"u8, hdr);

        foreach (Chunk e in extras)
        {
            WriteChunk(ms, System.Text.Encoding.ASCII.GetBytes(e.Type), src.AsSpan(e.DataOffset, e.DataLength));
        }

        int totalIdat = 0;
        foreach (byte[] part in fr.DataParts) totalIdat += part.Length;
        byte[] idat = new byte[totalIdat];
        int offset = 0;
        foreach (byte[] part in fr.DataParts)
        {
            System.Buffer.BlockCopy(part, 0, idat, offset, part.Length);
            offset += part.Length;
        }
        WriteChunk(ms, "IDAT"u8, idat);
        WriteChunk(ms, "IEND"u8, ReadOnlySpan<byte>.Empty);
        return ms.ToArray();
    }

    private static void WriteChunk(MemoryStream ms, ReadOnlySpan<byte> type, ReadOnlySpan<byte> data)
    {
        Span<byte> lenBuf = stackalloc byte[4];
        BinaryPrimitives.WriteUInt32BigEndian(lenBuf, (uint)data.Length);
        ms.Write(lenBuf);
        ms.Write(type);
        if (!data.IsEmpty) ms.Write(data);

        uint crc = 0xFFFFFFFFu;
        crc = UpdateCrc(crc, type);
        if (!data.IsEmpty) crc = UpdateCrc(crc, data);
        Span<byte> crcBuf = stackalloc byte[4];
        BinaryPrimitives.WriteUInt32BigEndian(crcBuf, crc ^ 0xFFFFFFFFu);
        ms.Write(crcBuf);
    }

    private static uint UpdateCrc(uint crc, ReadOnlySpan<byte> bytes)
    {
        foreach (byte b in bytes)
        {
            crc ^= b;
            for (int k = 0; k < 8; k++)
            {
                crc = (crc & 1) != 0 ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
            }
        }
        return crc;
    }

    private static async Task<(byte[] Bgra, int W, int H)?> DecodeBgraAsync(byte[] png)
    {
        try
        {
            using var stream = new InMemoryRandomAccessStream();
            await stream.WriteAsync(png.AsBuffer());
            stream.Seek(0);
            BitmapDecoder decoder = await BitmapDecoder.CreateAsync(BitmapDecoder.PngDecoderId, stream);
            PixelDataProvider provider = await decoder.GetPixelDataAsync(
                BitmapPixelFormat.Bgra8,
                BitmapAlphaMode.Premultiplied,
                new BitmapTransform(),
                ExifOrientationMode.IgnoreExifOrientation,
                ColorManagementMode.DoNotColorManage);
            return (provider.DetachPixelData(), (int)decoder.PixelWidth, (int)decoder.PixelHeight);
        }
        catch
        {
            return null;
        }
    }

    // WriteableBitmap 使用预乘 BGRA8；over 模式按预乘 Porter-Duff SrcOver 合成。
    private static void DrawFrameBgra(byte[] canvas, int cw, int ch, byte[] img, int w, int h, int x0, int y0, bool over)
    {
        for (int y = 0; y < h; y++)
        {
            int cy = y0 + y;
            if ((uint)cy >= (uint)ch) continue;
            for (int x = 0; x < w; x++)
            {
                int cx = x0 + x;
                if ((uint)cx >= (uint)cw) continue;
                int di = (cy * cw + cx) * 4;
                int si = (y * w + x) * 4;
                if (!over)
                {
                    canvas[di] = img[si];
                    canvas[di + 1] = img[si + 1];
                    canvas[di + 2] = img[si + 2];
                    canvas[di + 3] = img[si + 3];
                }
                else
                {
                    int sa = img[si + 3];
                    if (sa == 0) continue;
                    if (sa == 255)
                    {
                        canvas[di] = img[si];
                        canvas[di + 1] = img[si + 1];
                        canvas[di + 2] = img[si + 2];
                        canvas[di + 3] = 255;
                    }
                    else
                    {
                        int inv = 255 - sa;
                        canvas[di] = (byte)Math.Min(255, img[si] + (canvas[di] * inv + 127) / 255);
                        canvas[di + 1] = (byte)Math.Min(255, img[si + 1] + (canvas[di + 1] * inv + 127) / 255);
                        canvas[di + 2] = (byte)Math.Min(255, img[si + 2] + (canvas[di + 2] * inv + 127) / 255);
                        canvas[di + 3] = (byte)Math.Min(255, sa + (canvas[di + 3] * inv + 127) / 255);
                    }
                }
            }
        }
    }

    private static void ClearRect(byte[] canvas, int cw, int ch, int x0, int y0, int w, int h)
    {
        int yStart = Math.Max(0, y0);
        int yEnd = Math.Min(ch, y0 + h);
        int xStart = Math.Max(0, x0);
        int xEnd = Math.Min(cw, x0 + w);
        int rowBytes = Math.Max(0, xEnd - xStart) * 4;
        if (rowBytes == 0) return;
        for (int y = yStart; y < yEnd; y++)
        {
            Array.Clear(canvas, (y * cw + xStart) * 4, rowBytes);
        }
    }
}
