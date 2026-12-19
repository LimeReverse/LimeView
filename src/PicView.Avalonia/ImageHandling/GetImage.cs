using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using ImageMagick;
using PicView.Core.DebugTools;
using PicView.Core.FileHandling;
using PicView.Core.ImageDecoding;
using PicView.Core.ImageReading;
using PicView.Core.ViewModels;
using SkiaSharp;

namespace PicView.Avalonia.ImageHandling;

public static class GetImage
{
    /// <summary>
    /// Decodes a common format (JPEG, PNG, WebP, ...) with Skia.
    /// Skia reads the file itself through native, memory-mapped I/O and decodes straight into the
    /// <see cref="WriteableBitmap"/> framebuffer, so no managed buffers or extra pixel copies are made.
    /// </summary>
    public static Bitmap? GetSkBitmap(FileInfo fileInfo)
    {
        if (fileInfo is null)
        {
            DebugHelper.LogDebug(nameof(GetImage), nameof(GetSkBitmap), $"{nameof(fileInfo)} is null");
            return null;
        }

        using var codec = SKCodec.Create(fileInfo.FullName);
        if (codec is null)
        {
            // Skia could not open or recognize the file natively, let Avalonia try the stream
            return GetSkBitmapFromStream(fileInfo);
        }

        // A target color space makes Skia convert an embedded non-sRGB profile while decoding. Without one it copies
        // the values as they are, which is right for sRGB and untagged images and keeps them byte for byte
        var source = codec.Info.ColorSpace;
        var target = source is null || source.IsSrgb ? null : SKColorSpace.CreateSrgb();
        var info = new SKImageInfo(codec.Info.Width, codec.Info.Height, SKColorType.Bgra8888, SKAlphaType.Premul, target);
        if (info.Width <= 0 || info.Height <= 0)
        {
            return null;
        }

        var bitmap = new WriteableBitmap(new PixelSize(info.Width, info.Height), new Vector(96, 96),
            PixelFormat.Bgra8888, AlphaFormat.Premul);

        SKCodecResult result;
        using (var framebuffer = bitmap.Lock())
        {
            result = framebuffer.RowBytes == info.RowBytes
                ? codec.GetPixels(info, framebuffer.Address)
                : SKCodecResult.InvalidParameters;
        }

        // Truncated files still show what could be decoded, matching SKBitmap.Decode
        if (result is SKCodecResult.Success or SKCodecResult.IncompleteInput)
        {
            return bitmap;
        }

        bitmap.Dispose();
        DebugHelper.LogDebug(nameof(GetImage), nameof(GetSkBitmap), $"{fileInfo.FullName}: {result}");
        return GetSkBitmapFromStream(fileInfo);
    }

    private static Bitmap? GetSkBitmapFromStream(FileInfo fileInfo)
    {
        using var stream = FileStreamUtils.GetOptimizedFileStream(fileInfo);
        return new Bitmap(stream);
    }

    /// <summary>
    /// Decodes EXR or DDS via <c>LimeNativeCodecs.dll</c> directly into a premultiplied BGRA8888
    /// <see cref="WriteableBitmap"/>. Returns null if the native DLL is unavailable or cannot decode the file,
    /// allowing callers to fall back cleanly to ImageMagick.
    /// </summary>
    public static unsafe WriteableBitmap? TryGetNativeCodecBitmap(FileInfo fileInfo, int maxExtent = 0)
    {
        if (fileInfo is null || !NativeCodecInterop.IsSupportedPath(fileInfo.FullName))
        {
            return null;
        }

        var bgraPtr = IntPtr.Zero;
        try
        {
            if (!NativeCodecInterop.TryDecode(fileInfo.FullName, maxExtent, out bgraPtr, out var width, out var height))
            {
                return null;
            }

            var bitmap = new WriteableBitmap(
                new PixelSize(width, height),
                new Vector(96, 96),
                PixelFormat.Bgra8888,
                AlphaFormat.Premul);

            try
            {
                using var framebuffer = bitmap.Lock();
                var srcStride = checked((long)width * 4);
                var dstStride = (long)framebuffer.RowBytes;
                var srcBase = (byte*)bgraPtr;
                var dstBase = (byte*)framebuffer.Address;

                if (dstStride == srcStride)
                {
                    var totalBytes = checked(srcStride * height);
                    Buffer.MemoryCopy(srcBase, dstBase, totalBytes, totalBytes);
                }
                else
                {
                    var copyBytes = Math.Min(srcStride, dstStride);
                    for (var y = 0; y < height; y++)
                    {
                        Buffer.MemoryCopy(
                            srcBase + y * srcStride,
                            dstBase + y * dstStride,
                            dstStride,
                            copyBytes);
                    }
                }

                return bitmap;
            }
            catch
            {
                bitmap.Dispose();
                throw;
            }
        }
        catch (Exception e)
        {
            DebugHelper.LogDebug(nameof(GetImage), nameof(TryGetNativeCodecBitmap), e);
            return null;
        }
        finally
        {
            if (bgraPtr != IntPtr.Zero)
            {
                NativeCodecInterop.FreeBuffer(bgraPtr);
            }
        }
    }

