using System.Runtime.InteropServices;

namespace HacBrewPackLz;

internal readonly record struct Rgb(byte R, byte G, byte B)
{
    public static Rgb Hex(uint value) => new((byte)(value >> 16), (byte)(value >> 8), (byte)value);
    public uint Gdi => (uint)(R | (G << 8) | (B << 16));
    public uint Argb => 0xFF000000u | ((uint)R << 16) | ((uint)G << 8) | B;
}

internal readonly record struct Rect(int X, int Y, int W, int H)
{
    public int Right => X + W;
    public int Bottom => Y + H;
    public bool Contains(int x, int y) => x >= X && y >= Y && x < Right && y < Bottom;
    public Rect Inset(int dx, int dy) => new(X + dx, Y + dy, W - 2 * dx, H - 2 * dy);
    public Rect Inset(int d) => Inset(d, d);
}

internal readonly record struct Font(int Size, string Family = "Segoe UI");

internal static class Fonts
{
    public const string Semibold = "Segoe UI Semibold";
    public const string IconFamily = "Segoe MDL2 Assets";

    public static readonly Font Body = new(14);
    public static readonly Font Strong = new(14, Semibold);
    public static readonly Font Small = new(12);
    public static readonly Font Heading = new(16, Semibold);
    public static readonly Font Title = new(20, Semibold);
    public static readonly Font Hero = new(18, Semibold);

    public static Font Icon(int size) => new(size, IconFamily);
}

/// <summary>Glyphs from Segoe MDL2 Assets, which every Windows 10 and 11 has.</summary>
internal static class Glyph
{
    public const char Add = '';
    public const char Folder = '';
    public const char FolderOpen = '';
    public const char Search = '';
    public const char Settings = '';
    public const char More = '';
    public const char Close = '';
    public const char Check = '';
    public const char Warning = '';
    public const char Info = '';
    public const char Download = '';
    public const char ChevronDown = '';
    public const char Stop = '';
    public const char Document = '';
}

internal sealed record Palette(
    Rgb Background, Rgb Surface, Rgb Hover, Rgb Pressed, Rgb Border, Rgb StrongBorder,
    Rgb Text, Rgb SubText, Rgb Faint, Rgb Accent, Rgb AccentHover, Rgb AccentPressed, Rgb OnAccent,
    Rgb Good, Rgb Warn, Rgb Bad, Rgb WarnSurface);

/// <summary>Follows the light or dark choice in Windows settings.</summary>
internal static class Theme
{
    private static readonly Palette Light = new(
        Rgb.Hex(0xF5F6F7), Rgb.Hex(0xFFFFFF), Rgb.Hex(0xF0F1F3), Rgb.Hex(0xE5E7EA), Rgb.Hex(0xE1E3E6), Rgb.Hex(0xC4C8CD),
        Rgb.Hex(0x1B1D20), Rgb.Hex(0x5C6167), Rgb.Hex(0x8D9299), Rgb.Hex(0x0B7285), Rgb.Hex(0x0C8599), Rgb.Hex(0x095C6B), Rgb.Hex(0xFFFFFF),
        Rgb.Hex(0x1F7A3A), Rgb.Hex(0x9A6700), Rgb.Hex(0xC62828), Rgb.Hex(0xFFF6E0));

    private static readonly Palette Dark = new(
        Rgb.Hex(0x1C1D20), Rgb.Hex(0x26282C), Rgb.Hex(0x2E3035), Rgb.Hex(0x36393E), Rgb.Hex(0x35383D), Rgb.Hex(0x50545B),
        Rgb.Hex(0xECEDEF), Rgb.Hex(0xA4A8AF), Rgb.Hex(0x70747B), Rgb.Hex(0x3FB8C6), Rgb.Hex(0x58C5D2), Rgb.Hex(0x31A3B1), Rgb.Hex(0x0A2226),
        Rgb.Hex(0x6DCB8C), Rgb.Hex(0xE3B566), Rgb.Hex(0xEF7F79), Rgb.Hex(0x36301F));

    public static bool IsDark { get; private set; }
    public static Palette P { get; private set; } = Light;

    public static void Refresh()
    {
        int light = 1;
        int size = sizeof(int);
        int error = Win32.RegGetValueW(Win32.HKEY_CURRENT_USER, @"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize",
            "AppsUseLightTheme", Win32.RRF_RT_REG_DWORD, IntPtr.Zero, out light, ref size);
        string? forced = Environment.GetEnvironmentVariable("HACBREWPACKLZ_GUI_THEME");
        IsDark = forced is not null ? forced == "dark" : error == 0 && light == 0;
        P = IsDark ? Dark : Light;
    }
}

[Flags]
internal enum TextFlags : uint
{
    Left = 0,
    Center = 1,
    Right = 2,
    VCenter = 4,
    Bottom = 8,
    WordBreak = 0x10,
    SingleLine = 0x20,
    NoPrefix = 0x800,
    EditControl = 0x2000,
    PathEllipsis = 0x4000,
    EndEllipsis = 0x8000,
    WordEllipsis = 0x40000,

    Line = SingleLine | VCenter | EndEllipsis | NoPrefix,
    Path = SingleLine | VCenter | PathEllipsis | NoPrefix,
    Wrapped = WordBreak | EditControl | WordEllipsis | NoPrefix,
}

/// <summary>Drawing onto a window's back buffer. Shapes use GDI+ for smooth corners, and text uses GDI for ClearType.</summary>
internal sealed class Gfx : IDisposable
{
    private const int SmoothingAntiAlias = 4;
    private const int PixelOffsetHalf = 4;
    private const int UnitPixel = 2;
    private const int FillModeWinding = 1;

    private static readonly Dictionary<uint, IntPtr> Brushes = [];
    private static readonly Dictionary<(Font font, int dpi), IntPtr> FontHandles = [];

    private readonly IntPtr _dc;
    private readonly IntPtr _graphics;

    public int Dpi { get; }

    public Gfx(IntPtr dc, int dpi)
    {
        _dc = dc;
        Dpi = dpi;
        Win32.GdipCreateFromHDC(dc, out _graphics);
        Win32.GdipSetSmoothingMode(_graphics, SmoothingAntiAlias);
        Win32.GdipSetPixelOffsetMode(_graphics, PixelOffsetHalf);
        Win32.SetBkMode(dc, Win32.TRANSPARENT);
    }

    public void Dispose() => Win32.GdipDeleteGraphics(_graphics);

    public int S(int value) => value * Dpi / 96;

    public static IntPtr FontHandle(Font font, int dpi)
    {
        if (!FontHandles.TryGetValue((font, dpi), out var handle))
        {
            const uint DefaultCharset = 1;
            const uint ClearTypeQuality = 5;
            handle = Win32.CreateFontW(-(font.Size * dpi / 96), 0, 0, 0, 400, 0, 0, 0, DefaultCharset, 0, 0, ClearTypeQuality, 0, font.Family);
            FontHandles[(font, dpi)] = handle;
        }
        return handle;
    }

    public static IntPtr Brush(Rgb color)
    {
        if (!Brushes.TryGetValue(color.Gdi, out var brush))
        {
            brush = Win32.CreateSolidBrush(color.Gdi);
            Brushes[color.Gdi] = brush;
        }
        return brush;
    }

    public void Fill(Rect r, Rgb color)
    {
        var rect = new RECT { Left = r.X, Top = r.Y, Right = r.Right, Bottom = r.Bottom };
        Win32.FillRect(_dc, ref rect, Brush(color));
    }

    public void FillRound(Rect r, float radius, Rgb color)
    {
        var path = RoundPath(r.X, r.Y, r.W, r.H, radius);
        Win32.GdipCreateSolidFill(color.Argb, out var brush);
        Win32.GdipFillPath(_graphics, brush, path);
        Win32.GdipDeleteBrush(brush);
        Win32.GdipDeletePath(path);
    }

