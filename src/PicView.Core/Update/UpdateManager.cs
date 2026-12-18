using System.Text.Json.Serialization;
using PicView.Core.IPlatform;
using PicView.Core.ViewModels;

namespace PicView.Core.Update;

/// <summary>
///     JSON source generation for UpdateInfo deserialization
/// </summary>
[JsonSourceGenerationOptions(AllowTrailingCommas = true)]
[JsonSerializable(typeof(UpdateInfo))]
public partial class UpdateSourceGenerationContext : JsonSerializerContext;

/// <summary>
///     Offline no-op update manager (LimeView makes zero outbound network connections).
/// </summary>
public static class UpdateManager
{
#if DEBUG
#pragma warning disable MA0069
#pragma warning disable CA2211
    public static bool ForceUpdate = false;
#pragma warning restore CA2211
#pragma warning restore MA0069
#endif

    /// <summary>
    ///     Always returns false; online update checks are permanently disabled in LimeView.
    /// </summary>
    public static Task<bool> UpdateCurrentVersion(IPlatformSpecificUpdate platformUpdate) =>
        Task.FromResult(false);

    public static Task DownloadUpdateFile(CoreViewModel vm, string downloadUrl, string tempPath) =>
        Task.CompletedTask;
}