    /// <summary>
    /// Decodes any format ImageMagick supports, applying the EXIF orientation and converting to sRGB.
    /// For EXR and DDS, tries <c>LimeNativeCodecs.dll</c> first and falls back to ImageMagick if unavailable.
    /// Falls back to Skia for common formats when ImageMagick cannot read the file.
    /// </summary>
    public static Bitmap? GetNonStandardBitmap(FileInfo fileInfo, MagickImage? magickImage = null)
    {
        if (fileInfo is not null && TryGetNativeCodecBitmap(fileInfo) is { } nativeBitmap)
        {
            return nativeBitmap;
        }

        var shouldDisposeMagickImage = magickImage is null;
        magickImage ??= new MagickImage();

        try
        {
            magickImage = MagickPerformanceReader.ReadMagickImageWithSpan(fileInfo, magickImage);
        }
        catch (Exception e)
        {
            magickImage.Dispose();
            DebugHelper.LogDebug(nameof(GetImage), nameof(GetNonStandardBitmap), e);
            return fileInfo.IsCommon() ? GetSkBitmap(fileInfo) : null;
        }

        return ToOrientedSrgbBitmap(magickImage, shouldDisposeMagickImage);
    }

    /// <summary>
    /// <see cref="GetNonStandardBitmap" /> wrapped for async callers; the decode itself is synchronous.
    /// </summary>
    public static ValueTask<Bitmap?> GetNonStandardBitmapAsync(FileInfo fileInfo, MagickImage? magickImage = null) =>
        ValueTask.FromResult(GetNonStandardBitmap(fileInfo, magickImage));

    /// <summary>
    /// Decodes a camera raw file. Raw images need to be loaded by file path, else only the embedded thumbnail
    /// is read. https://github.com/Ruben2776/PicView/issues/221
    /// </summary>
    public static Bitmap? GetRawBitmap(FileInfo fileInfo, MagickImage? magickImage)
    {
        var shouldDisposeMagickImage = magickImage is null;
        magickImage ??= new MagickImage();
        magickImage.Read(fileInfo);
        return ToOrientedSrgbBitmap(magickImage, shouldDisposeMagickImage);
    }

    /// <inheritdoc cref="GetRawBitmap" />
    public static async ValueTask<Bitmap?> GetRawBitmapAsync(FileInfo fileInfo, MagickImage? magickImage)
    {
        var shouldDisposeMagickImage = magickImage is null;
        magickImage ??= new MagickImage();
        await magickImage.ReadAsync(fileInfo).ConfigureAwait(false);
        return ToOrientedSrgbBitmap(magickImage, shouldDisposeMagickImage);
    }

    /// <summary>Decodes a file holding base64 image data.</summary>
    public static Bitmap? GetBase64Image(FileInfo fileInfo)
    {
        try
        {
            return GetBase64Image(File.ReadAllText(fileInfo.FullName));
        }
        catch (Exception e)
        {
            DebugHelper.LogDebug(nameof(GetImage), nameof(GetBase64Image), e);
            return null;
        }
    }

    /// <inheritdoc cref="GetBase64Image(FileInfo)" />
    public static async ValueTask<Bitmap?> GetBase64ImageAsync(FileInfo fileInfo, CancellationToken ct = default)
    {
        try
        {
            var base64String = await File.ReadAllTextAsync(fileInfo.FullName, ct).ConfigureAwait(false);
            return await GetBase64ImageAsync(base64String, ct).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            return null;
        }
        catch (Exception e)
        {
            DebugHelper.LogDebug(nameof(GetImage), nameof(GetBase64ImageAsync), e);
            return null;
        }
    }

