using System.Buffers.Binary;
using System.IO.Compression;
using System.Text;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>逐帧写动图，每秒 50 帧，循环播放。写完要 Dispose。</summary>
public interface IAnimationWriter : IDisposable
{
    void Add(PixelBoard frame);
}

/// <summary>PNG；给了 frames 时写成同样大小的多帧（APNG），全彩。</summary>
public sealed class PngWriter : IAnimationWriter
{
    private static readonly uint[] Crc = Enumerable.Range(0, 256).Select(n =>
    {
        uint c = (uint)n;
        for (int k = 0; k < 8; ++k) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        return c;
    }).ToArray();

    private readonly Stream _out;
    private readonly int _frames;
    private int _count;
    private uint _sequence;

    public PngWriter(Stream output, int frames = 0) => (_out, _frames) = (output, frames);

    public static byte[] Encode(PixelBoard image)
    {
        using var memory = new MemoryStream();
        using (var png = new PngWriter(memory)) png.Add(image);
        return memory.ToArray();
    }

    public void Add(PixelBoard f)
    {
        if (_count == 0)
        {
            _out.Write(new byte[] { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A });
            Chunk("IHDR", Big(f.Width, f.Height), new byte[] { 8, 2, 0, 0, 0 });
            if (_frames > 0) Chunk("acTL", Big(_frames, 0));
        }
        if (_frames > 0) Chunk("fcTL", Big((int)_sequence++, f.Width, f.Height, 0, 0), new byte[] { 0, 1, 0, 50, 0, 0 });
        byte[] data = Compress(f);
        if (_count++ == 0) Chunk("IDAT", data);
        else Chunk("fdAT", Big((int)_sequence++), data);
    }

    public void Dispose()
    {
        Chunk("IEND");
        _out.Flush();
    }

    private static byte[] Compress(PixelBoard f)
    {
        using var packed = new MemoryStream();
        using (var z = new ZLibStream(packed, CompressionLevel.Optimal, leaveOpen: true))
        {
            int stride = f.Width * 3;
            byte[] row = new byte[stride], above = new byte[stride], line = new byte[stride + 1];
            line[0] = 2;   // 每行只存和上一行的差
            for (int y = 0; y < f.Height; ++y)
            {
                for (int x = 0, s = y * f.Width * 4, d = 0; x < f.Width; ++x, s += 4, d += 3)
                {
                    (row[d], row[d + 1], row[d + 2]) = (f.Pixels[s + 2], f.Pixels[s + 1], f.Pixels[s]);
                }
                for (int i = 0; i < stride; ++i) line[i + 1] = (byte)(row[i] - above[i]);
                z.Write(line);
                (row, above) = (above, row);
            }
        }
        return packed.ToArray();
    }

    private static byte[] Big(params int[] values)
    {
        var bytes = new byte[values.Length * 4];
        for (int i = 0; i < values.Length; ++i) BinaryPrimitives.WriteInt32BigEndian(bytes.AsSpan(i * 4), values[i]);
        return bytes;
    }

    private void Chunk(string type, params byte[][] parts)
    {
        _out.Write(Big(parts.Sum(p => p.Length)));
        uint crc = 0xFFFFFFFF;
        foreach (byte[] part in parts.Prepend(Encoding.ASCII.GetBytes(type)))
        {
            foreach (byte b in part) crc = Crc[(crc ^ b) & 0xFF] ^ (crc >> 8);
            _out.Write(part);
        }
        _out.Write(Big((int)~crc));
    }
}

/// <summary>GIF，每帧自己选 256 种颜色。相近的颜色按固定的网点混开，渐变不起色带，画面不动的地方也不闪。</summary>
public sealed class GifWriter : IAnimationWriter
{
    private static readonly int[] Bayer = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
    private readonly BinaryWriter _out;
    private bool _started;

    public GifWriter(Stream output) => _out = new BinaryWriter(output, Encoding.ASCII, leaveOpen: true);

    public void Add(PixelBoard f)
    {
        if (!_started)
        {
            _started = true;
            _out.Write("GIF89a"u8);
            _out.Write((ushort)f.Width);
            _out.Write((ushort)f.Height);
            _out.Write(new byte[] { 0x70, 0, 0 });
            _out.Write(new byte[] { 0x21, 0xFF, 11 });
            _out.Write("NETSCAPE2.0"u8);
            _out.Write(new byte[] { 3, 1, 0, 0, 0 });
        }
        (byte[] palette, byte[] indexes) = Quantize(f);
        _out.Write(new byte[] { 0x21, 0xF9, 4, 4, 2, 0, 0, 0, 0x2C, 0, 0, 0, 0 });   // 停 2/100 秒
        _out.Write((ushort)f.Width);
        _out.Write((ushort)f.Height);
        _out.Write((byte)0x87);
        _out.Write(palette);
        Pack(indexes);
    }

    public void Dispose()
    {
        _out.Write((byte)0x3B);
        _out.Dispose();
    }

