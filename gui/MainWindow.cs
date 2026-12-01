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
    /// <summary>From what a job came to, back to the list, where what it compressed is under Done.</summary>
    private readonly Button _backToList;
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
    /// <summary>Until when the status line says that the ticks are the person's now, and what takes it away then.</summary>
    private long _ticksNoteUntil;
    private Timer? _ticksNoteTimer;
    private const int TicksNoteTime = 8000;
    /// <summary>Until when the status line says to stop measuring first, after the tick box's arrow was clicked while measuring.</summary>
    private long _stopFirstUntil;
    /// <summary>Until when the status line says a later update may need the original game, from the start of a job that makes a game one with its
    /// update. Where the job's other notes go, below its games, it's out of sight in a job of more games than fit.</summary>
    private long _laterUpdateUntil;

    public MainWindow(Session session)
    {
        _session = session;
        _state = session.Snapshot();
        // Tall enough for the welcome to fit without scrolling.
        CreateTopLevel(AppInfo.Name, 1020, 680, null);

        _list = Add(new TitleList(row => NoteTicks(_session.Toggle(row)), all => NoteTicks(_session.SelectAll(all)), row => _session.Remove(row), issue => _session.Remove(issue),
            Explorer.Show, OpenDetails, GameMenu, view => _session.SetView(view), TicksMenu));
        _addFiles = Add(new Button("Add files", ButtonStyle.Secondary, AddFiles, Glyph.Add));
        _addFolder = Add(new Button("Add folder", ButtonStyle.Secondary, AddFolder, Glyph.Folder));
        _search = Add(new Button("Search a location", ButtonStyle.Secondary, OpenSearch, Glyph.Search));
        _add = Add(new Button("Add", ButtonStyle.Secondary, OpenAddMenu, Glyph.Add));
        _options = Add(new Button("Options", ButtonStyle.Ghost, OpenOptions, Glyph.Settings));
        _more = Add(new Button("", ButtonStyle.Ghost, OpenMore, Glyph.More));
        _chooseKeys = Add(new Button("Choose keys", ButtonStyle.Secondary, ChooseKeys));
        // What happened as the last job went. Details is a game's own page now, as in every version.
        _details = Add(new Button("Log", ButtonStyle.Ghost, ToggleDetails, Glyph.Log));
        _analyze = Add(new Button("Analyze", ButtonStyle.Secondary, () => _session.Analyze()));
        _compress = Add(new Button("Compress", ButtonStyle.Primary, PressCompress) { Menu = TickedMenu });
        _send = Add(new Button("Send to Switch", ButtonStyle.Secondary, SendToSwitch, Glyph.Send));
        _stop = Add(new Button("Stop", ButtonStyle.Secondary, () => _session.Stop()));
        _showOutput = Add(new Button("Show in folder", ButtonStyle.Ghost, ShowLastOutput, Glyph.FolderOpen));
        _backToList = Add(new Button("Back to the list", ButtonStyle.Secondary, () => _session.BackToList(), Glyph.Back));
        _progress = Add(new ProgressLine());
        _log = Add(new LogView { Visible = false });
        _back = Add(new Button("", ButtonStyle.Ghost, Back, Glyph.Back) { Visible = false });
        if (!session.Settings.Welcomed)
            _page = new WelcomePage(this, session);
        else if (session.Settings.AskAboutProblems)
            _page = new ProblemsQuestionPage(this, session);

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
        FadeIn();
        Relayout();
        Invalidate();
    }


    /// <summary>Back from a page: where it says, as from Look inside to the game's Details, or else to the list.</summary>
    private void Back()
    {
        if (_page?.GoBack() == true)
            return;
        ClosePage();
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
        FadeIn();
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
        // Reading and measuring write nothing, so there's nothing to finish first.
        if (!_state.IsBusy || _state.Activity is SessionActivity.Reading or SessionActivity.Analyzing or SessionActivity.Measuring)
            return true;
        if (Win32.MessageBoxW(Handle, "A job is still running. Stop it and close?\n\nThe games already done are kept.", AppInfo.Name, Win32.MB_YESNO | Win32.MB_ICONWARNING) != Win32.IDYES)
            return false;
        _session.Stop();
        _closeWhenIdle = true;
        return false;
    }

    protected override void OnClosed()
    {
        Animate(false);
        _ticksNoteTimer?.Dispose();
        Win32.PostQuitMessage(0);
    }

    protected override bool OnKey(int key)
    {
        if (_page is not null)
        {
            if (key == Win32.VK_ESCAPE && _page.CanGoBack)
            {
                Back();
                return true;
            }
            return _page.OnKey(key);
        }
        if (key == Win32.VK_ESCAPE && _state.IsBusy)
        {
            _session.Stop();
            return true;
        }
        // From what a job came to, Esc goes back to the list, as on the home screen.
        if (key == Win32.VK_ESCAPE && _state.Job is { Running: false })
        {
            _session.BackToList();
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
        bool analyzable = Analyzable(state);
        bool layoutChanged = compressLabel != _compress.Text || sendNext != _sendNext || analyzable != _analyze.Visible
            || state.View != _state.View || (ticked == 0) != !_state.Rows.Any(r => r.Selected)
            || state.Rows.Length > 0 != _state.Rows.Length > 0 || state.IsBusy != _state.IsBusy || state.Activity != _state.Activity
            || state.ShowingJob != _state.ShowingJob || state.Job?.Running != _state.Job?.Running
            || _list.IsEmpty != (state.EverythingCount == 0 && state.Issues.Length == 0 && state.Notes.Length == 0) || (state.Log.Length > 0) != (_state.Log.Length > 0)
            || (state.KeyProblem is null) != (_state.KeyProblem is null) || (state.Summary is null) != (_state.Summary is null)
            || (state.LastOutput is null) != (_state.LastOutput is null) || (state.Issues.Length == 0) != (_state.Issues.Length == 0);

        // A job that makes a game one with its update says so as it starts, even one over before the window looks again. Going back to the
        // list ends it.
        if (state.Job is { } job && job.Said.Contains(TitleJob.LaterUpdateMayNeedOriginal) && (_state.Job is null || (job.Running && !_state.Job.Running)))
            _laterUpdateUntil = ShownForAWhile();
        else if (state.Job is null)
            _laterUpdateUntil = 0;
        _state = state;
        _sendNext = sendNext;
        // Ticking handed back to the app, or a job started, ends the note about the ticks being the person's.
        if (!state.TicksYours || state.IsBusy)
            _ticksNoteUntil = 0;
        // And measuring stopped ends saying to stop it first.
        if (state.Activity != SessionActivity.Measuring)
            _stopFirstUntil = 0;
        _list.Repacking = !Compressing;
        _list.SetData(state);
        _log.SetLines(state.Log);
        _compress.Text = compressLabel;
        _compress.Icon = sendNext ? Glyph.Send : '\0';
        UpdateEnabled();
        TaskbarProgress.Set(Handle, ProgressFraction(state));
        bool sliding = state.IsBusy && ProgressFraction(state) is null;
        _progress.Sliding = sliding;
        Animate(sliding);
        // What the bar says may need more room, or less, than it has.
        layoutChanged |= _barShown && _page is null && BarHeight(_statusWidth) != _bar.H;
        if (layoutChanged)
            Relayout();
        else
            WriteTestLayout();
        Invalidate();

        if (_closeWhenIdle && !state.IsBusy)
            Win32.DestroyWindow(Handle);
    }

    /// <summary>Analyze is there while a ticked game has no answer yet, or a thorough analysis has games left to read in full.</summary>
    private bool Analyzable(SessionSnapshot state) =>
        state.Rows.Any(r => r.ToAnalyze && !r.IsCompressed) || (!state.IsBusy && state.Rows.Length > 0 && _session.CanMeasure);

    /// <summary>How far along the job is, for the bar along the bottom and the taskbar. While sending, that's the file the Switch is reading.</summary>
    private static double? ProgressFraction(SessionSnapshot state)
    {
        if (state.Activity == SessionActivity.Sending)
        {
            if (state.Send is { Reading: { } file } send && send.Files.TryGetValue(file, out var sent) && sent.length > 0)
                return (double)sent.read / sent.length;
            return null;
        }
        // A job's own view goes by all of it together, as the game being done shows how far it's got in its row.
        if (state.Job is { Running: true } job)
            return job.Overall;
        if (state.Activity is SessionActivity.Compressing or SessionActivity.Extracting or SessionActivity.Verifying or SessionActivity.Analyzing or SessionActivity.Measuring
            && state.Progress is { Total: > 0 } progress)
            return (double)progress.Done / progress.Total;
        return null;
    }

    private void UpdateEnabled()
    {
        bool idle = !_state.IsBusy;
        // Measuring goes on behind the list, and gives way to anything asked for.
        bool free = idle || (_state.Activity == SessionActivity.Measuring && !_state.ShowingJob);
        _addFiles.Enabled = _addFolder.Enabled = _search.Enabled = _options.Enabled = _more.Enabled = _add.Enabled = free;
        _analyze.Enabled = idle;
        _send.Enabled = free;
        _backToList.Enabled = _state.Job is { Running: false };
        // The arrow still works when the big button has nothing to do.
        _compress.Enabled = free && _state.Rows.Length > 0;
        _compress.MainEnabled = _sendNext || _state.Rows.Any(r => r.LeftToCompress(Compressing));
    }

    protected override void Layout(int width, int height)
    {
        if (_list is null)
            return;
        bool paged = _page is not null;
        _back.Visible = paged && _page!.CanGoBack;
        foreach (var widget in new Widget[] { _list, _add, _options, _more, _chooseKeys, _analyze, _compress, _send, _stop, _details, _showOutput, _backToList, _progress, _log, _addFiles, _addFolder, _search })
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
        // While a job runs they can't be used, so they're not there rather than greyed out. Measuring gives way to them, so they stay.
        bool held = busy && !(_state.Activity == SessionActivity.Measuring && !_state.ShowingJob);
        _add.Visible = !empty && !held;
        _options.Visible = _more.Visible = !held;
        // Only with something on the list to act on: a list with every game hidden just says so, with a way to show them.
        _barShown = _state.Rows.Length + _state.Issues.Length > 0 || busy && _state.Activity != SessionActivity.Reading;

        bool listed = _state.Rows.Length > 0;
        // A job's own view has only what goes with it: stopping it, and once it's over, sending what it made and going back to the list.
        bool job = _state.ShowingJob;
        // Reading games onto an empty list has no bar, so its Stop goes under what it says in the middle.
        bool readingAlone = !_barShown && _state.Activity == SessionActivity.Reading;
        _stop.Visible = busy && (_barShown || readingAlone);
        // Measuring goes on behind the list, which can be compressed or sent meanwhile.
        bool blocked = busy && _state.Activity != SessionActivity.Measuring;
        _compress.Visible = !blocked && listed && (!job || _sendNext);
        // Once Compress has become Send to Switch, it's said once.
        _send.Visible = !blocked && listed && !_sendNext && !job;
        // On Done with nothing ticked and nothing to compress, Compress has nothing to do: it's not there, rather than greyed out, and sending
        // the list is the main thing left.
        bool nothingToCompress = !job && _state.View == GamesShown.Done && !_state.Rows.Any(r => r.Selected) && !_state.Rows.Any(r => r.LeftToCompress(Compressing));
        _compress.Visible = _compress.Visible && !nothingToCompress;
        _send.Style = nothingToCompress ? ButtonStyle.Primary : ButtonStyle.Secondary;
        // Only while a ticked game can use it, or there's more to read in full, rather than greyed out.
        _analyze.Visible = !busy && !job && Analyzable(_state);
        _backToList.Visible = job && _state.Job is { Running: false };
        // The main thing to do next is the one in the accent colour: sending what was made, or else going back to the list.
        _backToList.Style = _compress.Visible ? ButtonStyle.Secondary : ButtonStyle.Primary;
        _details.Visible = _barShown && (busy || _state.Log.Length > 0);
        _showOutput.Visible = _barShown && !busy && _state.LastOutput is not null;
        _progress.Visible = busy && _barShown;

        int bottom = height - pad;
        if (_barShown)
        {
            // Along the bottom, as wide as the list: what's going on on the left, and what can be done next on the right,
            // the main thing at the far end. In a narrow window, Details and Show in folder become icons first, so what's
            // said keeps its room, and the bar is as tall as all of what it says takes, so none of it is cut short.
            _bar = new Rect(pad, bottom - S(84), width - pad * 2, S(84));
            int statusLeft = _bar.X + S(20);
            bool compact = false;
            int x = PlaceBarButtons(compact);
            if (x - statusLeft < S(300))
                x = PlaceBarButtons(compact = true);
            // While a job runs, its progress goes along the bottom of what's said about it, inside the bar.
            int statusWidth = Math.Max(x - S(24) - statusLeft, 0);
            _statusWidth = statusWidth;
            int barHeight = BarHeight(statusWidth);
            _bar = new Rect(pad, bottom - barHeight, width - pad * 2, barHeight);
            PlaceBarButtons(compact);
            bottom = _bar.Y - S(12);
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

        WriteTestLayout();
    }

    private void WriteTestLayout()
    {
        if (_page is not null)
            return;
        var parts = _list.TestParts().Append(("status", _statusArea, SecondLine())).Append(FirstLineForTest());
        if (TicksNoteShown)
        {
            var (first, _, font, second) = StatusText();
            var (_, line, _) = StatusLines(ProgressReporter.KeepFiguresWhole(first), font, ProgressReporter.KeepFiguresWhole(second));
            parts = parts.Append(("ticks_note_item", NoteLine(line.X, line.Y, line.W).item, Session.WorthItOnly));
        }
        TestLayout.Write(this, parts, ("add", _add), ("options", _options), ("more", _more), ("compress", _compress), ("analyze", _analyze),
            ("stop", _stop), ("send", _send), ("details", _details), ("show_output", _showOutput), ("back_to_list", _backToList), ("add_files", _addFiles), ("add_folder", _addFolder), ("search", _search));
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
        TestLayout.Write(this, _page.TestParts, [("back", _back), .. _page.Named]);
    }

    private Rect PageCard => new(S(20), S(62), ClientWidth - S(40), Math.Max(_bar.Y - S(12) - S(62), S(40)));

    protected override void OnWheel(int delta) => _page?.OnWheel(delta);

    /// <summary>The bar's buttons from its right end, returning where the leftmost one starts.</summary>
    private int PlaceBarButtons(bool compact)
    {
        _details.Text = compact ? "" : "Log";
        _showOutput.Text = compact ? "" : "Show in folder";
        _send.Text = compact ? "" : "Send to Switch";
        int x = _bar.Right - S(16);
        int y = _bar.Y + (_bar.H - S(36)) / 2;
        foreach (var button in new[] { _stop, _compress, _backToList, _send, _analyze, _details, _showOutput })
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

    /// <summary>The bar's height for what it says at a width: its line, and all of what's below it, however many lines that takes.</summary>
    private int BarHeight(int width)
    {
        var (first, _, firstFont, _) = StatusText();
        first = ProgressReporter.KeepFiguresWhole(first);
        string second = SecondLine();
        int said = (first.Length > 0 ? FirstHeight(first, firstFont, width) : 0) + (second.Length > 0 && width > 0 ? (first.Length > 0 ? S(2) : 0) + SecondHeight(second, width) : 0);
        return Math.Max(S(84), said + S(24) + (_state.IsBusy ? S(14) : 0));
    }

    /// <summary>How tall the line that says what's going on is: one line while a job runs, where only a game's name may be shortened,
    /// and otherwise as many as it takes, so a summary is never cut short. The note about the original game as a job starts isn't either.</summary>
    private int FirstHeight(string first, Font font, int width) => (_state.IsBusy && first != TitleJob.LaterUpdateMayNeedOriginal) || width <= 0
        ? S(22) : Math.Max(S(22), TextHeight(first, font, width));

    /// <summary>For the test: the line that says what's going on, as wide as it needs and as tall as it's given.</summary>
    private (string, Rect, string) FirstLineForTest()
    {
        var (first, _, font, _) = StatusText();
        first = ProgressReporter.KeepFiguresWhole(first);
        return ("status_first", _statusArea with { W = TextWidth(first, font), H = FirstHeight(first, font, _statusArea.W) }, first);
    }

    private int _statusWidth;

    /// <summary>A line that says what's going on, and below it a word more, over as many lines as it needs.</summary>
    private void PaintStatus(Gfx g)
    {
        var p = Theme.P;
        var (first, firstColor, firstFont, _) = StatusText();
        first = ProgressReporter.KeepFiguresWhole(first);
        string second = SecondLine();
        if (_statusArea.W <= 0 || _statusArea.H <= 0)
            return;
        var (top, below, oneLine) = StatusLines(first, firstFont, second);
        if (first.Length > 0)
            g.Text(first, top, firstFont, firstColor, top.H > S(22) ? TextFlags.Wrapped : TextFlags.Line);
        if (below.H <= 0)
            return;
        if (TicksNoteShown)
            PaintNoteLine(g, below);
        else
            g.Text(second, below, Fonts.Small, p.SubText, oneLine ? TextFlags.Line : TextFlags.Wrapped);
    }

    /// <summary>Where what's said goes in the bar: its line, and below it the rest, as tall as there's room for, the two together in the middle.</summary>
    private (Rect first, Rect second, bool oneLine) StatusLines(string first, Font firstFont, string second)
    {
        var area = _statusArea;
        int lineHeight = first.Length > 0 ? FirstHeight(first, firstFont, area.W) : S(22);
        int room = area.H - (first.Length > 0 ? lineHeight + S(2) : 0);
        int secondHeight = second.Length == 0 ? 0 : Math.Min(SecondHeight(second, area.W), Math.Max(room, 0));
        // Measured against a line of the font itself: two lines of it come out under any fixed guess, and were then cut to one.
        bool oneLine = secondHeight <= TextHeight("Ag", Fonts.Small, area.W);
        int used = (first.Length > 0 ? lineHeight : 0) + (first.Length > 0 && secondHeight > 0 ? S(2) : 0) + secondHeight;
        int y = area.Y + Math.Max((area.H - used) / 2, 0);
        var top = new Rect(area.X, y, area.W, first.Length > 0 ? lineHeight : 0);
        if (first.Length > 0)
            y += lineHeight + S(2);
        return (top, new Rect(area.X, y, area.W, secondHeight), oneLine);
    }

    /// <summary>How tall the words below the status line's first are at a width.</summary>
    private int SecondHeight(string second, int width) => TicksNoteShown ? NoteLine(0, 0, width).height : TextHeight(second, Fonts.Small, width);

    /// <summary>The note that the ticks are the person's now is up: for a few seconds after ticking by hand said it was due.</summary>
    private bool TicksNoteShown => Environment.TickCount64 < _ticksNoteUntil;

    private bool LaterUpdateNoteShown => Environment.TickCount64 < _laterUpdateUntil;

    /// <summary>The note's words after Worth it only.</summary>
    private static string TicksNoteRest => Session.TicksNote[(Session.TicksNote.IndexOf(Session.WorthItOnly) + Session.WorthItOnly.Length)..].TrimStart();

    /// <summary>The note's second sentence: Worth it only drawn as its item on the tick box's menu, then the rest of the words, beside it where
    /// they fit and under it where they don't. Where each goes from a place in the status area, and how tall the two are.</summary>
    private (Rect item, Rect rest, int height) NoteLine(int x, int y, int width)
    {
        var item = new Rect(x, y, S(30) + TextWidth(Session.WorthItOnly, Fonts.Body) + S(10), S(26));
        int restWidth = TextWidth(TicksNoteRest, Fonts.Small) + S(2);
        if (item.W + S(6) + restWidth <= width)
            return (item, new Rect(item.Right + S(6), y, restWidth, item.H), item.H);
        int below = TextHeight(TicksNoteRest, Fonts.Small, width);
        return (item, new Rect(x, item.Bottom + S(2), width, below), item.H + S(2) + below);
    }

    private void PaintNoteLine(Gfx g, Rect line)
    {
        var p = Theme.P;
        var (item, rest, _) = NoteLine(line.X, line.Y, line.W);
        // Drawn as the item looks on its menu under the pointer, with an edge, so it reads as something to find there.
        g.FillRound(item, S(4), p.Hover);
        g.StrokeRound(item, S(4), p.StrongBorder);
        g.Icon(Glyph.WorthIt, new Rect(item.X + S(8), item.Y, S(16), item.H), 14, p.SubText);
        g.Text(Session.WorthItOnly, new Rect(item.X + S(30), item.Y, item.W - S(30), item.H), Fonts.Body, p.Text);
        g.Text(TicksNoteRest, rest, Fonts.Small, p.SubText, rest.H > item.H ? TextFlags.Wrapped : TextFlags.Line);
    }

    /// <summary>When ticking by hand says the note is due, it's up for a few seconds, and then the window is woken to take it away.</summary>
    private void NoteTicks(bool due)
    {
        if (due)
            _ticksNoteUntil = ShownForAWhile();
    }

    /// <summary>Until when something said in the status line stays up, a few seconds from now, after which the window is woken to take it away.</summary>
    private long ShownForAWhile()
    {
        _ticksNoteTimer?.Dispose();
        _ticksNoteTimer = new Timer(_ =>
        {
            Interlocked.Exchange(ref _refreshPending, 1);
            PostFromWorker();
        }, null, TicksNoteTime + 50, Timeout.Infinite);
        return Environment.TickCount64 + TicksNoteTime;
    }

    /// <summary>The word more below what's going on, as it's shown: wrapped where it needs to be, but never inside a figure.</summary>
    private string SecondLine() => ProgressReporter.KeepFiguresWhole(StatusText().second);

    private (string first, Rgb firstColor, Font firstFont, string second) StatusText()
    {
        var p = Theme.P;
        var s = _state;
        if (s.Activity == SessionActivity.Reading)
            return (s.ReadingText + "…", p.SubText, Fonts.Body, "");

        if (s.Activity == SessionActivity.Sending)
            return SendingText(s);

        if (s.Job is { } job)
        {
            var said = JobStatusText(s, job);
            // For a few seconds from the start of a job that makes a game one with its update, the first line says a later update may need the
            // original game, as the Switch says it in the job's question. The line under it goes on saying how far the job is.
            return LaterUpdateNoteShown ? (TitleJob.LaterUpdateMayNeedOriginal, p.Text, Fonts.Strong, said.second) : said;
        }
        return ListStatusText(s);
    }

    /// <summary>A job's own view: the game it's on and all of it together while it runs, which the bar shows. Once it's over, what it came to,
    /// and where the games are once the list is gone back to.</summary>
    private (string first, Rgb firstColor, Font firstFont, string second) JobStatusText(SessionSnapshot s, JobSnapshot job)
    {
        var p = Theme.P;
        if (job.Running)
        {
            _progress.Fraction = job.Overall;
            string doing = s.CurrentCount > 1 ? $"{job.Doing} {s.CurrentIndex} of {s.CurrentCount}: {s.CurrentTitle}" : $"{job.Doing} {s.CurrentTitle}";
            return (doing, p.Text, Fonts.Strong, $"All together {job.Overall * 100:0}%  ·  {job.Progress}");
        }
        var made = s.Rows.Where(r => r.State == RowState.Done).ToList();
        if (made.Count == 0)
            return (s.Summary ?? job.Headline("→").what, job.Outcome == UiLevel.Error ? p.Bad : p.Warn, Fonts.Strong,
                job.Kind == SessionActivity.Verifying ? "What was found is beside each game, and in the log."
                    : "Back on the list, what wasn't done is still to do." + (job.Failed > 0 ? " The log says what happened." : ""));
        // A check changes nothing, so all there is to say is what it found.
        if (job.Kind == SessionActivity.Verifying)
            return (s.Summary ?? job.Headline("→").what, job.Outcome == UiLevel.Success ? p.Good : p.Bad, Fonts.Strong,
                job.Failed > 0 ? "What was found is beside each game, and in the log." : "Back on the list, every game is as it was.");
        if (job.Kind == SessionActivity.Extracting)
            return (s.Summary ?? job.Headline("→").what, p.Good, Fonts.Strong, "Show in folder opens where the files are.");
        string sizes = $"{ProgressReporter.Format(made.Sum(r => r.InputBytes))} → {ProgressReporter.Format(made.Sum(r => r.OutputBytes))}";
        if (job.Repacking)
            return (s.Summary ?? job.Headline("→").what, p.Good, Fonts.Strong, sizes + ".");
        return (job.SavedBytes > 0 ? $"{ProgressReporter.Format(job.SavedBytes)} saved" : job.Headline("→").what, job.Outcome == UiLevel.Success ? p.Good : p.Warn, Fonts.Strong,
            $"{sizes}. Back on the list, they're under Done.");
    }

    /// <summary>What the status line says on the list, while analyzing or measuring, and of what's ticked.</summary>
    private (string first, Rgb firstColor, Font firstFont, string second) ListStatusText(SessionSnapshot s)
    {
        var p = Theme.P;
        if (s.IsBusy)
        {
            string name = s.Activity switch
            {
                SessionActivity.Analyzing => "Analyzing",
                SessionActivity.Measuring => "Measuring",
                SessionActivity.Compressing => _session.Settings.Get("--nocompress") == "1" ? "Repacking" : "Compressing",
                SessionActivity.Extracting => "Extracting",
                _ => "Checking",
            };
            string first = s.CurrentCount > 0 ? $"{name} {s.CurrentIndex} of {s.CurrentCount}: {s.CurrentTitle}" : name + "…";
            // For a few seconds after the tick box's arrow was clicked, as the note about ticks is.
            if (s.Activity == SessionActivity.Measuring && Environment.TickCount64 < _stopFirstUntil)
                first = Session.StopMeasuringFirst;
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

        // Once after opening, when ticking by hand stops another game being ticked by itself: what's said on the Switch, its second sentence
        // starting with Worth it only, which is drawn as the item it names (PaintNoteLine).
        if (TicksNoteShown)
        {
            int at = Session.TicksNote.IndexOf(Session.WorthItOnly);
            return (Session.TicksNote[..at].TrimEnd(), p.Text, Fonts.Strong, Session.TicksNote[at..]);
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
        // Games a first look isn't sure of aren't ticked, and may save more than it seems: a thorough analysis reads them in full, and ticks the
        // ones worth it, until the ticks are the person's. Compressing only does what's ticked.
        int notSure = s.Rows.Count(r => r.NotSure && !r.Selected && !r.IsDone(BatchMode.Convert) && !r.IsFolder);
        string maybe = notSure == 0 ? "" : $"{(notSure == 1 ? "1 game" : $"{notSure} games")} not sure yet may save more: Thorough analysis reads {(notSure == 1 ? "it" : "them")} in full. ";
        // On Done with nothing ticked, what compressing them came to, as on the Switch.
        int compressed = s.View == GamesShown.Done ? s.CompressedCount : 0;
        if (compressed > 0 && !s.Rows.Any(r => r.Selected))
        {
            long freedAll = s.Rows.Sum(r => r.State == RowState.Done && r.OutputBytes < r.InputBytes ? r.InputBytes - r.OutputBytes : r.Freed);
            return ($"{(compressed == 1 ? "1 game" : $"{compressed} games")} compressed{(freedAll > 0 ? $"  ·  {ProgressReporter.Format(freedAll)} freed in all" : "")}",
                p.Text, Fonts.Strong, $"Tick games to extract or check them.  {output}.");
        }
        if (s.Rows.Length > 0 && !s.Rows.Any(r => r.Selected))
            return ("Nothing is ticked", p.Text, Fonts.Strong, $"{maybe}Tick the games you want to work on.  {output}.");

        var known = s.Rows.Where(r => r.Selected && r.Estimate is not null).ToList();
        if (known.Count > 0 && known.All(r => r.NotSure))
        {
            // Ticked by hand: nothing to add up until they're measured, and compressing does them whatever they save.
            return (known.Count == 1 ? "Not sure yet what it saves" : "Not sure yet what they save", p.Text, Fonts.Strong,
                $"Ticked, {(known.Count == 1 ? "it's" : "they're")} compressed whatever {(known.Count == 1 ? "it saves" : "they save")}.  {output}.");
        }
        if (known.Count > 0)
        {
            // What they're sure to save, as the list has it, which is all an estimate can promise: a game can save more. One that isn't sure
            // yet counts as staying as it is.
            long before = known.Sum(r => r.InputBytes);
            long after = known.Sum(r => r.SureAfterBytes!.Value);
            bool atLeast = known.Any(r => r.Estimate!.AtLeast);
            string scope = known.Count == s.Rows.Length ? "" : $" for {known.Count} of {s.Rows.Length} games";
            string change = after <= before ? $"{(atLeast ? "at least " : "")}{TitleList.Percent(before, after)} smaller" : $"{TitleList.Percent(before, after).TrimStart('+')} larger";
            string estimate = atLeast ? "An estimate, and a game can save more. " : "";
            return ($"{ProgressReporter.Format(before)} to {ProgressReporter.Format(after)}, {change}{scope}", p.Text, Fonts.Strong, $"{estimate}{maybe}Nothing has been written.  {output}.");
        }

        return s.Rows.Length > 0
            ? (s.Rows.Count(r => r.Selected) is var ticked && ticked < s.Rows.Length
                ? $"{ticked} of {s.Rows.Length} games ticked, {ProgressReporter.Format(s.Rows.Where(r => r.Selected).Sum(r => r.InputBytes))}"
                : $"{s.Rows.Length} game{(s.Rows.Length == 1 ? "" : "s")}, {ProgressReporter.Format(s.Rows.Sum(r => r.InputBytes))}", p.Text, Fonts.Strong,
                // In the word the big button goes by, which is Repack with compression off.
                $"Send them to the Switch as they are, or {(_session.Settings.Get("--nocompress") == "1" ? "repack" : "compress")} them here.")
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

    /// <summary>A game's own page: everything about it, and what can be done to it.</summary>
    private void OpenDetails(TitleRow row) => OpenPage(new DetailsPage(this, _session, row.Key));

    /// <summary>What can be done to one game, where it was right clicked: what its Details page has, a click sooner.</summary>
    private void GameMenu(TitleRow row, Rect at)
    {
        bool free = !_state.IsBusy || _state.Activity == SessionActivity.Measuring;
        var items = new List<(string, char, Action)> { ("Details", Glyph.Info, () => OpenDetails(row)) };
        if (!row.IsFolder)
            items.Add(("Look inside", Glyph.Search, () => LookInside(row)));
        if (free)
        {
            if (!row.IsDone(BatchMode.Convert) && !(Compressing && row.IsCompressed))
                items.Add((Compressing ? "Compress this game" : "Repack this game", Glyph.Download, () => _session.Compress(row.Key)));
            if (!row.IsFolder)
            {
                items.Add(("Extract this game", Glyph.Folder, () => _session.Extract(row.Key)));
                items.Add(("Check this game for damage", Glyph.Check, () => _session.Check(row.Key)));
            }
        }
        if (row.OutputPath is { } output)
            items.Add(("Show in folder", Glyph.FolderOpen, () => Explorer.Show(output)));
        // Only for a copy made here whose name isn't the one File names gives it.
        if (free && _session.RenamePlan(row.Key).Count > 0)
            items.Add(("Rename the file", Glyph.Rename, () => AskToRename(row.Key)));
        if (free)
            items.Add(("Remove it from the list", Glyph.Close, () => _session.Remove(row)));
        _ = new PopupList(this, at, items.ToArray());
    }

    /// <summary>Rename the file, for the game with this key, or Rename ticked: the first file's old name and new, asked first, with No, which
    /// keeps the names, chosen to begin with.</summary>
    internal void AskToRename(string? only)
    {
        var plan = _session.RenamePlan(only);
        if (plan.Count == 0)
            return;
        var (from, to) = plan[0];
        string asked = $"{Session.RenameQuestion(plan.Count)}\n\n{Path.GetFileName(from)}\n\u2192 {Path.GetFileName(to)}";
        if (Win32.MessageBoxW(Handle, asked, AppInfo.Name, Win32.MB_YESNO | Win32.MB_DEFBUTTON2) == Win32.IDYES)
            _session.Rename(only);
    }

    /// <summary>Straight into a game, by way of its Details, which Back then goes to.</summary>
    private void LookInside(TitleRow row)
    {
        var details = new DetailsPage(this, _session, row.Key);
        OpenPage(details);
        details.OpenInsideWhenOpen();
    }

    /// <summary>The arrow beside the tick box at the top of the list, or a right click on the box: ticking them all, none, or only what's worth
    /// compressing, which hands ticking back to the app. Each is there only when it would change something, as on the Switch, so with
    /// compression off there's no Worth it only.</summary>
    private void TicksMenu(Rect at)
    {
        // Ticks wait for measuring, so the arrow is an outline then, and says so.
        if (_state.Activity == SessionActivity.Measuring)
        {
            _stopFirstUntil = ShownForAWhile();
            Refresh();
            return;
        }
        if (_state.IsBusy || _state.Rows.Length == 0)
            return;
        var items = new List<(string, char, Action)>();
        if (!_state.Rows.All(r => r.Selected))
            items.Add(("Tick all", Glyph.TickAll, () => NoteTicks(_session.SelectAll(true))));
        if (_state.Rows.Any(r => r.Selected))
            items.Add(("Untick all", Glyph.UntickAll, () => NoteTicks(_session.SelectAll(false))));
        if (_state.WorthItChanges)
            items.Add((Session.WorthItOnly, Glyph.WorthIt, () => _session.TickWorthIt()));
        _ = new PopupList(this, at, items.ToArray());
    }

    /// <summary>The arrow on Compress: the other things to do to all the ticked games.</summary>
    private void TickedMenu(Rect button)
    {
        int ticked = _state.Rows.Count(r => r.Selected);
        if (ticked == 0 || _state.IsBusy && _state.Activity != SessionActivity.Measuring)
            return;
        string games = ticked == 1 ? "the ticked game" : $"the {ticked} ticked games";
        var items = new List<(string, char, Action)>
        {
            ($"Extract {games}", Glyph.Folder, () => _session.Extract()),
            ($"Check {games} for damage", Glyph.Check, () => _session.Check()),
            (ticked == 1 ? "Analyze it again" : "Analyze them again", Glyph.Search, () => _session.AnalyzeAgain()),
        };
        if (_session.RenamePlan().Count > 0)
            items.Add(("Rename ticked", Glyph.Rename, () => AskToRename(null)));
        items.Add((ticked == 1 ? "Remove it from the list" : "Remove them from the list", Glyph.Close, () => _session.RemoveTicked()));
        _ = new PopupList(this, button with { X = button.Right - S(280), W = S(280) }, items.ToArray());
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

    /// <summary>The app's own things, as the Switch's Help page has them, and clearing the list. What's done to games is on them, and on the
    /// arrow beside Compress for the ticked ones.</summary>
    private void OpenMore()
    {
        var items = new List<(string, char, Action)>();
        if (_state.Rows.Length + _state.Issues.Length > 0 && !_state.IsBusy)
            items.Add(("Clear the list", Glyph.Close, () => _session.RemoveAll()));
        items.Add(("Help", Glyph.Info, () => OpenPage(new HelpPage(this, _session.ReportText))));
        items.Add(("Report a problem", Glyph.Send, () => OpenPage(new ReportPage(this, _session.ReportText))));
        items.Add(("Check for a new version", Glyph.Download, () => _session.CheckForUpdates()));
        items.Add(("About", Glyph.Info, ShowAbout));
        var anchor = _more.Bounds with { X = _more.Bounds.Right - S(230), W = S(230) };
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
