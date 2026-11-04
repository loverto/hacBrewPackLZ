namespace HacBrewPackLz;

/// <summary>The window people see: a list, and what can be done with it. Everything else is a click further away.</summary>
internal sealed class MainWindow : AppWindow
{
    private readonly Session _session;
    private readonly TitleList _list;
    private readonly Button _addFiles;
    private readonly Button _addFolder;
    private readonly Button _search;
    private readonly Button _add;
    private readonly Button _options;
    private readonly Button _more;
    private readonly Button _chooseKeys;
    private readonly Button _analyze;
    private readonly Button _compress;
    /// <summary>In sight beside Compress, as the games don't have to be compressed first: the Switch app does it as it installs them.</summary>
    private readonly Button _send;
    private readonly Button _stop;
    private readonly Button _details;
    private readonly Button _showOutput;
    private readonly ProgressLine _progress;
    private readonly LogView _log;
    private int _refreshPending;
    private SessionSnapshot _state;
    private bool _showDetails;
    private bool _closeWhenIdle;
    /// <summary>Everything ticked is compressed already, so the big button sends it to the Switch instead.</summary>
    private bool _sendNext;
    /// <summary>The bar along the bottom with how it's going and what to do next. An empty list doesn't have it.</summary>
    private Rect _bar;
    private bool _barShown;
    /// <summary>Where the words about how it's going go, inside the panel.</summary>
    private Rect _statusArea;
    private Timer? _animation;
    /// <summary>
    /// The screen in place of the list, as on the Switch: the welcome the first time it opens, the options, checking an NSP,
    /// searching a location or what this is. Null for the list.
    /// </summary>
    private Page? _page;
    private readonly Button _back;

    public MainWindow(Session session)
    {
        _session = session;
        _state = session.Snapshot();
        CreateTopLevel(AppInfo.Name, 1020, 640, null);

        _list = Add(new TitleList(row => _session.Toggle(row), all => _session.SelectAll(all), row => _session.Remove(row), issue => _session.Remove(issue), Explorer.Show,
            ShowNotes, ShowHidden));
        _addFiles = Add(new Button("Add files", ButtonStyle.Secondary, AddFiles, Glyph.Add));
        _addFolder = Add(new Button("Add folder", ButtonStyle.Secondary, AddFolder, Glyph.Folder));
        _search = Add(new Button("Search a location", ButtonStyle.Secondary, OpenSearch, Glyph.Search));
        _add = Add(new Button("Add", ButtonStyle.Secondary, OpenAddMenu, Glyph.Add));
        _options = Add(new Button("Options", ButtonStyle.Ghost, OpenOptions, Glyph.Settings));
        _more = Add(new Button("", ButtonStyle.Ghost, OpenMore, Glyph.More));
        _chooseKeys = Add(new Button("Choose keys", ButtonStyle.Secondary, ChooseKeys));
        _details = Add(new Button("Details", ButtonStyle.Ghost, ToggleDetails, Glyph.Log));
        _analyze = Add(new Button("Analyze", ButtonStyle.Secondary, () => _session.Analyze()));
        _compress = Add(new Button("Compress", ButtonStyle.Primary, PressCompress) { Menu = OpenCompressMenu });
        _send = Add(new Button("Send to Switch", ButtonStyle.Secondary, SendToSwitch, Glyph.Send));
        _stop = Add(new Button("Stop", ButtonStyle.Secondary, () => _session.Stop()));
        _showOutput = Add(new Button("Show in folder", ButtonStyle.Ghost, ShowLastOutput, Glyph.FolderOpen));
        _progress = Add(new ProgressLine());
        _log = Add(new LogView { Visible = false });
        _back = Add(new Button("", ButtonStyle.Ghost, ClosePage, Glyph.Back) { Visible = false });
        if (!session.Settings.Welcomed)
            _page = new WelcomePage(this, session);

        session.Changed += () =>
        {
            if (Interlocked.Exchange(ref _refreshPending, 1) == 0)
                PostFromWorker();
        };
        DropTarget.Register(Handle, hover =>
        {
            _list.DropHover = hover;
            Invalidate();
        }, files =>
        {
            // Games dropped on any page are for the list, and on the welcome they're as good as Start.
            ClosePage();
            _session.AddInputs(files);
        });

        Refresh();
        Relayout();
    }

