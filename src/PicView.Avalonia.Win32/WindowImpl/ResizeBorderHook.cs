using Avalonia.Controls;
using PicView.Avalonia.CustomControls;
using PicView.Core.WindowsNT;

namespace PicView.Avalonia.Win32.WindowImpl;

/// <summary>
/// Ensures all 4 edges and all 4 corners of the custom-chrome <see cref="MainWindow"/> resize smoothly on Windows 11
/// (both when the UI bars are shown and when hidden with Alt+Z), without interfering with maximized/fullscreen states
/// or titlebar caption buttons.
/// </summary>
internal static class ResizeBorderHook
{
    private const uint WM_NCHITTEST = 0x0084;
    private const uint WM_SYSCOMMAND = 0x0112;
    private const long SC_SIZE = 0xF000;

    private const int HTLEFT = 10;
    private const int HTRIGHT = 11;
    private const int HTTOP = 12;
    private const int HTTOPLEFT = 13;
    private const int HTTOPRIGHT = 14;
    private const int HTBOTTOM = 15;
    private const int HTBOTTOMLEFT = 16;
    private const int HTBOTTOMRIGHT = 17;

    /// <summary>
    /// Attaches native Win32 border hit-testing to <paramref name="window"/>. Call on the UI thread.
    /// </summary>
    public static void Attach(MainWindow window)
    {
        Win32Properties.AddWndProcHookCallback(window,
            (IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam, ref bool handled) =>
            {
                if (msg is WM_SYSCOMMAND)
                {
                    if ((wParam.ToInt64() & 0xFFF0) == SC_SIZE && !window.IsChangingWindowState)
                    {
                        // If AutoFit was ever enabled, lift its MaxWidth/MaxHeight before Windows starts sizing
                        window.WindowModeSwitcher.ResizedByHand();
                    }

                    return IntPtr.Zero;
                }

                if (msg is not WM_NCHITTEST)
                {
                    return IntPtr.Zero;
                }

                if (!window.CanResize || window.WindowState is not WindowState.Normal)
                {
                    return IntPtr.Zero;
                }

                if (!NativeMethods.GetWindowRect(hWnd, out var rect))
                {
                    return IntPtr.Zero;
                }

                var lp = lParam.ToInt64();
                var x = unchecked((short)(lp & 0xFFFF));
                var y = unchecked((short)((lp >> 16) & 0xFFFF));

                if (x < rect.Left || x >= rect.Right || y < rect.Top || y >= rect.Bottom)
                {
                    return IntPtr.Zero;
                }

                var scale = window.RenderScaling > 0 ? window.RenderScaling : 1.0;
                var edge = Math.Max(6, (int)Math.Round(6 * scale));
                var topEdge = Math.Max(5, (int)Math.Round(5 * scale));
                var corner = Math.Max(10, (int)Math.Round(10 * scale));

                var dLeft = x - rect.Left;
                var dRight = rect.Right - 1 - x;
                var dTop = y - rect.Top;
                var dBottom = rect.Bottom - 1 - y;

                int ht;
                if ((dLeft < corner && dTop < topEdge) || (dLeft < edge && dTop < corner))
                {
                    ht = HTTOPLEFT;
                }
                else if ((dRight < corner && dTop < topEdge) || (dRight < edge && dTop < corner))
                {
                    ht = HTTOPRIGHT;
                }
                else if ((dLeft < corner && dBottom < edge) || (dLeft < edge && dBottom < corner))
                {
                    ht = HTBOTTOMLEFT;
                }
                else if ((dRight < corner && dBottom < edge) || (dRight < edge && dBottom < corner))
                {
                    ht = HTBOTTOMRIGHT;
                }
                else if (dLeft < edge)
                {
                    ht = HTLEFT;
                }
                else if (dRight < edge)
                {
                    ht = HTRIGHT;
                }
                else if (dTop < topEdge)
                {
                    ht = HTTOP;
                }
                else if (dBottom < edge)
                {
                    ht = HTBOTTOM;
                }
                else
                {
                    return IntPtr.Zero;
                }

                handled = true;
                return (IntPtr)ht;
            });
    }
}