    public void StrokeRound(Rect r, float radius, Rgb color, float width = 1)
    {
        float inset = width / 2;
        var path = RoundPath(r.X + inset, r.Y + inset, r.W - width, r.H - width, radius);
        Win32.GdipCreatePen1(color.Argb, width, UnitPixel, out var pen);
        Win32.GdipDrawPath(_graphics, pen, path);
        Win32.GdipDeletePen(pen);
        Win32.GdipDeletePath(path);
    }

    public void FillCircle(float x, float y, float diameter, Rgb color)
    {
        Win32.GdipCreateSolidFill(color.Argb, out var brush);
        Win32.GdipFillEllipse(_graphics, brush, x, y, diameter, diameter);
        Win32.GdipDeleteBrush(brush);
    }

    public void Text(string text, Rect r, Font font, Rgb color, TextFlags flags = TextFlags.Line)
    {
        if (text.Length == 0)
            return;
        Win32.GdipFlush(_graphics, 0);
        var old = Win32.SelectObject(_dc, FontHandle(font, Dpi));
        Win32.SetTextColor(_dc, color.Gdi);
        var rect = new RECT { Left = r.X, Top = r.Y, Right = r.Right, Bottom = r.Bottom };
        Win32.DrawTextW(_dc, text, text.Length, ref rect, (uint)flags);
        Win32.SelectObject(_dc, old);
    }

    public void Icon(char glyph, Rect r, int size, Rgb color) =>
        Text(glyph.ToString(), r, Fonts.Icon(size), color, TextFlags.SingleLine | TextFlags.Center | TextFlags.VCenter | TextFlags.NoPrefix);

    public void Image(Picture picture, Rect r)
    {
        const int HighQualityBicubic = 7;
        Win32.GdipSetInterpolationMode(_graphics, HighQualityBicubic);
        Win32.GdipDrawImageRectI(_graphics, picture.Handle, r.X, r.Y, r.W, r.H);
    }

    public void Clip(Rect r)
    {
        Win32.GdipFlush(_graphics, 0);
        Win32.IntersectClipRect(_dc, r.X, r.Y, r.Right, r.Bottom);
        Win32.GdipSetClipRectI(_graphics, r.X, r.Y, r.W, r.H, 0);
    }

    public void ResetClip()
    {
        Win32.GdipFlush(_graphics, 0);
        Win32.SelectClipRgn(_dc, IntPtr.Zero);
        Win32.GdipResetClip(_graphics);
    }

    private static IntPtr RoundPath(float x, float y, float w, float h, float radius)
    {
        float d = Math.Min(radius * 2, Math.Min(w, h));
        Win32.GdipCreatePath(FillModeWinding, out var path);
        Win32.GdipAddPathArc(path, x, y, d, d, 180, 90);
        Win32.GdipAddPathArc(path, x + w - d, y, d, d, 270, 90);
        Win32.GdipAddPathArc(path, x + w - d, y + h - d, d, d, 0, 90);
        Win32.GdipAddPathArc(path, x, y + h - d, d, d, 90, 90);
        Win32.GdipClosePathFigure(path);
        return path;
    }
}

/// <summary>A window and its window procedure. Everything that can go wrong in a message ends up in one place.</summary>
internal abstract unsafe class NativeWindow
{
    private const string ClassName = "hacBrewPackLZ.Window";
    private const string PopupClassName = "hacBrewPackLZ.Popup";

    private static readonly Dictionary<IntPtr, NativeWindow> Live = [];
    private static bool s_registered;
    [ThreadStatic] private static NativeWindow? t_creating;

    public IntPtr Handle { get; private set; }

    protected void CreateNative(string title, uint style, uint exStyle, IntPtr owner, bool popup)
    {
        Register();
        t_creating = this;
        Win32.CreateWindowExW(exStyle, popup ? PopupClassName : ClassName, title, style,
            Win32.CW_USEDEFAULT, Win32.CW_USEDEFAULT, Win32.CW_USEDEFAULT, Win32.CW_USEDEFAULT, owner, IntPtr.Zero, Win32.GetModuleHandleW(null), IntPtr.Zero);
        t_creating = null;
        if (Handle == IntPtr.Zero)
            throw new InvalidOperationException($"Couldn't create a window (error {Marshal.GetLastWin32Error()})");
    }

    protected abstract IntPtr OnMessage(uint message, IntPtr wParam, IntPtr lParam);

    private static void Register()
    {
        if (s_registered)
            return;
        s_registered = true;

        var instance = Win32.GetModuleHandleW(null);
        var large = Win32.LoadImageW(instance, Win32.AppIconResource, Win32.IMAGE_ICON, Win32.GetSystemMetricsForDpi(Win32.SM_CXICON, 96), Win32.GetSystemMetricsForDpi(Win32.SM_CXICON, 96), 0);
        var small = Win32.LoadImageW(instance, Win32.AppIconResource, Win32.IMAGE_ICON, Win32.GetSystemMetricsForDpi(Win32.SM_CXSMICON, 96), Win32.GetSystemMetricsForDpi(Win32.SM_CXSMICON, 96), 0);
        foreach (var (name, style) in new[] { (ClassName, Win32.CS_DBLCLKS), (PopupClassName, Win32.CS_DBLCLKS | Win32.CS_DROPSHADOW) })
        {
            fixed (char* classNameChars = name)
            {
                var windowClass = new WNDCLASSEXW
                {
                    Size = (uint)sizeof(WNDCLASSEXW),
                    Style = style,
                    WindowProc = (IntPtr)(delegate* unmanaged<IntPtr, uint, IntPtr, IntPtr, IntPtr>)&WindowProc,
                    Instance = instance,
                    Icon = large,
                    SmallIcon = small,
                    Cursor = Win32.LoadCursorW(IntPtr.Zero, Win32.IDC_ARROW),
                    ClassName = (IntPtr)classNameChars,
                };
                if (Win32.RegisterClassExW(ref windowClass) == 0)
                    throw new InvalidOperationException($"Couldn't register a window class (error {Marshal.GetLastWin32Error()})");
            }
        }
    }

    [UnmanagedCallersOnly]
    private static IntPtr WindowProc(IntPtr window, uint message, IntPtr wParam, IntPtr lParam)
    {
        try
        {
            if (!Live.TryGetValue(window, out var target))
            {
                target = t_creating;
                if (target is null)
                    return Win32.DefWindowProcW(window, message, wParam, lParam);
                target.Handle = window;
                Live[window] = target;
            }
            var result = target.OnMessage(message, wParam, lParam);
            if (message == Win32.WM_NCDESTROY)
                Live.Remove(window);
            return result;
        }
        catch (Exception e)
        {
            GuiProgram.Fatal(e);
            return IntPtr.Zero;
        }
    }
}

/// <summary>Something drawn in a window that can take the mouse and keyboard.</summary>
internal abstract class Widget
{
    private Rect _bounds;
    private bool _visible = true;

    public AppWindow Window { get; set; } = null!;
    public bool Enabled { get; set; } = true;

    public bool Visible
    {
        get => _visible;
        set
        {
            if (_visible == value)
                return;
            _visible = value;
            VisibilityChanged();
        }
    }

    /// <summary>Set for widgets in a scrolled area, which only show and respond inside it.</summary>
    public Rect? ClipTo { get; set; }

    public Rect Bounds
    {
        get => _bounds;
        set
        {
            _bounds = value;
            BoundsChanged();
        }
    }

    public virtual bool CanFocus => false;
    public bool IsFocused => Window.Focused == this;
    public bool IsHovered => Window.Hovered == this;
    public bool IsPressed => Window.Captured == this;
    public int S(int value) => Window.S(value);

    public abstract void Paint(Gfx g);

    public virtual void Attached() { }
    public virtual void BoundsChanged() { }
    public virtual void VisibilityChanged() { }
    public virtual void MouseDown(int x, int y) { }
    public virtual void MouseUp(int x, int y) { }
    public virtual void MouseMove(int x, int y) { }
    public virtual void MouseLeave() { }
    public virtual void DoubleClick(int x, int y) { }
    public virtual bool Wheel(int delta) => false;
    public virtual bool KeyDown(int key) => false;
    public virtual void Focus() { }
    public virtual void Blur() { }
    public virtual void DpiChanged() { }
    public virtual void Destroyed() { }