    protected override (int width, int height) MinimumSize => (660, 460);

    protected override void OnMessageFromWorker()
    {
        // The timer only asks for the moving parts to be drawn again.
        if (Interlocked.Exchange(ref _refreshPending, 0) == 1)
            Refresh();
        else
            Invalidate();
        _page?.OnWorker();
    }

    /// <summary>A screen in place of the list until it's left. Only one at a time: another one takes its place.</summary>
    public void OpenPage(Page page)
    {
        if (_page is not null)
        {
            _page.Leaving();
            _page.RemoveWidgets();
        }
        _page = page;
        Relayout();
        Invalidate();
    }

    /// <summary>Back to the list, keeping whatever the page had been given.</summary>
    public void ClosePage()
    {
        if (_page is null)
            return;
        var page = _page;
        _page = null;
        page.Leaving();
        page.RemoveWidgets();
        Relayout();
        Invalidate();
    }

    /// <summary>Keeps what moves moving while there's no telling how far along a job is, such as reading files, so it doesn't look stuck.</summary>
    private void Animate(bool on)
    {
        if (on && _animation is null)
            _animation = new Timer(_ => PostFromWorker(), null, 0, 33);
        else if (!on && _animation is not null)
        {
            _animation.Dispose();
            _animation = null;
        }
    }

    protected override void OnThemeChanged() => _log.ApplyTheme();

    /// <summary>What else can be done with what's on the list, from the arrow at the end of the Compress button.</summary>
    private void OpenCompressMenu(Rect below)
    {
        bool repack = _session.Settings.Get("--nocompress") == "1";
        var items = new List<(string, char, Action)>
        {
            (repack ? "Repack" : "Compress", Glyph.Download, Compress),
            ("Send to Switch", Glyph.Send, SendToSwitch),
        };
        if (_state.Rows.Any(r => r.Selected && !r.IsFolder && !r.IsDone(BatchMode.Extract)))
            items.Add(("Extract to folders", Glyph.Folder, () => _session.Extract()));
        int width = S(200);
        _ = new PopupList(this, below with { X = below.Right - width, W = width }, items.ToArray());
    }

    /// <summary>What the big button does: compress while anything ticked is left to do, and then send it to the Switch.</summary>
    private bool Compressing => _session.Settings.Get("--nocompress") != "1";

    private void PressCompress()
    {
        if (_sendNext)
        {
            SendToSwitch();
            return;
        }
        Compress();
    }

    private void Compress()
    {
        if (!_state.Rows.Any(r => r.LeftToCompress(Compressing)))
            return;
        var names = _session.TickedWithoutUpdate();
        if (names.Length > 0)
        {
            const int NamesShown = 6;
            string list = string.Join("\n", names.Take(NamesShown)) + (names.Length > NamesShown ? $"\nand {names.Length - NamesShown} more" : "");
            int answer = Win32.MessageBoxW(Handle, $"With compression off, repacking only makes a title smaller by making its update part of it, and these have none:\n\n{list}\n\nUntick them?\n\nNo repacks them too.", AppInfo.Name, Win32.MB_YESNOCANCEL | Win32.MB_ICONINFORMATION);
            if (answer == Win32.IDCANCEL)
                return;
            if (answer == Win32.IDYES)
                _session.UntickWithoutUpdate();
        }
        _session.Compress();
    }

    protected override bool OnClosing()
    {
        if (!_state.IsBusy || _state.Activity is SessionActivity.Reading or SessionActivity.Analyzing)
            return true;
        if (Win32.MessageBoxW(Handle, "A job is still running. Stop it and close?\n\nTitles that have finished are kept.", AppInfo.Name, Win32.MB_YESNO | Win32.MB_ICONWARNING) != Win32.IDYES)
            return false;
        _session.Stop();
        _closeWhenIdle = true;
        return false;
    }

    protected override void OnClosed()
    {
        Animate(false);
        Win32.PostQuitMessage(0);
    }

    protected override bool OnKey(int key)
    {
        if (_page is not null)
        {
            if (key == Win32.VK_ESCAPE && _page.CanGoBack)
            {
                ClosePage();
                return true;
            }
            return _page.OnKey(key);
        }
        if (key == Win32.VK_ESCAPE && _state.IsBusy)
        {
            _session.Stop();
            return true;
        }
        return false;
    }

