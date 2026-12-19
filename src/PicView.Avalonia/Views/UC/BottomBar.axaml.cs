using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Media;
using Avalonia.Threading;
using PicView.Avalonia.CustomControls;
using PicView.Avalonia.DragAndDrop;
using PicView.Avalonia.UI;
using PicView.Avalonia.WindowBehavior;
using PicView.Core.DebugTools;
using PicView.Core.Sizing;
using PicView.Core.ViewModels;
using R3;
using CompositeDisposable = R3.CompositeDisposable;

namespace PicView.Avalonia.Views.UC;

public partial class BottomBar : UserControl, IDisposable
{
    private readonly IDisposable _sizingWhenShown;
    private CompositeDisposable? _viewSubscriptions;
    private bool _handlersAttached;
    private bool _isDisposed;

    public BottomBar()
    {
        InitializeComponent();

        Loaded += OnLoaded;
        // Shown again, the bar sizes its buttons for the width the window has now (ADR-0021); a resize does the rest
        _sizingWhenShown = this.GetObservable(IsVisibleProperty).ToObservable().Subscribe(shown =>
        {
            if (shown && TopLevel.GetTopLevel(this) is { } top)
            {
                ResponsiveNavigationBtnSize(top.Bounds.Width);
            }
        });

        if (OperatingSystem.IsMacOS())
        {
            ResizeGrip.Margin = new Thickness(0, 0, 9, 8);
        }
    }

    protected override void OnDataContextChanged(EventArgs e)
    {
        base.OnDataContextChanged(e);
        BindViewModel();
    }

    private void OnLoaded(object? sender, RoutedEventArgs e)
    {
        if (!_handlersAttached)
        {
            _handlersAttached = true;
            PointerPressed += OnPointerPressed;
            PointerExited += OnPointerExited;

            PreviousButton.Click += OnPreviousButtonClick;
            NextButton.Click += OnNextButtonClick;
            RotateRightButton.Click += OnRotateRightButtonClick;
            ResetZoomButton.Click += OnResetZoomButtonClick;
        }

        BindViewModel();
        if (TopLevel.GetTopLevel(this) is { Bounds.Width: > 0 } top)
        {
            ResponsiveNavigationBtnSize(top.Bounds.Width);
        }

        if (Settings.Theme.GlassTheme)
        {
            ApplyGlassTheme();
        }
    }

    private void BindViewModel()
    {
        _viewSubscriptions?.Dispose();
        _viewSubscriptions = null;

        if (_isDisposed || DataContext is not MainWindowViewModel vm)
        {
            return;
        }

        var subscriptions = new CompositeDisposable();

        vm.WindowSettings.IsTopMost
            .Subscribe(isTopMost => Dispatcher.UIThread.Post(() => UpdatePinButtonState(isTopMost)),
                DebugHelper.LogError(nameof(BottomBar), nameof(UpdatePinButtonState)))
            .AddTo(subscriptions);

        vm.WindowTabs.ActiveTab
            .Select(tab => tab is null
                ? Observable.Empty<TabViewModel>()
                : Observable.Merge(
                    Observable.Return(Unit.Default),
                    tab.Shown.AsUnitObservable(),
                    tab.Zoom.Level.AsUnitObservable(),
                    tab.NavigationIndex.AsObservable().AsUnitObservable(),
                    tab.MaxIndex.AsObservable().AsUnitObservable())
                    .Select(_ => tab))
            .Switch()
            .Subscribe(tab => Dispatcher.UIThread.Post(() => UpdateStatusReadout(tab)),
                DebugHelper.LogError(nameof(BottomBar), nameof(UpdateStatusReadout)))
            .AddTo(subscriptions);

        _viewSubscriptions = subscriptions;
    }

    private void UpdatePinButtonState(bool isTopMost)
    {
        PinButton.Classes.Set("active", isTopMost);

        var iconKey = isTopMost ? "UnPinImage" : "PinImage";
        if (Application.Current is { } app &&
            app.TryGetResource(iconKey, app.ActualThemeVariant, out var resource) &&
            resource is DrawingImage icon)
        {
            PinButton.Icon = icon;
        }
    }

    private void UpdateStatusReadout(TabViewModel tab)
    {
        var model = tab.Model;
        if (model.Image is null && model.FileInfo is null)
        {
            StatusReadoutText.Text = string.Empty;
            return;
        }

        var parts = new List<string>(3);
        var count = tab.MaxIndex.CurrentValue;
        if (count > 0)
        {
            parts.Add($"{tab.NavigationIndex.CurrentValue + 1} / {count}");
        }

        if (model.PixelWidth > 0 && model.PixelHeight > 0)
        {
            parts.Add($"{model.PixelWidth} × {model.PixelHeight}");
        }

        parts.Add($"{tab.Zoom.Level.CurrentValue}%");
        StatusReadoutText.Text = string.Join("  •  ", parts);
    }