    public bool Hit(int x, int y) => Visible && Enabled && Bounds.Contains(x, y) && (ClipTo is not { } clip || clip.Contains(x, y));
}

/// <summary>A window drawn with widgets on a back buffer, so nothing flickers.</summary>
internal abstract class AppWindow : NativeWindow
{
    private readonly List<Widget> _widgets = [];
    private IntPtr _bufferDc;
    private IntPtr _bufferBitmap;
    private IntPtr _bufferOld;
    private int _bufferWidth;
    private int _bufferHeight;
    private bool _trackingLeave;
    private AppWindow? _modalOwner;

    public int Dpi { get; private set; } = 96;
    public int ClientWidth { get; private set; }
    public int ClientHeight { get; private set; }
    public Widget? Hovered { get; private set; }
    public Widget? Captured { get; private set; }
    public Widget? Focused { get; private set; }
    public bool KeyboardCues { get; set; }
    public bool IsClosed { get; private set; }

    public int S(int value) => value * Dpi / 96;

    protected abstract void Layout(int width, int height);
    protected abstract void PaintWindow(Gfx g);
    protected virtual (int width, int height) MinimumSize => (480, 320);
    protected virtual bool OnClosing() => true;
    protected virtual void OnClosed() { }
    protected virtual bool OnKey(int key) => false;
    protected virtual void OnMessageFromWorker() { }
    protected virtual void OnThemeChanged() { }
    protected virtual void OnFocusLost() { }

    public T Add<T>(T widget) where T : Widget
    {
        widget.Window = this;
        _widgets.Add(widget);
        widget.Attached();
        return widget;
    }

    public void Remove(Widget widget)
    {
        if (Focused == widget)
            Focused = null;
        if (Hovered == widget)
            Hovered = null;
        if (Captured == widget)
            Captured = null;
        widget.Destroyed();
        _widgets.Remove(widget);
    }

    public void Invalidate() => Win32.InvalidateRect(Handle, IntPtr.Zero, false);

    public void Relayout()
    {
        Layout(ClientWidth, ClientHeight);
        Invalidate();
    }

    /// <summary>Asks a window for its first size, in sizes for 96 DPI, on the screen the owner is on.</summary>
    protected void CreateTopLevel(string title, int width, int height, AppWindow? owner)
    {
        CreateNative(title, Win32.WS_OVERLAPPEDWINDOW | Win32.WS_CLIPCHILDREN, 0, owner?.Handle ?? IntPtr.Zero, popup: false);
        Dpi = CurrentDpi();
        ApplyTitleBarTheme();
        CenterOn(owner, S(width), S(height));
    }

    protected void CreatePopup(AppWindow owner)
    {
        CreateNative("", Win32.WS_POPUP | Win32.WS_CLIPCHILDREN, Win32.WS_EX_TOOLWINDOW, owner.Handle, popup: true);
        Dpi = owner.Dpi;
        int corners = Win32.CornerRoundSmall;
        Win32.DwmSetWindowAttribute(Handle, Win32.DWMWA_WINDOW_CORNER_PREFERENCE, ref corners, sizeof(int));
    }

    /// <summary>Keeps the owner from being used until this window closes, without a second message loop.</summary>
    public void ShowModalOver(AppWindow owner)
    {
        _modalOwner = owner;
        Win32.EnableWindow(owner.Handle, false);
        Show();
    }

    public void Show()
    {
        Win32.ShowWindow(Handle, Win32.SW_SHOW);
        Win32.SetForegroundWindow(Handle);
    }

    public void Close() => Win32.PostMessageW(Handle, Win32.WM_CLOSE, IntPtr.Zero, IntPtr.Zero);

    public void SetFocusTo(Widget? widget)
    {
        if (widget is TextField field)
        {
            Win32.SetFocus(field.Edit);
            return;
        }
        Win32.SetFocus(Handle);
        ChangeFocus(widget);
    }

    public void ChangeFocus(Widget? widget)
    {
        if (Focused == widget)
            return;
        var old = Focused;
        Focused = widget;
        old?.Blur();
        widget?.Focus();
        Invalidate();
    }

    /// <summary>How tall text comes out when wrapped to this width.</summary>
    public int TextHeight(string text, Font font, int width)
    {
        var dc = Win32.GetDC(Handle);
        var old = Win32.SelectObject(dc, Gfx.FontHandle(font, Dpi));
        var rect = new RECT { Right = width };
        Win32.DrawTextW(dc, text, text.Length, ref rect, Win32.DT_CALCRECT | (uint)(TextFlags.WordBreak | TextFlags.EditControl | TextFlags.NoPrefix));
        Win32.SelectObject(dc, old);
        Win32.ReleaseDC(Handle, dc);
        return rect.Bottom;
    }

    public int TextWidth(string text, Font font)
    {
        var dc = Win32.GetDC(Handle);
        var old = Win32.SelectObject(dc, Gfx.FontHandle(font, Dpi));
        Win32.GetTextExtentPoint32W(dc, text, text.Length, out var size);
        Win32.SelectObject(dc, old);
        Win32.ReleaseDC(Handle, dc);
        return size.Width;
    }

    public void PostFromWorker() => Win32.PostMessageW(Handle, Win32.WM_APP + 1, IntPtr.Zero, IntPtr.Zero);

    protected override IntPtr OnMessage(uint message, IntPtr wParam, IntPtr lParam)
    {
        switch (message)
        {
            case Win32.WM_ERASEBKGND:
                return 1;
            case Win32.WM_PAINT:
                Paint();
                return 0;
            case Win32.WM_SIZE:
                ClientWidth = Win32.Low(lParam) & 0xFFFF;
                ClientHeight = Win32.High(lParam) & 0xFFFF;
                if (ClientWidth > 0 && ClientHeight > 0)
                    Layout(ClientWidth, ClientHeight);
                Invalidate();
                return 0;
            case Win32.WM_GETMINMAXINFO:
                SetMinimumSize(lParam);
                return 0;
            case Win32.WM_DPICHANGED:
                HandleDpiChange(wParam, lParam);
                return 0;
            case Win32.WM_LBUTTONDOWN:
                HandleMouseDown(Win32.Low(lParam), Win32.High(lParam));
                return 0;
            case Win32.WM_LBUTTONDBLCLK:
                HandleDoubleClick(Win32.Low(lParam), Win32.High(lParam));
                return 0;
            case Win32.WM_LBUTTONUP:
                HandleMouseUp(Win32.Low(lParam), Win32.High(lParam));
                return 0;
            case Win32.WM_MOUSEMOVE:
                HandleMouseMove(Win32.Low(lParam), Win32.High(lParam));
                return 0;
            case Win32.WM_MOUSELEAVE:
                _trackingLeave = false;
                SetHovered(null);
                return 0;
            case Win32.WM_CAPTURECHANGED:
                Captured = null;
                Invalidate();
                return 0;
            case Win32.WM_MOUSEWHEEL:
                HandleWheel(wParam, lParam);
                return 0;
            case Win32.WM_KEYDOWN:
                HandleKey((int)wParam);
                return 0;
            case Win32.WM_SETTINGCHANGE:
                Theme.Refresh();
                ApplyTitleBarTheme();
                OnThemeChanged();
                Invalidate();
                return Win32.DefWindowProcW(Handle, message, wParam, lParam);
            case Win32.WM_CTLCOLOREDIT or Win32.WM_CTLCOLORSTATIC:
                Win32.SetTextColor(wParam, Theme.P.Text.Gdi);
                Win32.SetBkColor(wParam, Theme.P.Surface.Gdi);
                return Gfx.Brush(Theme.P.Surface);
            case Win32.WM_COMMAND when Win32.High(wParam) == Win32.EN_CHANGE:
                TextField.FromEdit(lParam)?.Changed?.Invoke();
                return 0;
            case Win32.WM_APP + 1:
                OnMessageFromWorker();
                return 0;
            case Win32.WM_CLOSE:
                // Whatever is open over this window goes first.
                if (Win32.IsWindowEnabled(Handle) && OnClosing())
                    Win32.DestroyWindow(Handle);
                return 0;
            case Win32.WM_DESTROY:
                IsClosed = true;
                foreach (var widget in _widgets)
                    widget.Destroyed();
                if (_modalOwner is { } owner)
                {
                    Win32.EnableWindow(owner.Handle, true);
                    Win32.SetForegroundWindow(owner.Handle);
                }
                OnClosed();
                ReleaseBuffer();
                return 0;
            default:
                return Win32.DefWindowProcW(Handle, message, wParam, lParam);
        }
    }