    private void Refresh()
    {
        var state = _session.Snapshot();
        int ticked = state.Rows.Count(r => r.Selected);
        bool canCompress = state.Rows.Any(r => r.LeftToCompress(Compressing));
        // Whatever's ticked is compressed already, so it's ready for the Switch.
        bool sendNext = !canCompress && state.Rows.Any(r => r.Selected && (r.IsDone(BatchMode.Convert) || r.IsCompressed));
        string compressLabel = sendNext ? "Send to Switch"
            : (_session.Settings.Get("--nocompress") == "1" ? "Repack" : "Compress") + (ticked < state.Rows.Length && ticked > 0 ? $" {ticked}" : "");
        bool analyzable = state.Rows.Any(r => r.Selected && r.NeedsEstimate && !r.IsCompressed);
        bool layoutChanged = compressLabel != _compress.Text || sendNext != _sendNext || analyzable != _analyze.Visible || state.Rows.Length > 0 != _state.Rows.Length > 0 || state.IsBusy != _state.IsBusy || state.Activity != _state.Activity
            || _list.IsEmpty != (state.Rows.Length == 0 && state.Issues.Length == 0 && state.Notes.Length == 0) || (state.Log.Length > 0) != (_state.Log.Length > 0)
            || (state.KeyProblem is null) != (_state.KeyProblem is null) || (state.Summary is null) != (_state.Summary is null)
            || (state.LastOutput is null) != (_state.LastOutput is null) || (state.Issues.Length == 0) != (_state.Issues.Length == 0);

        _state = state;
        _sendNext = sendNext;
        _list.SetData(state);
        _log.SetLines(state.Log);
        _compress.Text = compressLabel;
        _compress.Icon = sendNext ? Glyph.Send : '\0';
        UpdateEnabled();
        TaskbarProgress.Set(Handle, ProgressFraction(state));
        bool sliding = state.IsBusy && ProgressFraction(state) is null;
        _progress.Sliding = sliding;
        Animate(sliding);
        if (layoutChanged)
            Relayout();
        Invalidate();

        if (_closeWhenIdle && !state.IsBusy)
            Win32.DestroyWindow(Handle);
    }

    /// <summary>How far along the job is, for the bar along the bottom and the taskbar. While sending, that's the file the Switch is reading.</summary>
    private static double? ProgressFraction(SessionSnapshot state)
    {
        if (state.Activity == SessionActivity.Sending)
        {
            if (state.Send is { Reading: { } file } send && send.Files.TryGetValue(file, out var sent) && sent.length > 0)
                return (double)sent.read / sent.length;
            return null;
        }
        if (state.Activity is SessionActivity.Compressing or SessionActivity.Extracting or SessionActivity.Verifying or SessionActivity.Analyzing
            && state.Progress is { Total: > 0 } progress)
            return (double)progress.Done / progress.Total;
        return null;
    }

    private void UpdateEnabled()
    {
        bool idle = !_state.IsBusy;
        _addFiles.Enabled = _addFolder.Enabled = _search.Enabled = _options.Enabled = _more.Enabled = _add.Enabled = idle;
        _analyze.Enabled = _send.Enabled = idle;
        // The arrow still works when the big button has nothing to do.
        _compress.Enabled = idle && _state.Rows.Length > 0;
        _compress.MainEnabled = _sendNext || _state.Rows.Any(r => r.LeftToCompress(Compressing));
    }