    private void OnPointerPressed(object? sender, PointerPressedEventArgs e) => MoveWindow(e);

    private void OnPointerExited(object? sender, PointerEventArgs e)
    {
        if (TopLevel.GetTopLevel(this) is not MainWindow mainWindow)
        {
            return;
        }

        DragAndDropManager.RemoveDragDropView(mainWindow);
    }

    private void OnPreviousButtonClick(object? sender, RoutedEventArgs e)
    {
        if (DataContext is not MainWindowViewModel vm)
        {
            return;
        }

        vm.ClickedButton = ClickedButton.BottomBarPrevious;
        vm.TopTitlebarViewModel.CloseDropDownMenu();
        UIHelper.SetButtonInterval(PreviousButton);
    }

    private void OnNextButtonClick(object? sender, RoutedEventArgs e)
    {
        if (DataContext is not MainWindowViewModel vm)
        {
            return;
        }

        vm.ClickedButton = ClickedButton.BottomBarNext;
        vm.TopTitlebarViewModel.CloseDropDownMenu();
        UIHelper.SetButtonInterval(NextButton);
    }

    private void OnRotateRightButtonClick(object? sender, RoutedEventArgs e)
    {
        if (DataContext is not MainWindowViewModel vm)
        {
            return;
        }

        vm.TopTitlebarViewModel.CloseDropDownMenu();
        vm.ClickedButton = ClickedButton.BottomBarRotateRight;
    }

    private void OnResetZoomButtonClick(object? sender, RoutedEventArgs e)
    {
        if (DataContext is MainWindowViewModel vm)
        {
            vm.TopTitlebarViewModel.CloseDropDownMenu();
        }
    }

    private void ApplyGlassTheme()
    {
        if (Application.Current is null ||
            !Application.Current.TryGetResource("SecondaryTextColor",
                Application.Current.RequestedThemeVariant, out var textColor) ||
            textColor is not Color color)
        {
            return;
        }

        MainBottomBorder.Background = Brushes.Transparent;
        MainBottomBorder.BorderThickness = new Thickness(0);

        var brush = new SolidColorBrush(color);
        PreviousButton.Foreground = brush;
        NextButton.Foreground = brush;
        RotateRightButton.Foreground = brush;
        ResetZoomButton.Foreground = brush;
        PinButton.Foreground = brush;
        FullscreenButton.Foreground = brush;
        SettingsMenuButton.Foreground = brush;
        MoreButton.Foreground = brush;
        StatusReadoutText.Foreground = brush;
    }

    private void MoveWindow(PointerPressedEventArgs e)
    {
        if (VisualRoot is null)
        {
            return;
        }

        if (e.GetCurrentPoint(this).Properties.IsRightButtonPressed)
        {
            return;
        }

        if (DataContext is not MainWindowViewModel vm)
        {
            return;
        }

        vm.TopTitlebarViewModel.CloseDropDownMenu();

        if (TopLevel.GetTopLevel(this) is MainWindow mainWindow)
        {
            WindowFunctions.WindowDragAndDoubleClickBehavior(mainWindow, e);
        }
    }

    public void ResponsiveNavigationBtnSize(double width)
    {
        // Every button is set from the width alone, so the layout does not depend on the width it came from
        var showsResetAndRotate = width >= SizeDefaults.SearchResetAndRotateBtnBp;
        ResetZoomButton.IsVisible = RotateLeftButton.IsVisible = showsResetAndRotate;

        PreviousButton.Width = NextButton.Width = width switch
        {
            >= SizeDefaults.FullBtnBp => 80,
            >= SizeDefaults.SearchResetAndRotateBtnBp => 65,
            > SizeDefaults.SmallNavBtnBp => 60,
            _ => 50
        };
    }

    public void Dispose()
    {
        _isDisposed = true;
        Loaded -= OnLoaded;
        if (_handlersAttached)
        {
            PointerPressed -= OnPointerPressed;
            PointerExited -= OnPointerExited;

            PreviousButton.Click -= OnPreviousButtonClick;
            NextButton.Click -= OnNextButtonClick;
            RotateRightButton.Click -= OnRotateRightButtonClick;
            ResetZoomButton.Click -= OnResetZoomButtonClick;
            _handlersAttached = false;
        }

        _viewSubscriptions?.Dispose();
        _viewSubscriptions = null;
        _sizingWhenShown.Dispose();

        GC.SuppressFinalize(this);
    }
}