    private int CurrentDpi()
    {
        string? forced = Environment.GetEnvironmentVariable("HACBREWPACKLZ_GUI_DPI");
        return forced is not null && int.TryParse(forced, out int dpi) ? dpi : (int)Win32.GetDpiForWindow(Handle);
    }

    private void ApplyTitleBarTheme()
    {
        int dark = Theme.IsDark ? 1 : 0;
        if (Win32.DwmSetWindowAttribute(Handle, Win32.DWMWA_USE_IMMERSIVE_DARK_MODE, ref dark, sizeof(int)) != 0)
            Win32.DwmSetWindowAttribute(Handle, Win32.DWMWA_USE_IMMERSIVE_DARK_MODE_OLD, ref dark, sizeof(int));
        int caption = (int)Theme.P.Background.Gdi;
        Win32.DwmSetWindowAttribute(Handle, Win32.DWMWA_CAPTION_COLOR, ref caption, sizeof(int));
    }

    private void CenterOn(AppWindow? owner, int width, int height)
    {
        var info = new MONITORINFO { Size = (uint)Marshal.SizeOf<MONITORINFO>() };
        Win32.GetMonitorInfoW(Win32.MonitorFromWindow(owner?.Handle ?? Handle, Win32.MONITOR_DEFAULTTONEAREST), ref info);
        width = Math.Min(width, info.Work.Right - info.Work.Left);
        height = Math.Min(height, info.Work.Bottom - info.Work.Top);
        int x = info.Work.Left + (info.Work.Right - info.Work.Left - width) / 2;
        int y = info.Work.Top + (info.Work.Bottom - info.Work.Top - height) / 2;
        if (owner is not null)
        {
            Win32.GetWindowRect(owner.Handle, out var o);
            x = Math.Clamp(o.Left + (o.Right - o.Left - width) / 2, info.Work.Left, info.Work.Right - width);
            y = Math.Clamp(o.Top + (o.Bottom - o.Top - height) / 2, info.Work.Top, info.Work.Bottom - height);
        }
        Win32.SetWindowPos(Handle, IntPtr.Zero, x, y, width, height, Win32.SWP_NOZORDER | Win32.SWP_NOACTIVATE);
    }

    private unsafe void SetMinimumSize(IntPtr lParam)
    {
        var info = (MINMAXINFO*)lParam;
        var (width, height) = MinimumSize;
        info->MinTrackSize.X = S(width);
        info->MinTrackSize.Y = S(height);
    }

    private unsafe void HandleDpiChange(IntPtr wParam, IntPtr lParam)
    {
        Dpi = CurrentDpi();
        var suggested = (RECT*)lParam;
        foreach (var widget in _widgets)
            widget.DpiChanged();
        Win32.SetWindowPos(Handle, IntPtr.Zero, suggested->Left, suggested->Top, suggested->Right - suggested->Left, suggested->Bottom - suggested->Top, Win32.SWP_NOZORDER | Win32.SWP_NOACTIVATE);
        Relayout();
    }

    private void Paint()
    {
        Win32.BeginPaint(Handle, out var paint);
        EnsureBuffer();
        using (var g = new Gfx(_bufferDc, Dpi))
        {
            g.Fill(new Rect(0, 0, ClientWidth, ClientHeight), Theme.P.Background);
            PaintWindow(g);
            foreach (var widget in _widgets)
            {
                if (!widget.Visible)
                    continue;
                if (widget.ClipTo is { } clip)
                    g.Clip(clip);
                widget.Paint(g);
                if (widget.ClipTo is not null)
                    g.ResetClip();
            }
            PaintOver(g);
        }
        Win32.BitBlt(paint.Dc, 0, 0, ClientWidth, ClientHeight, _bufferDc, 0, 0, Win32.SRCCOPY);
        Win32.EndPaint(Handle, ref paint);
    }

    protected virtual void PaintOver(Gfx g) { }

    private void EnsureBuffer()
    {
        if (_bufferDc != IntPtr.Zero && _bufferWidth >= ClientWidth && _bufferHeight >= ClientHeight)
            return;
        ReleaseBuffer();
        var screen = Win32.GetDC(Handle);
        _bufferDc = Win32.CreateCompatibleDC(screen);
        _bufferWidth = Math.Max(ClientWidth, 1);
        _bufferHeight = Math.Max(ClientHeight, 1);
        _bufferBitmap = Win32.CreateCompatibleBitmap(screen, _bufferWidth, _bufferHeight);
        _bufferOld = Win32.SelectObject(_bufferDc, _bufferBitmap);
        Win32.ReleaseDC(Handle, screen);
    }

    private void ReleaseBuffer()
    {
        if (_bufferDc == IntPtr.Zero)
            return;
        Win32.SelectObject(_bufferDc, _bufferOld);
        Win32.DeleteObject(_bufferBitmap);
        Win32.DeleteDC(_bufferDc);
        _bufferDc = IntPtr.Zero;
    }

    private Widget? WidgetAt(int x, int y)
    {
        for (int i = _widgets.Count - 1; i >= 0; i--)
        {
            if (_widgets[i].Hit(x, y))
                return _widgets[i];
        }
        return null;
    }

    private void SetHovered(Widget? widget)
    {
        if (Hovered == widget)
            return;
        Hovered?.MouseLeave();
        Hovered = widget;
        Invalidate();
    }

    private void HandleMouseDown(int x, int y)
    {
        KeyboardCues = false;
        var widget = WidgetAt(x, y);
        if (widget is { CanFocus: true })
            SetFocusTo(widget);
        else
            SetFocusTo(null);
        if (widget is null)
            return;
        Captured = widget;
        Win32.SetCapture(Handle);
        widget.MouseDown(x, y);
        Invalidate();
    }

    private void HandleDoubleClick(int x, int y)
    {
        var widget = WidgetAt(x, y);
        if (widget is null)
            return;
        widget.DoubleClick(x, y);
        Invalidate();
    }

    private void HandleMouseUp(int x, int y)
    {
        var widget = Captured;
        Captured = null;
        Win32.ReleaseCapture();
        widget?.MouseUp(x, y);
        Invalidate();
    }

    private void HandleMouseMove(int x, int y)
    {
        if (!_trackingLeave)
        {
            var track = new TRACKMOUSEEVENT { Size = (uint)Marshal.SizeOf<TRACKMOUSEEVENT>(), Flags = Win32.TME_LEAVE, Window = Handle };
            Win32.TrackMouseEvent(ref track);
            _trackingLeave = true;
        }
        if (Captured is { } captured)
        {
            captured.MouseMove(x, y);
            Invalidate();
            return;
        }
        var widget = WidgetAt(x, y);
        SetHovered(widget);
        widget?.MouseMove(x, y);
    }

    private void HandleWheel(IntPtr wParam, IntPtr lParam)
    {
        var point = new POINT { X = Win32.Low(lParam), Y = Win32.High(lParam) };
        Win32.ScreenToClient(Handle, ref point);
        int delta = Win32.High(wParam);
        for (int i = _widgets.Count - 1; i >= 0; i--)
        {
            if (_widgets[i].Hit(point.X, point.Y) && _widgets[i].Wheel(delta))
            {
                Invalidate();
                return;
            }
        }
        OnWheel(delta);
    }

    protected virtual void OnWheel(int delta) { }