    protected override void Layout(int width, int height)
    {
        if (_list is null)
            return;
        bool paged = _page is not null;
        _back.Visible = paged && _page!.CanGoBack;
        foreach (var widget in new Widget[] { _list, _add, _options, _more, _chooseKeys, _analyze, _compress, _send, _stop, _details, _showOutput, _progress, _log, _addFiles, _addFolder, _search })
            widget.Visible = !paged;
        if (paged)
        {
            LayoutPage(width, height);
            return;
        }

        int pad = S(20);
        int top = S(62);
        bool busy = _state.IsBusy;

        // Header: the name on the left, and Add, Options and the rest on the right.
        int headerY = S(16);
        int buttonHeight = S(34);
        _more.Bounds = new Rect(width - pad - S(36), headerY, S(36), buttonHeight);
        int optionsWidth = _options.PreferredWidth();
        _options.Bounds = new Rect(_more.Bounds.X - optionsWidth - S(4), headerY, optionsWidth, buttonHeight);
        int addWidth = _add.PreferredWidth();
        _add.Bounds = new Rect(_options.Bounds.X - addWidth - S(8), headerY, addWidth, buttonHeight);

        // Keys banner
        bool keysMissing = _state.KeyProblem is not null;
        _chooseKeys.Visible = keysMissing;
        if (keysMissing)
        {
            int chooseWidth = _chooseKeys.PreferredWidth();
            _chooseKeys.Bounds = new Rect(width - pad - S(12) - chooseWidth, top + S(11), chooseWidth, buttonHeight);
            top += S(56) + S(12);
        }

        // An empty list is a drop area with the ways to add right in it, and needs nothing else.
        bool empty = _list.IsEmpty;
        _add.Visible = !empty;
        // Only with something on the list to act on: a list with every game hidden just says so, with a way to show them.
        _barShown = _state.Rows.Length + _state.Issues.Length > 0 || busy && _state.Activity != SessionActivity.Reading;

        bool listed = _state.Rows.Length > 0;
        // Reading games onto an empty list has no bar, so its Stop goes under what it says in the middle.
        bool readingAlone = !_barShown && _state.Activity == SessionActivity.Reading;
        _stop.Visible = busy && (_barShown || readingAlone);
        _compress.Visible = !busy && listed;
        // Once Compress has become Send to Switch, it's said once.
        _send.Visible = !busy && listed && !_sendNext;
        // Only while a ticked game can use it, rather than greyed out.
        _analyze.Visible = !busy && _state.Rows.Any(r => r.Selected && r.NeedsEstimate && !r.IsCompressed);
        _details.Visible = _barShown && (busy || _state.Log.Length > 0);
        _showOutput.Visible = _barShown && !busy && _state.LastOutput is not null;
        _progress.Visible = busy && _barShown;

        int bottom = height - pad;
        if (_barShown)
        {
            // Along the bottom, as wide as the list: what's going on on the left, and what can be done next on the right,
            // the main thing at the far end. In a narrow window, Details and Show in folder become icons first, so what's
            // said keeps its room.
            int barHeight = S(84);
            _bar = new Rect(pad, bottom - barHeight, width - pad * 2, barHeight);
            bottom = _bar.Y - S(12);
            int statusLeft = _bar.X + S(20);
            int x = PlaceBarButtons(compact: false);
            if (x - statusLeft < S(300))
                x = PlaceBarButtons(compact: true);
            // While a job runs, its progress goes along the bottom of what's said about it, inside the bar.
            int statusWidth = Math.Max(x - S(24) - statusLeft, 0);
            _progress.Bounds = new Rect(statusLeft, _bar.Bottom - S(18), statusWidth, S(4));
            _statusArea = new Rect(statusLeft, _bar.Y + S(12), statusWidth, barHeight - S(24) - (busy ? S(14) : 0));
        }
        else
        {
            _bar = default;
            _statusArea = default;
        }

        // Details drawer, below the list while it's asked for.
        bool showLog = _showDetails && _details.Visible;
        if (showLog)
        {
            int logHeight = Math.Clamp((bottom - top) / 2, S(100), S(220));
            _log.Bounds = new Rect(pad, bottom - logHeight, width - pad * 2, logHeight);
            bottom -= logHeight + S(10);
        }
        _log.Visible = showLog;

        _list.FooterHeight = 0;
        _list.Bounds = new Rect(pad, top, width - pad * 2, bottom - top);
        var card = _list.Bounds;

        // While the list is empty, the ways to add files sit in the middle of it. Otherwise they're under Add at the top.
        _addFiles.Visible = _addFolder.Visible = _search.Visible = empty && _state.Activity != SessionActivity.Reading;
        if (_addFiles.Visible)
        {
            int[] widths = [_addFiles.PreferredWidth(), _addFolder.PreferredWidth(), _search.PreferredWidth()];
            int total = widths.Sum() + S(8) * 2;
            int y = card.Y + card.H / 2 + S(22);
            int left = card.X + (card.W - total) / 2;
            _addFiles.Bounds = new Rect(left, y, widths[0], S(36));
            _addFolder.Bounds = new Rect(_addFiles.Bounds.Right + S(8), y, widths[1], S(36));
            _search.Bounds = new Rect(_addFolder.Bounds.Right + S(8), y, widths[2], S(36));
        }
        if (readingAlone)
        {
            int stopWidth = Math.Max(_stop.PreferredWidth(), S(120));
            _stop.Bounds = new Rect(card.X + (card.W - stopWidth) / 2, card.Y + card.H / 2 + S(22), stopWidth, S(36));
        }

        TestLayout.Write(this, ("add", _add), ("options", _options), ("more", _more), ("compress", _compress), ("analyze", _analyze),
            ("stop", _stop), ("send", _send), ("details", _details), ("show_output", _showOutput), ("add_files", _addFiles), ("add_folder", _addFolder), ("search", _search));
    }

