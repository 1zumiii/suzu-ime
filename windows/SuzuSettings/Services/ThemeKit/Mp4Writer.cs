using System.Runtime.InteropServices;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>用系统的 Media Foundation 写 H.264 的 MP4，每秒 50 帧。写完要 Dispose。</summary>
public sealed unsafe partial class Mp4Writer : IAnimationWriter
{
    private const int Fps = 50;
    private const long Tick = 10_000_000 / Fps;   // 单位 100 ns

    private readonly string _file;
    private nint _writer;
    private int _width, _height;
    private uint _stream;
    private long _count;
    private bool _started, _failed;

    public Mp4Writer(string file)
    {
        _file = file;
        try
        {
            Check(MFStartup(0x20070, 0));
        }
        catch (DllNotFoundException)
        {
            throw new ThemeFailure("系统缺少媒体功能包，不能导出 MP4");
        }
        _started = true;
    }

    public void Add(PixelBoard frame)
    {
        try
        {
            if (_writer == 0) Begin(frame.Width, frame.Height);
            Write(frame);
        }
        catch
        {
            _failed = true;
            throw;
        }
    }

    public void Dispose()
    {
        if (!_started) return;
        _started = false;
        try
        {
            if (_writer != 0 && !_failed) Check(((delegate* unmanaged[Stdcall]<nint, int>)Slot(_writer, 11))(_writer));   // Finalize
        }
        finally
        {
            Release(ref _writer);
            MFShutdown();
        }
    }

    private void Begin(int width, int height)
    {
        // H.264 的宽高要是偶数，太小的编码器不收；补的地方沿用边上的颜色
        (_width, _height) = (Math.Max(64, width + 1 & ~1), Math.Max(64, height + 1 & ~1));
        nint options = 0, output = 0, input = 0;
        try
        {
            Check(MFCreateAttributes(out options, 1));
            SetGuid(options, new("150ff23f-4abc-478b-ac4f-e1916fba1cca"), new("dc6cd05d-b9d0-40ef-bd35-fa622c1ab28a"));   // 文件先写成 .tmp，封装要说明是 MP4
            Check(MFCreateSinkWriterFromURL(_file, 0, options, out _writer));
            output = MediaType(0x34363248);   // H264
            SetNumber(output, new("20332624-fb0d-4d9e-bd0d-cbf6786c102e"), (uint)Math.Clamp(_width * (long)_height * Fps * 2 / 5, 2_000_000, 40_000_000));   // 码率
            SetNumber(output, new("ad76a80b-2d5c-4e0b-b375-64e520137036"), 100);   // High
            uint stream = 0;
            Check(((delegate* unmanaged[Stdcall]<nint, nint, uint*, int>)Slot(_writer, 3))(_writer, output, &stream));   // AddStream
            _stream = stream;
            input = MediaType(0x3231564E);   // NV12
            Check(((delegate* unmanaged[Stdcall]<nint, uint, nint, nint, int>)Slot(_writer, 4))(_writer, _stream, input, 0));   // SetInputMediaType
            Check(((delegate* unmanaged[Stdcall]<nint, int>)Slot(_writer, 5))(_writer));   // BeginWriting
        }
        finally
        {
            Release(ref options);
            Release(ref output);
            Release(ref input);
        }
    }

    private void Write(PixelBoard frame)
    {
        nint buffer = 0, sample = 0;
        try
        {
            int size = _width * _height * 3 / 2;
            Check(MFCreateMemoryBuffer((uint)size, out buffer));
            byte* to;
            Check(((delegate* unmanaged[Stdcall]<nint, byte**, uint*, uint*, int>)Slot(buffer, 3))(buffer, &to, null, null));   // Lock
            Convert(frame, new Span<byte>(to, size));
            Check(((delegate* unmanaged[Stdcall]<nint, int>)Slot(buffer, 4))(buffer));   // Unlock
            Check(((delegate* unmanaged[Stdcall]<nint, uint, int>)Slot(buffer, 6))(buffer, (uint)size));   // SetCurrentLength
            Check(MFCreateSample(out sample));
            Check(((delegate* unmanaged[Stdcall]<nint, nint, int>)Slot(sample, 42))(sample, buffer));   // AddBuffer
            Check(((delegate* unmanaged[Stdcall]<nint, long, int>)Slot(sample, 36))(sample, _count++ * Tick));   // SetSampleTime
            Check(((delegate* unmanaged[Stdcall]<nint, long, int>)Slot(sample, 38))(sample, Tick));   // SetSampleDuration
            Check(((delegate* unmanaged[Stdcall]<nint, uint, nint, int>)Slot(_writer, 6))(_writer, _stream, sample));   // WriteSample
        }
        finally
        {
            Release(ref sample);
            Release(ref buffer);
        }
    }