    public void HandleKey(int key)
    {
        if (key == Win32.VK_TAB)
        {
            KeyboardCues = true;
            MoveFocus((Win32.GetKeyState(Win32.VK_SHIFT) & 0x8000) != 0);
            return;
        }
        if (Focused?.KeyDown(key) == true)
        {
            KeyboardCues = true;
            Invalidate();
            return;
        }
        OnKey(key);
    }

    private void MoveFocus(bool backwards)
    {
        var order = _widgets.Where(w => w.Visible && w.Enabled && w.CanFocus && (w.ClipTo is not { } clip || (w.Bounds.Y >= clip.Y && w.Bounds.Bottom <= clip.Bottom))).ToList();
        if (order.Count == 0)
            return;
        int index = Focused is null ? -1 : order.IndexOf(Focused);
        index = backwards ? (index <= 0 ? order.Count - 1 : index - 1) : (index + 1) % order.Count;
        SetFocusTo(order[index]);
        Invalidate();
    }
}

internal enum ButtonStyle
{
    Primary,
    Secondary,
    Ghost,
}

internal sealed class Button(string text, ButtonStyle style, Action click, char icon = '\0') : Widget
{
    public string Text { get; set; } = text;
    public ButtonStyle Style { get; set; } = style;
    public char Icon { get; set; } = icon;
    public bool AlignLeft { get; set; }

    /// <summary>With this, the right end of the button is a part of its own, with an arrow, that opens a menu of what else it can do. The
    /// menu goes below the button.</summary>
    public Action<Rect>? Menu { get; set; }

    /// <summary>Whether the button's own action can be used, when the menu still can.</summary>
    public bool MainEnabled { get; set; } = true;

    private const int MenuPart = 30;
    private bool _overMenu;

    public override bool CanFocus => true;

    public int PreferredWidth()
    {
        int text = Text.Length > 0 ? Window.TextWidth(Text, Fonts.Body) : 0;
        int icon = Icon != '\0' ? S(16) + (Text.Length > 0 ? S(8) : 0) : 0;
        return text + icon + (Text.Length > 0 ? S(32) : S(20)) + (Menu is not null ? S(MenuPart) : 0);
    }

    private Rect MenuArea => new(Bounds.Right - S(MenuPart), Bounds.Y, S(MenuPart), Bounds.H);

    public override void Paint(Gfx g)
    {
        var p = Theme.P;
        bool mainUsable = Enabled && MainEnabled;
        var (background, foreground) = Style switch
        {
            ButtonStyle.Primary when !mainUsable => (p.Pressed, p.Faint),
            ButtonStyle.Primary => (IsPressed ? p.AccentPressed : IsHovered ? p.AccentHover : p.Accent, p.OnAccent),
            ButtonStyle.Secondary => (IsPressed ? p.Pressed : IsHovered ? p.Hover : p.Surface, Enabled ? p.Text : p.Faint),
            _ => (IsPressed ? p.Pressed : IsHovered ? p.Hover : p.Background, Enabled ? p.Text : p.Faint),
        };

        bool flat = Style == ButtonStyle.Ghost && !IsHovered && !IsPressed;
        if (!flat)
            g.FillRound(Bounds, S(6), background);
        if (Style == ButtonStyle.Secondary)
            g.StrokeRound(Bounds, S(6), p.Border);
        if (IsFocused && Window.KeyboardCues)
            g.StrokeRound(Bounds, S(6), p.Accent, S(2));

        var main = Bounds;
        if (Menu is not null)
        {
            var menu = MenuArea;
            main = Bounds with { W = Bounds.W - menu.W };
            bool primary = Style == ButtonStyle.Primary && mainUsable;
            if (IsHovered && _overMenu && Enabled)
                g.FillRound(menu.Inset(S(2)), S(4), primary ? p.AccentPressed : p.Pressed);
            g.Fill(new Rect(menu.X, Bounds.Y + S(8), 1, Bounds.H - S(16)), primary ? p.OnAccent : p.StrongBorder);
            g.Icon(Glyph.ChevronDown, menu, 10, Enabled ? (primary ? p.OnAccent : p.Text) : p.Faint);
        }

        int textWidth = Text.Length > 0 ? Window.TextWidth(Text, Fonts.Body) : 0;
        int iconWidth = Icon != '\0' ? S(16) : 0;
        int gap = iconWidth > 0 && textWidth > 0 ? S(8) : 0;
        int x = AlignLeft ? main.X + S(14) : main.X + (main.W - textWidth - iconWidth - gap) / 2;
        if (Icon != '\0')
        {
            g.Icon(Icon, new Rect(x, Bounds.Y, iconWidth, Bounds.H), 14, foreground);
            x += iconWidth + gap;
        }
        g.Text(Text, new Rect(x, Bounds.Y, textWidth + S(2), Bounds.H), Fonts.Body, foreground);
    }

    public override void MouseMove(int x, int y)
    {
        bool over = Menu is not null && MenuArea.Contains(x, y);
        if (over != _overMenu)
        {
            _overMenu = over;
            Window.Invalidate();
        }
    }

    public override void MouseUp(int x, int y)
    {
        if (!Bounds.Contains(x, y) || !Enabled)
            return;
        if (Menu is { } menu && MenuArea.Contains(x, y))
            menu(Bounds);
        else if (MainEnabled)
            click();
    }

    public override bool KeyDown(int key)
    {
        if (!Enabled)
            return false;
        // Down opens the menu, as it does on a split button anywhere else in Windows.
        if (key == Win32.VK_DOWN && Menu is { } menu)
        {
            menu(Bounds);
            return true;
        }
        if (key is not (Win32.VK_RETURN or Win32.VK_SPACE) || !MainEnabled)
            return false;
        click();
        return true;
    }
}

internal sealed class ToggleSwitch(Action<bool> changed) : Widget
{
    public bool On { get; set; }

    public override bool CanFocus => true;

    public override void Paint(Gfx g)
    {
        var p = Theme.P;
        int height = S(20);
        int width = S(40);
        var track = new Rect(Bounds.X, Bounds.Y + (Bounds.H - height) / 2, width, height);
        if (On)
            g.FillRound(track, height / 2f, IsHovered ? p.AccentHover : p.Accent);
        else
        {
            g.FillRound(track, height / 2f, IsHovered ? p.Hover : p.Surface);
            g.StrokeRound(track, height / 2f, p.StrongBorder);
        }
        if (IsFocused && Window.KeyboardCues)
            g.StrokeRound(track.Inset(-S(2)), height / 2f + S(2), p.Accent, S(2));
        int knob = S(12);
        g.FillCircle(On ? track.Right - S(4) - knob : track.X + S(4), track.Y + (height - knob) / 2f, knob, On ? p.OnAccent : p.SubText);
        g.Text(On ? "On" : "Off", new Rect(track.Right + S(10), Bounds.Y, S(60), Bounds.H), Fonts.Body, p.SubText);
    }

    public override void MouseUp(int x, int y)
    {
        if (Bounds.Contains(x, y))
            Flip();
    }

    public override bool KeyDown(int key)
    {
        if (key is not (Win32.VK_SPACE or Win32.VK_RETURN))
            return false;
        Flip();
        return true;
    }

    private void Flip()
    {
        On = !On;
        changed(On);
    }
}

internal sealed class Slider(int min, int max, Action<int> changed) : Widget
{
    public int Value { get; set; }

    public override bool CanFocus => true;