    /// <summary>按每通道 5 位统计颜色，反复把跨度最大的一组从中位数切开，得到 256 组。</summary>
    private static (byte[] Palette, byte[] Indexes) Quantize(PixelBoard f)
    {
        var count = new int[32768];
        var sum = new long[32768 * 3];
        byte[] px = f.Pixels;
        for (int i = 0; i < px.Length; i += 4)
        {
            int key = px[i + 2] >> 3 << 10 | px[i + 1] >> 3 << 5 | px[i] >> 3;
            ++count[key];
            sum[key * 3] += px[i + 2];
            sum[key * 3 + 1] += px[i + 1];
            sum[key * 3 + 2] += px[i];
        }
        static int Part(int key, int axis) => key >> (10 - 5 * axis) & 31;
        var boxes = new List<(int[] Keys, int Axis, long Weight)>();
        void Put(int[] keys)
        {
            int axis = 0, widest = -1;
            for (int a = 0; a < 3; ++a)
            {
                int lo = 31, hi = 0;
                foreach (int k in keys) (lo, hi) = (Math.Min(lo, Part(k, a)), Math.Max(hi, Part(k, a)));
                if (hi - lo > widest) (widest, axis) = (hi - lo, a);
            }
            long pixels = 0;
            foreach (int k in keys) pixels += count[k];
            boxes.Add((keys, axis, keys.Length < 2 ? 0 : (long)(widest * widest * Math.Sqrt(pixels)) + 1));
        }
        Put(Enumerable.Range(0, 32768).Where(k => count[k] > 0).ToArray());
        while (boxes.Count < 256)
        {
            int at = 0;
            for (int i = 1; i < boxes.Count; ++i) if (boxes[i].Weight > boxes[at].Weight) at = i;
            var (keys, axis, weight) = boxes[at];
            if (weight == 0) break;
            Array.Sort(keys, (a, b) => Part(a, axis) != Part(b, axis) ? Part(a, axis) - Part(b, axis) : a - b);
            long half = 0, total = 0;
            foreach (int k in keys) total += count[k];
            int cut = 0;
            while (cut < keys.Length - 1 && (half += count[keys[cut++]]) * 2 < total) { }
            cut = Math.Clamp(cut, 1, keys.Length - 1);
            boxes.RemoveAt(at);
            Put(keys[..cut]);
            Put(keys[cut..]);
        }
        var palette = new byte[768];
        Span<long> c = stackalloc long[3];
        for (int b = 0; b < boxes.Count; ++b)
        {
            long n = 0;
            c.Clear();
            foreach (int k in boxes[b].Keys)
            {
                n += count[k];
                for (int a = 0; a < 3; ++a) c[a] += sum[k * 3 + a];
            }
            for (int a = 0; a < 3; ++a) palette[b * 3 + a] = (byte)(c[a] / n);
        }
        var nearest = new short[32768];
        Array.Fill(nearest, (short)-1);
        var indexes = new byte[f.Width * f.Height];
        for (int i = 0; i < indexes.Length; ++i)
        {
            int nudge = (Bayer[(i / f.Width & 3) * 4 + (i % f.Width & 3)] - 8) / 2;
            int r = Math.Clamp(px[i * 4 + 2] + nudge, 0, 255), g = Math.Clamp(px[i * 4 + 1] + nudge, 0, 255), bl = Math.Clamp(px[i * 4] + nudge, 0, 255);
            int key = r >> 3 << 10 | g >> 3 << 5 | bl >> 3;
            if (nearest[key] < 0)
            {
                int best = int.MaxValue, cr = (r & 0xF8) + 4, cg = (g & 0xF8) + 4, cb = (bl & 0xF8) + 4;
                for (int p = 0; p < boxes.Count; ++p)
                {
                    int dr = palette[p * 3] - cr, dg = palette[p * 3 + 1] - cg, db = palette[p * 3 + 2] - cb, d = dr * dr * 3 + dg * dg * 6 + db * db;
                    if (d < best) (best, nearest[key]) = (d, (short)p);
                }
            }
            indexes[i] = (byte)nearest[key];
        }
        return (palette, indexes);
    }

    private void Pack(byte[] indexes)
    {
        const int clear = 256, end = 257;
        _out.Write((byte)8);
        var block = new byte[256];
        int held = 0, bits = 0, size = 9, next = end + 1, prefix = indexes[0];
        uint pending = 0;
        var table = new Dictionary<int, int>();
        void Flush()
        {
            if (held == 0) return;
            block[0] = (byte)held;
            _out.Write(block, 0, held + 1);
            held = 0;
        }
        void Emit(int code)
        {
            pending |= (uint)code << bits;
            for (bits += size; bits >= 8; bits -= 8, pending >>= 8)
            {
                block[++held] = (byte)pending;
                if (held == 255) Flush();
            }
        }
        Emit(clear);
        for (int i = 1; i < indexes.Length; ++i)
        {
            int key = prefix << 8 | indexes[i];
            if (table.TryGetValue(key, out int code))
            {
                prefix = code;
                continue;
            }
            Emit(prefix);
            if (next == 4096)
            {
                Emit(clear);
                table.Clear();
                (size, next) = (9, end + 1);
            }
            else
            {
                if (next == 1 << size) ++size;
                table[key] = next++;
            }
            prefix = indexes[i];
        }
        Emit(prefix);
        Emit(end);
        if (bits > 0) block[++held] = (byte)pending;
        Flush();
        _out.Write((byte)0);
    }
}