    /// <summary>A page's card where the list goes, and the bar along the bottom with its buttons, the way the list has them.</summary>
    private void LayoutPage(int width, int height)
    {
        int pad = S(20);
        int top = S(62);
        int barHeight = S(84);
        _barShown = true;
        _bar = new Rect(pad, height - pad - barHeight, width - pad * 2, barHeight);
        _statusArea = default;
        _back.Bounds = new Rect(pad, S(16), S(36), S(34));
        var card = new Rect(pad, top, width - pad * 2, Math.Max(_bar.Y - S(12) - top, S(40)));
        _page!.Layout(card, _bar);
        TestLayout.Write(this, [("back", _back), .. _page.Named]);
    }

    private Rect PageCard => new(S(20), S(62), ClientWidth - S(40), Math.Max(_bar.Y - S(12) - S(62), S(40)));

    protected override void OnWheel(int delta) => _page?.OnWheel(delta);

    /// <summary>The bar's buttons from its right end, returning where the leftmost one starts.</summary>
    private int PlaceBarButtons(bool compact)
    {
        _details.Text = compact ? "" : "Details";
        _showOutput.Text = compact ? "" : "Show in folder";
        _send.Text = compact ? "" : "Send to Switch";
        int x = _bar.Right - S(16);
        int y = _bar.Y + (_bar.H - S(36)) / 2;
        foreach (var button in new[] { _stop, _compress, _send, _analyze, _details, _showOutput })
        {
            if (!button.Visible)
                continue;
            // The main button keeps one width whatever it says, so it doesn't jump about as its words change.
            int w = button == _compress || button == _stop ? Math.Max(button.PreferredWidth(), S(176)) : button.PreferredWidth();
            x -= w;
            button.Bounds = new Rect(x, y, w, S(36));
            x -= S(8);
        }
        return x + S(8);
    }

    protected override void PaintWindow(Gfx g)
    {
        var p = Theme.P;
        int pad = S(20);
        if (_page is { CanGoBack: true } page)
        {
            // The way back, and where this is.
            g.Text(page.Title, new Rect(_back.Bounds.Right + S(10), S(16), ClientWidth - _back.Bounds.Right - S(10) - pad, S(34)), Fonts.Title, p.Text, TextFlags.Line);
        }
        else
        {
            // The program's name, or the welcome, which says it.
            string title = _page?.Title ?? AppInfo.Name;
            int titleWidth = TextWidth(title, Fonts.Title);
            g.Text(title, new Rect(pad + S(4), S(16), titleWidth + S(4), S(34)), Fonts.Title, p.Text);
            g.Text(AppInfo.Version, new Rect(pad + S(4) + titleWidth + S(10), S(21), S(60), S(30)), Fonts.Small, p.Faint);
        }
        if (_page is not null)
        {
            g.FillRound(_bar, S(10), p.Surface);
            _page.Paint(g, PageCard, _bar);
            return;
        }

        if (_state.KeyProblem is not null)
        {
            var banner = new Rect(pad, S(62), ClientWidth - pad * 2, S(56));
            g.FillRound(banner, S(8), p.WarnSurface);
            g.Icon(Glyph.Warning, new Rect(banner.X + S(12), banner.Y, S(24), banner.H), 16, p.Warn);
            int textWidth = _chooseKeys.Bounds.X - banner.X - S(56);
            g.Text("Your keys are needed first", new Rect(banner.X + S(46), banner.Y + S(8), textWidth, S(20)), Fonts.Strong, p.Text);
            g.Text("Put prod.keys beside this program, or drop it on this window.", new Rect(banner.X + S(46), banner.Y + S(28), textWidth, S(18)), Fonts.Small, p.SubText);
        }

        if (_barShown)
        {
            g.FillRound(_bar, S(10), p.Surface);
            PaintStatus(g);
        }
    }

