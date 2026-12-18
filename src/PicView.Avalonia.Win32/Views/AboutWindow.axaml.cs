using PicView.Avalonia.ColorManagement;
using PicView.Avalonia.CustomControls;
using PicView.Core.IPlatform;
using PicView.Core.Update;

namespace PicView.Avalonia.Win32.Views;

public partial class AboutWindow : GenericWindow, IPlatformSpecificUpdate
{
    public AboutWindow()
    {
        InitializeComponent();
        ThemeManager.ApplyBackdrop(this, AboutView);
    }

    public Task HandlePlatformUpdate(UpdateInfo updateInfo, string tempPath) => Task.CompletedTask;
}