    /// <summary>BGRA 转 NV12：BT.709，亮度 16～235。色度取 2×2 的平均。</summary>
    private void Convert(PixelBoard f, Span<byte> to)
    {
        byte[] px = f.Pixels;
        int At(int x, int y) => (Math.Min(y, f.Height - 1) * f.Width + Math.Min(x, f.Width - 1)) * 4;
        for (int y = 0; y < _height; y++)
        {
            for (int x = 0; x < _width; x++)
            {
                int i = At(x, y);
                to[y * _width + x] = (byte)(16.5 + 0.18259 * px[i + 2] + 0.61423 * px[i + 1] + 0.06201 * px[i]);
            }
        }
        int uv = _width * _height;
        for (int y = 0; y < _height; y += 2)
        {
            for (int x = 0; x < _width; x += 2)
            {
                int a = At(x, y), b = At(x + 1, y), c = At(x, y + 1), d = At(x + 1, y + 1);
                double Mean(int k) => (px[a + k] + px[b + k] + px[c + k] + px[d + k]) / 4.0;
                double blue = Mean(0), green = Mean(1), red = Mean(2);
                to[uv++] = (byte)(128.5 - 0.10064 * red - 0.33857 * green + 0.43922 * blue);
                to[uv++] = (byte)(128.5 + 0.43922 * red - 0.39894 * green - 0.04027 * blue);
            }
        }
    }

    private nint MediaType(uint format)
    {
        Check(MFCreateMediaType(out nint t));
        SetGuid(t, new("48eba18e-f8c9-4687-bf11-0a74c9f96a8f"), new("73646976-0000-0010-8000-00aa00389b71"));   // 视频
        SetGuid(t, new("f7e34c9a-42e8-4714-b74b-cb29d72c35e5"), new(format, 0, 0x10, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71));
        SetPair(t, new("1652c33d-d6b2-4012-b834-72030849a37d"), (uint)_width, (uint)_height);
        SetPair(t, new("c459a2e8-3d2c-4e44-b132-fee5156c7bb0"), Fps, 1);
        SetPair(t, new("c6376a1e-8d0a-4027-be45-6d9a0ad39bb6"), 1, 1);
        SetNumber(t, new("e2724bb8-e676-4806-b4b2-a8d6efb44ccd"), 2);   // 逐行
        SetNumber(t, new("dbfbe4d7-0740-4ee0-8192-850ab0e21935"), 2);   // 以下四项：BT.709，16～235
        SetNumber(t, new("5fb0fce9-be5c-4935-a811-ec838f8eed93"), 5);
        SetNumber(t, new("3e23d450-2c75-4d25-a00e-b91670d12327"), 1);
        SetNumber(t, new("c21b8ee5-b956-4071-8daf-325edf5cab11"), 2);
        return t;
    }

    // ---------------------------------------------------------------- 系统接口，编号是虚表里的位置

    private static void* Slot(nint com, int index) => (*(void***)com)[index];

    private static void SetNumber(nint t, Guid key, uint value) => Check(((delegate* unmanaged[Stdcall]<nint, Guid*, uint, int>)Slot(t, 21))(t, &key, value));
    private static void SetPair(nint t, Guid key, uint high, uint low) => Check(((delegate* unmanaged[Stdcall]<nint, Guid*, ulong, int>)Slot(t, 22))(t, &key, (ulong)high << 32 | low));
    private static void SetGuid(nint t, Guid key, Guid value) => Check(((delegate* unmanaged[Stdcall]<nint, Guid*, Guid*, int>)Slot(t, 24))(t, &key, &value));

    private static void Release(ref nint com)
    {
        if (com != 0) Marshal.Release(com);
        com = 0;
    }

    private static void Check(int hr)
    {
        if (hr < 0) throw new ThemeFailure($"MP4 没有写成（0x{hr:X8}）");
    }

    [LibraryImport("mfplat.dll")] private static partial int MFStartup(uint version, uint flags);
    [LibraryImport("mfplat.dll")] private static partial int MFShutdown();
    [LibraryImport("mfplat.dll")] private static partial int MFCreateAttributes(out nint attributes, uint size);
    [LibraryImport("mfplat.dll")] private static partial int MFCreateMediaType(out nint type);
    [LibraryImport("mfplat.dll")] private static partial int MFCreateSample(out nint sample);
    [LibraryImport("mfplat.dll")] private static partial int MFCreateMemoryBuffer(uint size, out nint buffer);
    [LibraryImport("mfreadwrite.dll", StringMarshalling = StringMarshalling.Utf16)]
    private static partial int MFCreateSinkWriterFromURL(string url, nint stream, nint attributes, out nint writer);
}