    /// <summary>A line that says what's going on, and below it a word more, over two lines if it needs them.</summary>
    private void PaintStatus(Gfx g)
    {
        var p = Theme.P;
        var (first, firstColor, firstFont, second) = StatusText();
        var area = _statusArea;
        if (area.W <= 0 || area.H <= 0)
            return;
        int lineHeight = S(22);
        int room = area.H - (first.Length > 0 ? lineHeight + S(2) : 0);
        int secondHeight = second.Length == 0 ? 0 : Math.Min(Math.Min(TextHeight(second, Fonts.Small, area.W), S(36)), Math.Max(room, 0));
        bool oneLine = secondHeight < S(32);
        int used = (first.Length > 0 ? lineHeight : 0) + (first.Length > 0 && secondHeight > 0 ? S(2) : 0) + secondHeight;
        int y = area.Y + Math.Max((area.H - used) / 2, 0);
        if (first.Length > 0)
        {
            g.Text(first, new Rect(area.X, y, area.W, lineHeight), firstFont, firstColor, TextFlags.Line);
            y += lineHeight + S(2);
        }
        if (secondHeight > 0)
            g.Text(second, new Rect(area.X, y, area.W, secondHeight), Fonts.Small, p.SubText, oneLine ? TextFlags.Line : TextFlags.Wrapped);
    }

    private (string first, Rgb firstColor, Font firstFont, string second) StatusText()
    {
        var p = Theme.P;
        var s = _state;
        if (s.Activity == SessionActivity.Reading)
            return (s.ReadingText + "…", p.SubText, Fonts.Body, "");

        if (s.Activity == SessionActivity.Sending)
            return SendingText(s);

        if (s.IsBusy)
        {
            string name = s.Activity switch
            {
                SessionActivity.Analyzing => "Analyzing",
                SessionActivity.Compressing => _session.Settings.Get("--nocompress") == "1" ? "Repacking" : "Compressing",
                SessionActivity.Extracting => "Extracting",
                _ => "Checking",
            };
            string first = s.CurrentCount > 0 ? $"{name} {s.CurrentIndex} of {s.CurrentCount}: {s.CurrentTitle}" : name + "…";
            string second = "";
            if (s.Progress is { } progress)
            {
                _progress.Fraction = ProgressFraction(s) ?? 1;
                var parts = new List<string> { progress.Label };
                if (progress.ShowSizes)
                    parts.Add($"{ProgressReporter.Format(progress.Done)} of {ProgressReporter.Format(progress.Total)}");
                if (progress.ShowSizes && progress.BytesPerSecond > 0)
                    parts.Add($"{progress.BytesPerSecond / 1048576:0} MB/s");
                if (Terminal.TimeLeft(progress) is { Length: > 0 } left)
                    parts.Add(left);
                second = string.Join("  ·  ", parts);
            }
            return (first, p.Text, Fonts.Strong, second);
        }

        string output = _session.Settings.Get("--nspdir") is { Length: > 0 } folder ? $"Saves to {folder}" : "Saves beside the source files";
        if (s.UpdateNote is { } note)
            return (note, p.Text, Fonts.Strong, output);
        if (s.Summary is not null)
        {
            var color = s.SummaryLevel switch { UiLevel.Success => p.Good, UiLevel.Warning => p.Warn, _ => p.Bad };
            // Where they are, without saying "saved" again under what was saved.
            string saved = _session.Settings.Get("--nspdir") is { Length: > 0 } nspFolder ? $"The new files are in {nspFolder}" : "The new files are beside the originals";
            return (s.Summary, color, Fonts.Strong, s.LastOutput is not null ? saved + "." : output);
        }

        // Everything ticked is compressed already, so what's left is putting it on the Switch, which the big button then offers.
        if (_sendNext)
            return ("Ready for the Switch", p.Text, Fonts.Strong, "Send to Switch shares the games with the Switch, which installs them from here.");
        if (s.Rows.Length > 0 && !s.Rows.Any(r => r.Selected))
            return ("Nothing is ticked", p.Text, Fonts.Strong, $"Tick the games you want to work on.  {output}.");

        var known = s.Rows.Where(r => r.Selected && r.Estimate is not null).ToList();
        if (known.Count > 0)
        {
            long before = known.Sum(r => r.InputBytes);
            long after = known.Sum(r => r.Estimate!.OutputBytes);
            long margin = (long)Math.Sqrt(known.Sum(r => (double)r.Estimate!.MarginBytes * r.Estimate.MarginBytes));
            string scope = known.Count == s.Rows.Length ? "" : $" for {known.Count} of {s.Rows.Length} games";
            string change = after <= before ? $"{TitleList.Percent(before, after)} smaller" : $"{TitleList.Percent(before, after).TrimStart('+')} larger";
            string about = margin > 0 ? "about " : "";
            string estimate = margin > 0 ? $"Estimate, give or take {ProgressReporter.Format(margin)}. " : "";
            return ($"{ProgressReporter.Format(before)} to {about}{ProgressReporter.Format(after)}, {change}{scope}", p.Text, Fonts.Strong, $"{estimate}Nothing has been written.  {output}.");
        }

        return s.Rows.Length > 0
            ? (s.Rows.Count(r => r.Selected) is var ticked && ticked < s.Rows.Length
                ? $"{ticked} of {s.Rows.Length} games ticked, {ProgressReporter.Format(s.Rows.Where(r => r.Selected).Sum(r => r.InputBytes))}"
                : $"{s.Rows.Length} game{(s.Rows.Length == 1 ? "" : "s")}, {ProgressReporter.Format(s.Rows.Sum(r => r.InputBytes))}", p.Text, Fonts.Strong,
                "Send them to the Switch as they are, or compress them here.")
            : ("", p.Text, Fonts.Body, output + ".");
    }

