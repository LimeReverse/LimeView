using Avalonia.Controls;
using PicView.Core.Config;

namespace PicView.Avalonia.Views.Main;

public partial class AboutView : UserControl
{
    public AboutView()
    {
        InitializeComponent();
        var version = VersionHelper.GetCurrentVersion();
        if (!string.IsNullOrWhiteSpace(version))
        {
            AppVersion.Text = $"Version {version}";
        }
    }
}
