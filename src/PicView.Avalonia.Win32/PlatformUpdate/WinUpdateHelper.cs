using PicView.Core.Update;

namespace PicView.Avalonia.Win32.PlatformUpdate;

/// <summary>
///     Offline no-op Windows update handler (LimeView makes zero outbound network connections).
/// </summary>
public static class WinUpdateHelper
{
    public static Task HandleWindowsUpdate(UpdateInfo updateInfo, string tempPath) =>
        Task.CompletedTask;
}