    /// <summary>Everything about sending is said here: whether the Switch is there yet, how to get it there, and what it's reading.</summary>
    private (string first, Rgb firstColor, Font firstFont, string second) SendingText(SessionSnapshot s)
    {
        var p = Theme.P;
        if (s.Send is not { } send)
            return ("Getting ready to send to the Switch…", p.Text, Fonts.Strong, "");
        int compressed = s.Rows.Count(r => r.IsCompressed);
        string sharing = $"Sharing {s.Rows.Length} {(s.Rows.Length == 1 ? "game" : "games")}{(compressed > 0 ? $", {compressed} already compressed" : "")}";
        if (send.Connected.Length == 0)
        {
            _progress.Fraction = 0;
            // How to get there, and only what's wrong with the cable if anything is: the network or a cable both just work.
            string how = send.UsbProblem is { } problem ? $"By cable: {problem}" : $"Open hacBrewPackLZ on the Switch: these games are under Game files, as on {send.Machine}.";
            return ($"{sharing}. Waiting for the Switch", p.Text, Fonts.Strong, how);
        }

        string connected = $"The Switch is connected {string.Join(" and ", send.Connected)}";
        if (send.Reading is not { } file || !send.Files.TryGetValue(file, out var sent))
        {
            _progress.Fraction = 0;
            var all = send.Files.Values;
            long done = all.Sum(f => f.read);
            return ($"{sharing}. {connected}", p.Text, Fonts.Strong, done > 0
                ? $"It has read {ProgressReporter.Format(done)} so far. Choose a game on the Switch to install it."
                : "Choose a game on the Switch to install it. Leave this open until it's done.");
        }

        _progress.Fraction = sent.length > 0 ? (double)sent.read / sent.length : 0;
        var parts = new List<string> { $"{ProgressReporter.Format(sent.read)} of {ProgressReporter.Format(sent.length)}" };
        if (send.BytesPerSecond > 0)
        {
            parts.Add($"{send.BytesPerSecond / 1048576.0:0.0} MB/s");
            long left = (sent.length - sent.read) / Math.Max(send.BytesPerSecond, 1);
            if (left > 0)
                parts.Add(left >= 60 ? $"about {(left + 30) / 60} min left" : $"about {left} s left");
        }
        parts.Add(connected.Replace("The Switch is connected", "connected"));
        return ($"Sending {Path.GetFileName(file)}", p.Text, Fonts.Strong, string.Join("  ·  ", parts));
    }

    /// <summary>What there is to know about a title, below its info button.</summary>
    private void ShowNotes(TitleRow row, Rect button)
    {
        _ = new NotePopup(this, button, row.Notes);
    }

    /// <summary>What the list's notes say is hidden, compressed games or files that can't be used, shown or hidden again.</summary>
    private void ShowHidden(string flag, bool show)
    {
        _session.Settings.Set(flag, show ? "1" : "0");
        _session.Settings.Save();
        _session.OptionChanged(flag);
    }