    public override void Paint(Gfx g)
    {
        var p = Theme.P;
        int labelWidth = S(36);
        int trackHeight = S(4);
        var track = new Rect(Bounds.X + S(8), Bounds.Y + (Bounds.H - trackHeight) / 2, Bounds.W - labelWidth - S(16), trackHeight);
        g.FillRound(track, trackHeight / 2f, p.Border);
        int x = track.X + (Value - min) * track.W / Math.Max(max - min, 1);
        g.FillRound(new Rect(track.X, track.Y, x - track.X, trackHeight), trackHeight / 2f, p.Accent);
        int knob = S(16);
        g.FillCircle(x - knob / 2f, Bounds.Y + (Bounds.H - knob) / 2f, knob, IsPressed ? p.AccentPressed : IsHovered ? p.AccentHover : p.Accent);
        if (IsFocused && Window.KeyboardCues)
            g.StrokeRound(new Rect(x - knob / 2 - S(3), Bounds.Y + (Bounds.H - knob) / 2 - S(3), knob + S(6), knob + S(6)), knob, p.Accent, S(2));
        g.Text(Value.ToString(), new Rect(Bounds.Right - labelWidth, Bounds.Y, labelWidth, Bounds.H), Fonts.Strong, p.Text, TextFlags.Line | TextFlags.Right);
    }

    public override void MouseDown(int x, int y) => SetFromMouse(x);
    public override void MouseMove(int x, int y)
    {
        if (IsPressed)
            SetFromMouse(x);
    }

    public override bool KeyDown(int key)
    {
        int next = key switch
        {
            Win32.VK_LEFT or Win32.VK_DOWN => Value - 1,
            Win32.VK_RIGHT or Win32.VK_UP => Value + 1,
            Win32.VK_HOME => min,
            Win32.VK_END => max,
            _ => int.MinValue,
        };
        if (next == int.MinValue)
            return false;
        Set(next);
        return true;
    }

    private void SetFromMouse(int x)
    {
        int left = Bounds.X + S(8);
        int width = Bounds.W - S(36) - S(16);
        Set(min + (int)Math.Round((double)(x - left) / Math.Max(width, 1) * (max - min)));
    }

    private void Set(int value)
    {
        value = Math.Clamp(value, min, max);
        if (value == Value)
            return;
        Value = value;
        changed(value);
        Window.Invalidate();
    }
}

internal sealed class ProgressLine : Widget
{
    public double Fraction { get; set; }

    /// <summary>There's no saying how far along it is, so a piece of the line slides along it instead, which shows it's still going.
    /// Whoever sets this repaints it often.</summary>
    public bool Sliding { get; set; }

    public override void Paint(Gfx g)
    {
        var p = Theme.P;
        g.Fill(Bounds, p.Border);
        if (Sliding)
        {
            const int Period = 1400;
            int piece = Bounds.W / 4;
            double along = Environment.TickCount64 % Period / (double)Period;
            int x = Bounds.X - piece + (int)((Bounds.W + piece) * along);
            int left = Math.Max(x, Bounds.X), right = Math.Min(x + piece, Bounds.Right);
            if (right > left)
                g.Fill(new Rect(left, Bounds.Y, right - left, Bounds.H), p.Accent);
            return;
        }
        int width = (int)(Bounds.W * Math.Clamp(Fraction, 0, 1));
        g.Fill(new Rect(Bounds.X, Bounds.Y, width, Bounds.H), p.Accent);
    }
}

/// <summary>A native edit control inside a drawn frame, so typing, selecting and pasting work the way they should.</summary>
internal sealed unsafe class TextField(string placeholder) : Widget
{
    private static readonly Dictionary<IntPtr, (IntPtr proc, TextField field)> Edits = [];

    private string _shadow = "";
    public IntPtr Edit { get; private set; }
    public bool HasError { get; set; }

    /// <summary>The text is finished with: focus moved away or Enter was pressed.</summary>
    public Action? Committed { get; set; }

    /// <summary>The text changed, while it's still being typed.</summary>
    public Action? Changed { get; set; }

    public static TextField? FromEdit(IntPtr edit) => Edits.TryGetValue(edit, out var entry) ? entry.field : null;

    public override bool CanFocus => true;

    public string Value
    {
        get
        {
            if (Edit == IntPtr.Zero)
                return _shadow;
            int size = Math.Min(Win32.GetWindowTextLengthW(Edit), 32766) + 1;
            var buffer = stackalloc char[size];
            int read = Win32.GetWindowTextW(Edit, buffer, size);
            return new string(buffer, 0, read);
        }
        set
        {
            _shadow = value;
            if (Edit != IntPtr.Zero)
                Win32.SetWindowTextW(Edit, value);
        }
    }

    public override void Attached()
    {
        Edit = Win32.CreateWindowExW(0, "EDIT", _shadow, Win32.WS_CHILD | Win32.ES_AUTOHSCROLL, 0, 0, 10, 10, Window.Handle, IntPtr.Zero, Win32.GetModuleHandleW(null), IntPtr.Zero);
        Win32.SendMessageText(Edit, Win32.EM_SETCUEBANNER, 1, placeholder);
        var original = Win32.SetWindowLongPtrW(Edit, Win32.GWLP_WNDPROC, (IntPtr)(delegate* unmanaged<IntPtr, uint, IntPtr, IntPtr, IntPtr>)&EditProc);
        Edits[Edit] = (original, this);
        ApplyFont();
    }

    public override void Destroyed()
    {
        if (Edit == IntPtr.Zero)
            return;
        _shadow = Value;
        Win32.DestroyWindow(Edit);
        Edits.Remove(Edit);
        Edit = IntPtr.Zero;
    }

    public override void DpiChanged() => ApplyFont();
    public override void BoundsChanged() => Place();
    public override void VisibilityChanged() => Place();

    public void Place()
    {
        if (Edit == IntPtr.Zero)
            return;
        var inner = Bounds.Inset(S(10), 0);
        int line = S(20);
        bool showing = Visible && Enabled && (ClipTo is not { } clip || (Bounds.Y >= clip.Y && Bounds.Bottom <= clip.Bottom));
        Win32.SetWindowPos(Edit, IntPtr.Zero, inner.X, Bounds.Y + (Bounds.H - line) / 2, inner.W, line,
            Win32.SWP_NOZORDER | Win32.SWP_NOACTIVATE | (showing ? Win32.SWP_SHOWWINDOW : Win32.SWP_HIDEWINDOW));
    }

    public override void Paint(Gfx g)
    {
        var p = Theme.P;
        g.FillRound(Bounds, S(6), p.Surface);
        g.StrokeRound(Bounds, S(6), HasError ? p.Bad : IsFocused ? p.Accent : p.Border, IsFocused || HasError ? S(2) : 1);

        // Scrolled partly out of view, the edit control is hidden, so its text is drawn here until it's back.
        if (ClipTo is { } clip && (Bounds.Y < clip.Y || Bounds.Bottom > clip.Bottom))
        {
            string value = Value;
            g.Text(value.Length > 0 ? value : placeholder, Bounds.Inset(S(10), 0), Fonts.Body, value.Length > 0 ? p.Text : p.Faint);
        }
    }

    private void ApplyFont()
    {
        Win32.SendMessageW(Edit, Win32.WM_SETFONT, Gfx.FontHandle(Fonts.Body, Window.Dpi), 1);
        Win32.SendMessageW(Edit, Win32.EM_SETMARGINS, 3, IntPtr.Zero);
    }

    [UnmanagedCallersOnly]
    private static IntPtr EditProc(IntPtr edit, uint message, IntPtr wParam, IntPtr lParam)
    {
        try
        {
            if (!Edits.TryGetValue(edit, out var entry))
                return Win32.DefWindowProcW(edit, message, wParam, lParam);
            var (original, field) = entry;
            switch (message)
            {
                case Win32.WM_SETFOCUS:
                    field.Window.ChangeFocus(field);
                    break;
                case Win32.WM_KILLFOCUS:
                    field.Committed?.Invoke();
                    break;
                case Win32.WM_CHAR when (int)wParam is Win32.VK_TAB or Win32.VK_RETURN or Win32.VK_ESCAPE:
                    return IntPtr.Zero;
                case Win32.WM_KEYDOWN when (int)wParam is Win32.VK_TAB or Win32.VK_ESCAPE:
                    field.Window.HandleKey((int)wParam);
                    return IntPtr.Zero;
                case Win32.WM_KEYDOWN when (int)wParam == Win32.VK_RETURN:
                    field.Committed?.Invoke();
                    field.Window.HandleKey((int)wParam);
                    return IntPtr.Zero;
            }
            return Win32.CallWindowProcW(original, edit, message, wParam, lParam);
        }
        catch (Exception e)
        {
            GuiProgram.Fatal(e);
            return IntPtr.Zero;
        }
    }
}

