using System.Diagnostics.CodeAnalysis;
using System.Runtime.InteropServices;

namespace PicView.Core.ImageDecoding;

/// <summary>
/// AOT-safe P/Invoke bindings for <c>LimeNativeCodecs.dll</c> (ASWF OpenEXRCore + Microsoft DirectXTex).
/// Gracefully reports unavailable when the native DLL is absent (e.g. non-Windows or unit-test environments)
/// so callers can fall back to ImageMagick.
/// </summary>
public static class NativeCodecInterop
{
    private const string DllName = "LimeNativeCodecs.dll";

    // Cached once if the native library cannot be loaded in this process.
    private static volatile bool _unavailable;

    /// <summary>
    /// Returns true when <paramref name="extension"/> is handled by <c>LimeNativeCodecs.dll</c> (<c>.exr</c> or <c>.dds</c>).
    /// </summary>
    public static bool IsSupportedExtension(ReadOnlySpan<char> extension) =>
        extension.Equals(".exr", StringComparison.OrdinalIgnoreCase) ||
        extension.Equals(".dds", StringComparison.OrdinalIgnoreCase);

    /// <summary>
    /// Returns true when <paramref name="path"/> has a supported <c>.exr</c> or <c>.dds</c> extension.
    /// </summary>
    public static bool IsSupportedPath(string? path) =>
        !string.IsNullOrEmpty(path) && IsSupportedExtension(Path.GetExtension(path.AsSpan()));

    /// <summary>
    /// Reads image dimensions for an EXR or DDS file via <c>LimeNativeCodecs.dll</c>.
    /// </summary>
    public static bool TryGetImageInfo(string path, out ImageSize size)
    {
        size = default;
        if (_unavailable || !OperatingSystem.IsWindows() || string.IsNullOrEmpty(path))
        {
            return false;
        }

        try
        {
            var result = LimeGetImageInfo(path, out var width, out var height);
            if (result == 0 && width > 0 && height > 0)
            {
                size = new ImageSize((uint)width, (uint)height);
                return true;
            }

            return false;
        }
        catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException)
        {
            _unavailable = true;
            return false;
        }
        catch
        {
            return false;
        }
    }

    /// <summary>
    /// Decodes an EXR or DDS file into a tightly-packed premultiplied BGRA8888 native buffer.
    /// When this returns <c>true</c>, the caller MUST release <paramref name="bgraPtr"/> via <see cref="FreeBuffer"/>.
    /// </summary>
    /// <param name="path">Full path to the EXR or DDS file.</param>
    /// <param name="maxExtent">Maximum width or height in pixels; pass <c>0</c> for full resolution.</param>
    public static bool TryDecode(string path, int maxExtent, out IntPtr bgraPtr, out int width, out int height)
    {
        bgraPtr = IntPtr.Zero;
        width = 0;
        height = 0;

        if (_unavailable || !OperatingSystem.IsWindows() || string.IsNullOrEmpty(path))
        {
            return false;
        }

        try
        {
            var result = LimeDecodeImage(path, maxExtent, out bgraPtr, out width, out height);
            if (result == 0 && bgraPtr != IntPtr.Zero && width > 0 && height > 0)
            {
                return true;
            }

            if (bgraPtr != IntPtr.Zero)
            {
                FreeBuffer(bgraPtr);
                bgraPtr = IntPtr.Zero;
            }

            width = 0;
            height = 0;
            return false;
        }
        catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException)
        {
            _unavailable = true;
            bgraPtr = IntPtr.Zero;
            width = 0;
            height = 0;
            return false;
        }
        catch
        {
            if (bgraPtr != IntPtr.Zero)
            {
                FreeBuffer(bgraPtr);
                bgraPtr = IntPtr.Zero;
            }

            width = 0;
            height = 0;
            return false;
        }
    }

    /// <summary>
    /// Releases a pixel buffer returned by <see cref="TryDecode"/>.
    /// </summary>
    public static void FreeBuffer(IntPtr ptr)
    {
        if (ptr == IntPtr.Zero || _unavailable)
        {
            return;
        }

        try
        {
            LimeFreeBuffer(ptr);
        }
        catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException)
        {
            _unavailable = true;
        }
    }

    [SuppressMessage("Interoperability", "SYSLIB1054", Justification = "Explicit Cdecl Unicode DllImport for NativeAOT-safe LimeNativeCodecs ABI.")]
    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
    private static extern int LimeGetImageInfo(string path, out int outWidth, out int outHeight);

    [SuppressMessage("Interoperability", "SYSLIB1054", Justification = "Explicit Cdecl Unicode DllImport for NativeAOT-safe LimeNativeCodecs ABI.")]
    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
    private static extern int LimeDecodeImage(string path, int maxExtent, out IntPtr outBgra, out int outWidth, out int outHeight);

    [SuppressMessage("Interoperability", "SYSLIB1054", Justification = "Explicit Cdecl DllImport for NativeAOT-safe LimeNativeCodecs ABI.")]
    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    private static extern void LimeFreeBuffer(IntPtr ptr);
}