    private void AddFiles()
    {
        var files = FileDialogs.OpenFiles(Handle, "Add game files", "Game files", GameArchive.DialogFilter, multiple: true);
        if (files.Count > 0)
            _session.AddInputs(files);
    }

    private void AddFolder()
    {
        var folders = FileDialogs.OpenFolders(Handle, "Add game folders, or folders to search for game files and game folders", multiple: true);
        if (folders.Count > 0)
            _session.AddInputs(folders);
    }

    private void OpenSearch() => OpenPage(new SearchPage(this, files => _session.AddInputs(files)));

    private void ChooseKeys()
    {
        var files = FileDialogs.OpenFiles(Handle, "Choose your keys file", "Keys", "*.keys;*.txt;*.dat;*.ini", multiple: false);
        if (files.Count == 0)
            return;
        _session.Settings.Set("--keyset", files[0]);
        _session.Settings.Save();
        _session.ReloadKeys();
    }

    private void OpenOptions()
    {
        var store = new SettingsStore(_session);
        OpenPage(new FormPage(this, "Options", OptionCatalog.GeneralGroups, store, [new FormAction("Done", ButtonStyle.Primary, () => null)],
            option =>
            {
                if (option == OptionCatalog.ShowWelcome)
                    OpenPage(new WelcomePage(this, _session));
                else
                    _session.CheckForUpdates();
            },
            option => option == OptionCatalog.CheckForUpdates ? _state.UpdateNote : null));
    }

    private void OpenMore()
    {
        var items = new List<(string, char, Action)> { ("Check an NSP…", Glyph.Check, OpenVerify) };
        if (_state.Rows.Length + _state.Issues.Length > 0)
            items.Add(("Clear the list", Glyph.Close, () => _session.RemoveAll()));
        items.Add(("About", Glyph.Info, ShowAbout));
        var anchor = _more.Bounds with { X = _more.Bounds.Right - S(210), W = S(210) };
        _ = new PopupList(this, anchor, items.ToArray());
    }

    /// <summary>The ways to add games, under the one button at the top. An empty list has them in its middle instead.</summary>
    private void OpenAddMenu()
    {
        var items = new (string, char, Action)[]
        {
            ("Add files…", Glyph.Add, AddFiles),
            ("Add folder…", Glyph.Folder, AddFolder),
            ("Search a location…", Glyph.Search, OpenSearch),
        };
        var anchor = _add.Bounds with { X = _add.Bounds.Right - S(210), W = S(210) };
        _ = new PopupList(this, anchor, items);
    }

    /// <summary>Shares every game on the list. The status line along the bottom says how it's going.</summary>
    private void SendToSwitch() => _session.SendToSwitch();

    private void OpenVerify()
    {
        var store = new LocalStore();
        var group = new OptionGroup("Check an NSP",
        [
            new OptionSpec("nsp", "NSP file", OptionKind.File, OptionUse.Build, "Reads it back and checks every hash, block and table.") { Placeholder = "Choose a file" },
            new OptionSpec("romfs", "Compare with a RomFS folder", OptionKind.Folder, OptionUse.Build, "Optional. Compares the game data with these files, byte for byte.") { Placeholder = "None" },
            new OptionSpec("exefs", "Compare with an ExeFS folder", OptionKind.Folder, OptionUse.Build, "Optional.") { Placeholder = "None" },
        ]);
        var actions = new[]
        {
            new FormAction("Check", ButtonStyle.Primary, () =>
            {
                string nsp = store.Get("nsp");
                if (nsp.Length == 0)
                    return "Choose an NSP file first.";
                _session.Verify(nsp, EmptyToNull(store.Get("romfs")), EmptyToNull(store.Get("exefs")));
                return null;
            }),
        };
        OpenPage(new FormPage(this, "Check an NSP", [group], store, actions));
    }

    private static string? EmptyToNull(string value) => value.Length > 0 ? value : null;

    private void ShowAbout() => OpenPage(new AboutPage(this));

    private void ShowLastOutput()
    {
        if (_state.LastOutput is { } path)
            Explorer.Show(path);
    }

    private void ToggleDetails()
    {
        _showDetails = !_showDetails;
        Relayout();
    }
}