/// <summary>Read-only text that can be selected and copied, for the details of a job.</summary>
internal sealed class LogView : Widget
{
    private IntPtr _edit;
    private int _shown;

    public override void Attached()
    {
        _edit = Win32.CreateWindowExW(0, "EDIT", "", Win32.WS_CHILD | Win32.WS_VSCROLL | Win32.ES_MULTILINE | Win32.ES_READONLY | Win32.ES_AUTOVSCROLL,
            0, 0, 10, 10, Window.Handle, IntPtr.Zero, Win32.GetModuleHandleW(null), IntPtr.Zero);
        Win32.SendMessageW(_edit, Win32.EM_SETLIMITTEXT, 0x400000, IntPtr.Zero);
        ApplyTheme();
        ApplyFont();
    }

    public void ApplyTheme() => Win32.SetWindowTheme(_edit, Theme.IsDark ? "DarkMode_Explorer" : "Explorer", null);

    public override void DpiChanged() => ApplyFont();
    public override void BoundsChanged() => Place();
    public override void VisibilityChanged() => Place();
    public override void Destroyed() => Win32.DestroyWindow(_edit);

    public void SetLines(LogLine[] lines)
    {
        if (lines.Length < _shown || _shown == 0)
        {
            Win32.SetWindowTextW(_edit, "");
            _shown = 0;
        }
        if (lines.Length == _shown)
            return;
        string text = string.Concat(lines.Skip(_shown).Select(l => l.Text + "\r\n"));
        _shown = lines.Length;
        Win32.SendMessageW(_edit, Win32.EM_SETSEL, -1, -1);
        Win32.SendMessageText(_edit, Win32.EM_REPLACESEL, 0, text);
        Win32.SendMessageW(_edit, Win32.EM_SCROLLCARET, IntPtr.Zero, IntPtr.Zero);
    }

    public override void Paint(Gfx g)
    {
        var p = Theme.P;
        g.FillRound(Bounds, S(8), p.Surface);
        g.StrokeRound(Bounds, S(8), p.Border);
    }

    private void Place()
    {
        if (_edit == IntPtr.Zero)
            return;
        var inner = Bounds.Inset(S(10), S(8));
        Win32.SetWindowPos(_edit, IntPtr.Zero, inner.X, inner.Y, inner.W, inner.H,
            Win32.SWP_NOZORDER | Win32.SWP_NOACTIVATE | (Visible ? Win32.SWP_SHOWWINDOW : Win32.SWP_HIDEWINDOW));
    }

    private void ApplyFont() => Win32.SendMessageW(_edit, Win32.WM_SETFONT, Gfx.FontHandle(Fonts.Small, Window.Dpi), 1);
}

/// <summary>A small list that opens below a control, for menus and choices. It closes itself when anything else is clicked.</summary>
internal sealed class PopupList : AppWindow
{
    private readonly (string text, char icon, Action action)[] _items;
    private readonly int _chosen;
    private readonly int _width;
    private int _hover = -1;
    private bool _closing;

    public PopupList(AppWindow owner, Rect below, (string text, char icon, Action action)[] items, int chosen = -1)
    {
        _items = items;
        _chosen = chosen;
        CreatePopup(owner);
        int iconRoom = items.Any(i => i.icon != '\0') ? S(26) : 0;
        _width = Math.Max(below.W, items.Max(i => TextWidth(i.text, Fonts.Body)) + iconRoom + S(40));

        var corner = new POINT { X = below.X, Y = below.Bottom + S(4) };
        Win32.ClientToScreen(owner.Handle, ref corner);
        int height = items.Length * S(ItemHeight) + S(8);
        Win32.SetWindowPos(Handle, IntPtr.Zero, corner.X, corner.Y, _width, height, Win32.SWP_NOZORDER | Win32.SWP_NOACTIVATE);
        Win32.ShowWindow(Handle, Win32.SW_SHOW);
        Win32.SetForegroundWindow(Handle);
        Win32.SetFocus(Handle);
    }

    private const int ItemHeight = 32;

    protected override void Layout(int width, int height) { }

    protected override void PaintWindow(Gfx g)
    {
        var p = Theme.P;
        g.Fill(new Rect(0, 0, ClientWidth, ClientHeight), p.StrongBorder);
        g.Fill(new Rect(1, 1, ClientWidth - 2, ClientHeight - 2), p.Surface);
        for (int i = 0; i < _items.Length; i++)
        {
            var row = new Rect(S(4), S(4) + i * S(ItemHeight), ClientWidth - S(8), S(ItemHeight));
            if (i == _hover)
                g.FillRound(row, S(4), p.Hover);
            int x = row.X + S(10);
            if (_items[i].icon != '\0')
            {
                g.Icon(_items[i].icon, new Rect(x, row.Y, S(16), row.H), 14, p.SubText);
                x += S(26);
            }
            g.Text(_items[i].text, new Rect(x, row.Y, row.Right - x - S(8), row.H), i == _chosen ? Fonts.Strong : Fonts.Body, i == _chosen ? p.Accent : p.Text);
        }
    }

    protected override IntPtr OnMessage(uint message, IntPtr wParam, IntPtr lParam)
    {
        switch (message)
        {
            case Win32.WM_MOUSEMOVE:
                int hover = ItemAt(Win32.High(lParam));
                if (hover != _hover)
                {
                    _hover = hover;
                    Invalidate();
                }
                base.OnMessage(message, wParam, lParam);
                return 0;
            case Win32.WM_LBUTTONUP:
                int item = ItemAt(Win32.High(lParam));
                if (item >= 0)
                {
                    var action = _items[item].action;
                    Dismiss();
                    action();
                }
                return 0;
            case Win32.WM_KEYDOWN:
                HandlePopupKey((int)wParam);
                return 0;
            case Win32.WM_ACTIVATE when Win32.Low(wParam) == 0:
                Dismiss();
                return 0;
        }
        return base.OnMessage(message, wParam, lParam);
    }

    private void HandlePopupKey(int key)
    {
        switch (key)
        {
            case Win32.VK_ESCAPE:
                Dismiss();
                break;
            case Win32.VK_DOWN:
                _hover = Math.Min(_hover + 1, _items.Length - 1);
                Invalidate();
                break;
            case Win32.VK_UP:
                _hover = Math.Max(_hover - 1, 0);
                Invalidate();
                break;
            case Win32.VK_RETURN or Win32.VK_SPACE when _hover >= 0:
                var action = _items[_hover].action;
                Dismiss();
                action();
                break;
        }
    }

    private int ItemAt(int y)
    {
        int index = (y - S(4)) / S(ItemHeight);
        return y >= S(4) && index < _items.Length ? index : -1;
    }

    private void Dismiss()
    {
        if (_closing)
            return;
        _closing = true;
        Win32.DestroyWindow(Handle);
    }
}

/// <summary>Some notes below a button, each wrapped to fit, and kept inside the window that opened it. It closes when anything else is clicked.</summary>
internal sealed class NotePopup : AppWindow
{
    private const int Padding = 14;
    private const int LineHeight = 20;
    private const int Gap = 10;
    private const int Widest = 520;
    private readonly List<List<string>> _notes = [];
    private bool _closing;