    /// <summary>Decodes base64 image data.</summary>
    public static Bitmap? GetBase64Image(string base64String)
    {
        try
        {
            var base64Data = Convert.FromBase64String(base64String);
            using var magickImage = new MagickImage();
            magickImage.Quality = 100;
            magickImage.ColorSpace = ColorSpace.Transparent;

            var readSettings = new MagickReadSettings
            {
                Density = new Density(300, 300),
                BackgroundColor = MagickColors.Transparent
            };

            magickImage.Read(base64Data, readSettings);
            return ToOrientedSrgbBitmap(magickImage, dispose: false);
        }
        catch (Exception e)
        {
            DebugHelper.LogDebug(nameof(GetImage), nameof(GetBase64Image), e);
            return null;
        }
    }

    /// <summary>
    /// <see cref="GetBase64Image(string)" /> for async callers; the data is already in memory, so decoding is synchronous.
    /// </summary>
    public static ValueTask<Bitmap?> GetBase64ImageAsync(string base64String, CancellationToken ct = default) =>
        ValueTask.FromResult(ct.IsCancellationRequested ? null : GetBase64Image(base64String));

    /// <summary>Applies the EXIF orientation, converts to sRGB and copies the pixels into a bitmap.</summary>
    private static WriteableBitmap ToOrientedSrgbBitmap(MagickImage magickImage, bool dispose)
    {
        try
        {
            magickImage.AutoOrient();
            TransformToSrgbIfNeeded(magickImage);
            return MagickBitmapConverter.ToBgraWriteableBitmap(magickImage);
        }
        finally
        {
            if (dispose)
            {
                magickImage.Dispose();
            }
        }
    }

    public static MagickImage CreateAndPingMagickImage(FileInfo fileInfo)
    {
        var magickImage = new MagickImage();
        magickImage.Ping(fileInfo);
        return magickImage;
    }

    internal static void TransformToSrgbIfNeeded(MagickImage magickImage)
    {
        if (magickImage.GetColorProfile() is not null)
        {
            try
            {
                magickImage.TransformColorSpace(ColorProfiles.SRGB);
            }
            catch (Exception e)
            {
                DebugHelper.LogDebug(nameof(GetImage), nameof(TransformToSrgbIfNeeded), e);
            }

            return;
        }

        // OpenEXR / Radiance HDR store scene-linear light without an ICC profile.
        // Convert linear color spaces to sRGB so midtones are not crushed/dark when copied to BGRA8888.
        if (magickImage.Format is MagickFormat.Exr or MagickFormat.Hdr &&
            magickImage.ColorSpace is not (ColorSpace.sRGB or ColorSpace.Gray))
        {
            try
            {
                magickImage.ColorSpace = magickImage.ColorSpace is ColorSpace.LinearGray
                    ? ColorSpace.Gray
                    : ColorSpace.sRGB;
            }
            catch (Exception e)
            {
                DebugHelper.LogDebug(nameof(GetImage), nameof(TransformToSrgbIfNeeded), e);
            }
        }
    }
    
    public static WriteableBitmap? GetShellBitmap(string path, CoreViewModel core)
    {
        try
        {
            var platformService = core.PlatformService;

            var pixels = platformService.GetPixelsFromNativeImagingComponent(path, out var pixelWidth, out var pixelHeight);

            if (pixels is null || pixelWidth <= 0 || pixelHeight <= 0)
            {
                return null;
            }

            var pixelSize = new PixelSize(pixelWidth, pixelHeight);
            var bitmap = new WriteableBitmap(pixelSize, new Vector(96, 96),
                PixelFormat.Bgra8888, AlphaFormat.Premul);

            using var framebuffer = bitmap.Lock();
            Marshal.Copy(pixels, 0, framebuffer.Address,
                Math.Min(pixels.Length, framebuffer.RowBytes * pixelHeight));

            return bitmap;
        }
        catch (Exception e)
        {
            DebugHelper.LogDebug(nameof(GetImage), nameof(GetShellBitmap), e);
            return null;
        }
    }
}