    public NotePopup(AppWindow owner, Rect below, string[] notes)
    {
        CreatePopup(owner);
        int room = Math.Min(S(Widest), owner.ClientWidth - S(40)) - S(Padding) * 2 - S(26);
        int widest = 0;
        foreach (string note in notes)
        {
            var lines = Wrap(note, room);
            widest = Math.Max(widest, lines.Max(l => TextWidth(l, Fonts.Body)));
            _notes.Add(lines);
        }
        int width = widest + S(Padding) * 2 + S(26);
        int height = S(Padding) * 2 + _notes.Sum(n => n.Count) * S(LineHeight) + (_notes.Count - 1) * S(Gap);

        // Right-aligned with the button, but never past either side of the window.
        int x = Math.Clamp(below.Right - width, S(20), Math.Max(S(20), owner.ClientWidth - S(20) - width));
        var corner = new POINT { X = x, Y = below.Bottom + S(4) };
        Win32.ClientToScreen(owner.Handle, ref corner);
        Win32.SetWindowPos(Handle, IntPtr.Zero, corner.X, corner.Y, width, height, Win32.SWP_NOZORDER | Win32.SWP_NOACTIVATE);
        Win32.ShowWindow(Handle, Win32.SW_SHOW);
        Win32.SetForegroundWindow(Handle);
        Win32.SetFocus(Handle);
    }

    /// <summary>Word by word, and a word too long for a line on its own, like a long file name, gets a line of its own anyway.</summary>
    private List<string> Wrap(string text, int width)
    {
        var lines = new List<string>();
        string line = "";
        foreach (string word in text.Split(' '))
        {
            string longer = line.Length == 0 ? word : line + " " + word;
            if (line.Length > 0 && TextWidth(longer, Fonts.Body) > width)
            {
                lines.Add(line);
                line = word;
            }
            else
            {
                line = longer;
            }
        }
        lines.Add(line);
        return lines;
    }

    protected override void Layout(int width, int height) { }

    protected override void PaintWindow(Gfx g)
    {
        var p = Theme.P;
        g.Fill(new Rect(0, 0, ClientWidth, ClientHeight), p.StrongBorder);
        g.Fill(new Rect(1, 1, ClientWidth - 2, ClientHeight - 2), p.Surface);
        int y = S(Padding);
        foreach (var lines in _notes)
        {
            g.Icon(Glyph.Info, new Rect(S(Padding), y, S(16), S(LineHeight)), 13, p.Faint);
            foreach (string line in lines)
            {
                g.Text(line, new Rect(S(Padding) + S(26), y, ClientWidth - S(Padding) * 2 - S(26), S(LineHeight)), Fonts.Body, p.Text);
                y += S(LineHeight);
            }
            y += S(Gap);
        }
    }

    protected override IntPtr OnMessage(uint message, IntPtr wParam, IntPtr lParam)
    {
        switch (message)
        {
            case Win32.WM_LBUTTONUP:
            case Win32.WM_KEYDOWN:
            case Win32.WM_ACTIVATE when Win32.Low(wParam) == 0:
                if (!_closing)
                {
                    _closing = true;
                    Win32.DestroyWindow(Handle);
                }
                return 0;
        }
        return base.OnMessage(message, wParam, lParam);
    }
}

internal sealed class Dropdown(string[] choices, Action<string> changed) : Widget
{
    public string Value { get; set; } = choices.Length > 0 ? choices[0] : "";

    public override bool CanFocus => true;

    public override void Paint(Gfx g)
    {
        var p = Theme.P;
        g.FillRound(Bounds, S(6), IsHovered ? p.Hover : p.Surface);
        g.StrokeRound(Bounds, S(6), IsFocused && Window.KeyboardCues ? p.Accent : p.Border, IsFocused && Window.KeyboardCues ? S(2) : 1);
        g.Text(Value, new Rect(Bounds.X + S(12), Bounds.Y, Bounds.W - S(40), Bounds.H), Fonts.Body, p.Text);
        g.Icon(Glyph.ChevronDown, new Rect(Bounds.Right - S(30), Bounds.Y, S(24), Bounds.H), 10, p.SubText);
    }

    public override void MouseUp(int x, int y)
    {
        if (Bounds.Contains(x, y))
            Open();
    }

    public override bool KeyDown(int key)
    {
        if (key is Win32.VK_RETURN or Win32.VK_SPACE)
        {
            Open();
            return true;
        }
        int index = Array.IndexOf(choices, Value);
        int next = key == Win32.VK_DOWN ? index + 1 : key == Win32.VK_UP ? index - 1 : -1;
        if (key is not (Win32.VK_DOWN or Win32.VK_UP) || next < 0 || next >= choices.Length)
            return false;
        Choose(choices[next]);
        return true;
    }

    private void Open()
    {
        var items = choices.Select(c => (c, '\0', (Action)(() => Choose(c)))).ToArray();
        _ = new PopupList(Window, Bounds, items, Array.IndexOf(choices, Value));
    }

    private void Choose(string value)
    {
        Value = value;
        changed(value);
        Window.Invalidate();
    }
}

/// <summary>The thin scroll bar of a drawn list: where it is, how it looks, and dragging it.</summary>
internal sealed class ScrollMath
{
    private int _dragStart = -1;
    private int _dragOffset;

    public int Offset { get; private set; }
    public int Content { get; private set; }
    public int View { get; private set; }
    public int Max => Math.Max(Content - View, 0);

    public void Measure(int content, int view)
    {
        Content = content;
        View = view;
        Offset = Math.Clamp(Offset, 0, Max);
    }

    public void ScrollBy(int delta) => Offset = Math.Clamp(Offset + delta, 0, Max);

    public void ScrollInto(int top, int height)
    {
        if (top < Offset)
            Offset = top;
        else if (top + height > Offset + View)
            Offset = top + height - View;
        Offset = Math.Clamp(Offset, 0, Max);
    }

    public void Paint(Gfx g, Rect area, bool active)
    {
        if (Max == 0)
            return;
        var thumb = Thumb(area);
        g.FillRound(thumb, thumb.W / 2f, active ? Theme.P.Faint : Theme.P.StrongBorder);
    }

    public bool Begin(Rect area, int x, int y, int grabWidth)
    {
        if (Max == 0 || x < area.Right - grabWidth)
            return false;
        var thumb = Thumb(area);
        if (y < thumb.Y || y >= thumb.Bottom)
            Offset = Math.Clamp((int)((long)(y - area.Y - thumb.H / 2) * Max / Math.Max(area.H - thumb.H, 1)), 0, Max);
        _dragStart = y;
        _dragOffset = Offset;
        return true;
    }

    public bool Dragging => _dragStart >= 0;

    public void Drag(Rect area, int y)
    {
        var thumb = Thumb(area);
        Offset = Math.Clamp(_dragOffset + (int)((long)(y - _dragStart) * Max / Math.Max(area.H - thumb.H, 1)), 0, Max);
    }

    public void End() => _dragStart = -1;

    private Rect Thumb(Rect area)
    {
        int height = Math.Max((int)((long)area.H * View / Math.Max(Content, 1)), area.W * 4);
        int y = area.Y + (int)((long)(area.H - height) * Offset / Math.Max(Max, 1));
        return new Rect(area.Right - area.W, y, area.W, height);
    }
}

/// <summary>A picture made from a JPEG or PNG, kept at the size it's shown at.</summary>
internal sealed class Picture : IDisposable
{
    public IntPtr Handle { get; private set; }

    private Picture(IntPtr handle) => Handle = handle;

    /// <summary>Null if it isn't a picture GDI+ can read.</summary>
    public static unsafe Picture? Decode(byte[] data, int size)
    {
        IntPtr stream = Win32.SHCreateMemStream(data, (uint)data.Length);
        if (stream == IntPtr.Zero)
            return null;
        try
        {
            if (Win32.GdipCreateBitmapFromStream(stream, out IntPtr full) != 0)
                return null;
            // The full picture reads from the stream for as long as it's kept, so only the smaller copy is.
            int status = Win32.GdipGetImageThumbnail(full, (uint)size, (uint)size, out IntPtr small, IntPtr.Zero, IntPtr.Zero);
            Win32.GdipDisposeImage(full);
            return status == 0 ? new Picture(small) : null;
        }
        finally
        {
            var release = (delegate* unmanaged[Stdcall]<IntPtr, uint>)(*(*(void***)stream + 2));
            release(stream);
        }
    }

    public void Dispose()
    {
        if (Handle != IntPtr.Zero)
            Win32.GdipDisposeImage(Handle);
        Handle = IntPtr.Zero;
    }
}
