namespace HacBrewPackLz;

/// <summary>
/// A screen of the main window in place of the list, as on the Switch: the welcome, the options, checking an NSP, searching a
/// location and what this is. It has the card where the list goes and the bar along the bottom, and its widgets go with it.
/// </summary>
internal abstract class Page(MainWindow window)
{
    private readonly List<Widget> _widgets = [];

    protected MainWindow Window => window;

    /// <summary>What it says at the top, beside the way back.</summary>
    public abstract string Title { get; }

    /// <summary>Whether Back and Esc leave it. The welcome only goes with Start.</summary>
    public virtual bool CanGoBack => true;

    /// <summary>Its buttons, by name, for the tests. See <see cref="TestLayout"/>.</summary>
    public virtual (string name, Widget widget)[] Named => [];

    protected T Add<T>(T widget) where T : Widget
    {
        _widgets.Add(widget);
        return window.Add(widget);
    }

    protected int S(int value) => window.S(value);

    public abstract void Layout(Rect card, Rect bar);

    /// <summary>The bar's background is drawn already. What goes in the card, and in the bar beside the buttons, is the page's.</summary>
    public abstract void Paint(Gfx g, Rect card, Rect bar);

    public virtual bool OnKey(int key) => false;

    public virtual void OnWheel(int delta) { }

    /// <summary>Something it started on another thread has news.</summary>
    public virtual void OnWorker() { }

    /// <summary>It's being left: whatever it was doing stops, and whatever was typed is kept.</summary>
    public virtual void Leaving() { }

    public void RemoveWidgets()
    {
        foreach (var widget in _widgets)
            window.Remove(widget);
        _widgets.Clear();
    }

    /// <summary>The main button at the right end of the bar, as wide as Compress is, and the next one along to the left of it.</summary>
    protected int PlaceBarButtons(Rect bar, params Button[] fromTheRight)
    {
        int x = bar.Right - S(16);
        int y = bar.Y + (bar.H - S(36)) / 2;
        for (int i = 0; i < fromTheRight.Length; i++)
        {
            var button = fromTheRight[i];
            if (!button.Visible)
                continue;
            int w = i == 0 ? Math.Max(button.PreferredWidth(), S(176)) : button.PreferredWidth();
            x -= w;
            button.Bounds = new Rect(x, y, w, S(36));
            x -= S(8);
        }
        return x + S(8);
    }

    /// <summary>Words in the bar, between its left end and the buttons, in the middle of it if they fit on one line.</summary>
    protected void PaintBarText(Gfx g, Rect bar, int left, int right, string text, Rgb color)
    {
        var area = new Rect(left, bar.Y + S(12), Math.Max(right - S(24) - left, 0), bar.H - S(24));
        if (window.TextWidth(text, Fonts.Body) <= area.W)
            g.Text(text, new Rect(area.X, area.Y + (area.H - S(22)) / 2, area.W, S(22)), Fonts.Body, color, TextFlags.Line);
        else
            g.Text(text, area, Fonts.Small, color, TextFlags.Wrapped);
    }
}

/// <summary>Options as a page: one group, or several with a list of them down the side of the card. Checking an NSP is one too.</summary>
internal sealed class FormPage : Page
{
    private const int SidebarWidth = 200;

    private readonly string _title;
    private readonly OptionGroup[] _groups;
    private readonly IFormStore _store;
    private readonly OptionRows _rows;
    private readonly List<Button> _pages = [];
    private readonly List<Button> _actions = [];
    private readonly Button? _reset;
    private readonly ScrollMath _scroll = new();
    private int _page;
    private string? _actionError;
    private Rect _view;
    private Rect _sidebar;

    /// <param name="actions">From the right end of the bar, the first the main one. One that returns nothing goes back to the list.</param>
    /// <param name="run">Does what an action among the options is for.</param>
    /// <param name="outcome">How an action went, shown beside its button.</param>
    public FormPage(MainWindow window, string title, OptionGroup[] groups, IFormStore store, FormAction[] actions,
        Action<OptionSpec>? run = null, Func<OptionSpec, string?>? outcome = null) : base(window)
    {
        _title = title;
        _groups = groups;
        _store = store;
        _rows = new OptionRows(window, store, run, outcome);
        if (groups.Length > 1)
        {
            for (int i = 0; i < groups.Length; i++)
            {
                int page = i;
                _pages.Add(Add(new Button(groups[i].Title, ButtonStyle.Ghost, () => ShowPage(page)) { AlignLeft = true }));
            }
        }
        if (store is SettingsStore)
            _reset = Add(new Button("Reset this page", ButtonStyle.Ghost, ResetPage));
        foreach (var action in actions)
        {
            _actions.Add(Add(new Button(action.Text, action.Style, () =>
            {
                _rows.CommitFocused();
                if (_rows.Error is not null)
                    return;
                _actionError = action.Run();
                if (_actionError is null)
                    window.ClosePage();
                else
                    window.Invalidate();
            })));
        }
        ShowPage(0);
    }

    public override string Title => _title;

    public override (string name, Widget widget)[] Named =>
        [.. _actions.Select(a => (a.Text.ToLowerInvariant(), (Widget)a)), .. _reset is null ? [] : new[] { ("reset", (Widget)_reset) },
         .. _pages.Select((p, i) => ($"section_{i}", (Widget)p)), .. _rows.Named];

    private void ShowPage(int page)
    {
        _page = page;
        _actionError = null;
        _rows.Show(_groups[page].Options);
        _scroll.Measure(0, 0);
        _scroll.ScrollBy(int.MinValue / 2);
        Window.Relayout();
        Window.Invalidate();
    }

    private void ResetPage()
    {
        foreach (var option in _groups[_page].Options.Where(o => o.Kind != OptionKind.Action))
            _store.Set(option, "");
        ShowPage(_page);
    }

    public override void Leaving()
    {
        _rows.CommitFocused();
        _rows.Clear();
    }

    public override void OnWheel(int delta)
    {
        _scroll.ScrollBy(-delta * S(OptionRows.MinimumRowHeight) / 120);
        Window.Relayout();
        Window.Invalidate();
    }

    public override void Layout(Rect card, Rect bar)
    {
        int left = card.X;
        if (_pages.Count > 0)
        {
            _sidebar = new Rect(card.X, card.Y, S(SidebarWidth), card.H);
            for (int i = 0; i < _pages.Count; i++)
                _pages[i].Bounds = new Rect(card.X + S(10), card.Y + S(12) + i * S(38), S(SidebarWidth) - S(20), S(34));
            left = _sidebar.Right;
        }
        // Below the heading of the section, which stays where it is while the options scroll. With only the one, what it's called is at the top already.
        int heading = _pages.Count > 0 ? S(56) : S(10);
        _view = new Rect(left, card.Y + heading, card.Right - left, card.H - heading - S(2));
        int rowsLeft = _view.X + S(24);
        int rowsRight = Math.Min(_view.Right - S(28), rowsLeft + S(820));
        _scroll.Measure(_rows.Measure(rowsLeft, rowsRight) + S(8), _view.H);
        _rows.Place(_view.Y - _scroll.Offset, _view);

        int x = PlaceBarButtons(bar, [.. _actions]);
        if (_reset is not null)
            _reset.Bounds = new Rect(bar.X + S(16), bar.Y + (bar.H - S(36)) / 2, _reset.PreferredWidth(), S(36));
        _barTextRight = x;
    }

    private int _barTextRight;

    public override void Paint(Gfx g, Rect card, Rect bar)
    {
        var p = Theme.P;
        g.FillRound(card, S(10), p.Surface);
        if (_pages.Count > 0)
        {
            g.Fill(new Rect(_sidebar.Right - 1, card.Y + S(10), 1, card.H - S(20)), p.Border);
            for (int i = 0; i < _pages.Count; i++)
            {
                if (i != _page)
                    continue;
                var b = _pages[i].Bounds;
                g.FillRound(b, S(6), p.Hover);
                g.FillRound(new Rect(b.X, b.Y + S(8), S(3), b.H - S(16)), S(2), p.Accent);
            }
        }
        if (_pages.Count > 0)
        {
            g.Text(_groups[_page].Title, new Rect(_view.X + S(24), card.Y + S(14), _view.W - S(48), S(30)), Fonts.Heading, p.Text);
            g.Fill(new Rect(_view.X + S(16), _view.Y - 1, _view.W - S(32), 1), p.Border);
        }

        g.Clip(_view);
        _rows.Paint(g);
        g.ResetClip();
        _scroll.Paint(g, new Rect(card.Right - S(8), _view.Y + S(4), S(4), _view.H - S(8)), false);

        if ((_rows.Error ?? _actionError) is { } error)
        {
            int left = _reset is not null ? _reset.Bounds.Right + S(16) : bar.X + S(20);
            PaintBarText(g, bar, left, _barTextRight, error, p.Bad);
        }
    }
}

/// <summary>The first time it opens: what it's for and the few options most people want a say in, until Start.</summary>
internal sealed class WelcomePage : Page
{
    private readonly OptionRows _rows;
    private readonly Button _start;
    private readonly ScrollMath _scroll = new();
    private readonly Session _session;
    private Rect _view;
    private int _left;
    private int _width;

    public WelcomePage(MainWindow window, Session session) : base(window)
    {
        _session = session;
        _rows = new OptionRows(window, new SettingsStore(session), brief: true);
        _rows.Show(OptionCatalog.Welcome.Options);
        _start = Add(new Button("Start", ButtonStyle.Primary, window.ClosePage));
    }

    /// <summary>Said at the top of the window, where its name goes, so the card has room for everything without scrolling.</summary>
    public override string Title => OptionCatalog.Welcome.Title;
    public override bool CanGoBack => false;
    public override (string name, Widget widget)[] Named => [("start", _start)];

    /// <summary>Only Start, or games dropped on it, get here: closing the program on the welcome brings it back next time.</summary>
    public override void Leaving()
    {
        _rows.CommitFocused();
        _rows.Clear();
        _session.Settings.Welcomed = true;
        _session.Settings.Save();
    }

    public override void OnWheel(int delta)
    {
        _scroll.ScrollBy(-delta * S(OptionRows.MinimumRowHeight) / 120);
        Window.Relayout();
        Window.Invalidate();
    }

    /// <summary>What it is, the one thing most people don't know, standing out, and what to watch out for, down to the line under them.</summary>
    private int IntroHeight() =>
        S(20) + Window.TextHeight(OptionCatalog.WelcomeIntro, Fonts.Body, _width) + S(12)
        + Window.TextHeight(OptionCatalog.WelcomeTip, Fonts.Strong, _width) + S(12)
        + Window.TextHeight(OptionCatalog.WelcomeWarning, Fonts.Small, _width) + S(18);

    public override void Layout(Rect card, Rect bar)
    {
        PlaceBarButtons(bar, _start);
        _view = new Rect(card.X, card.Y + S(2), card.W, card.H - S(4));
        _width = Math.Min(card.W - S(64), S(760));
        _left = card.X + (card.W - _width) / 2;
        int rows = _rows.Measure(_left, _left + _width);
        int intro = IntroHeight();
        _scroll.Measure(intro + rows + S(6), _view.H);
        _rows.Place(card.Y + intro - _scroll.Offset, _view);
    }

    public override void Paint(Gfx g, Rect card, Rect bar)
    {
        var p = Theme.P;
        g.FillRound(card, S(10), p.Surface);
        g.Clip(_view);
        int y = card.Y + S(20) - _scroll.Offset;
        const TextFlags Wrapping = TextFlags.WordBreak | TextFlags.EditControl | TextFlags.NoPrefix;
        int introHeight = Window.TextHeight(OptionCatalog.WelcomeIntro, Fonts.Body, _width);
        g.Text(OptionCatalog.WelcomeIntro, new Rect(_left, y, _width, introHeight), Fonts.Body, p.SubText, Wrapping);
        y += introHeight + S(12);
        // The one thing to take away, in the accent, with a bar beside it.
        int tipHeight = Window.TextHeight(OptionCatalog.WelcomeTip, Fonts.Strong, _width);
        g.FillRound(new Rect(_left - S(12), y, S(3), tipHeight), S(2), p.Accent);
        g.Text(OptionCatalog.WelcomeTip, new Rect(_left, y, _width, tipHeight), Fonts.Strong, p.Text, Wrapping);
        y += tipHeight + S(12);
        int warningHeight = Window.TextHeight(OptionCatalog.WelcomeWarning, Fonts.Small, _width);
        g.Text(OptionCatalog.WelcomeWarning, new Rect(_left, y, _width, warningHeight), Fonts.Small, p.Warn, Wrapping);
        y += warningHeight + S(8);
        g.Fill(new Rect(_left, y, _width, 1), p.Border);
        _rows.Paint(g);
        g.ResetClip();
        _scroll.Paint(g, new Rect(card.Right - S(8), card.Y + S(4), S(4), card.H - S(8)), false);

        PaintBarText(g, bar, bar.X + S(20), _start.Bounds.X, _rows.Error ?? OptionCatalog.WelcomeLater, _rows.Error is null ? p.SubText : p.Bad);
    }
}

/// <summary>Looks through a location for game files, to pick which ones to add.</summary>
internal sealed class SearchPage : Page
{
    private static string? s_lastLocation;

    private readonly Action<List<string>> _add;
    private readonly TextField _location;
    private readonly TextField _filter;
    private readonly Button _browse;
    private readonly Button _go;
    private readonly FoundList _list;
    private readonly Button _selectAll;
    private readonly Button _addButton;
    private readonly object _gate = new();
    private readonly List<FoundFile> _found = [];
    private CancellationTokenSource? _stop;
    private volatile bool _searching;
    private bool _stopped;
    private int _refreshPending;
    private string _status = "";

    public SearchPage(MainWindow window, Action<List<string>> add) : base(window)
    {
        _add = add;
        _location = Add(new TextField("Folder or drive to search"));
        _location.Value = s_lastLocation ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Downloads");
        _browse = Add(new Button("Browse", ButtonStyle.Secondary, Browse));
        // Search, or Stop while it's searching, as a whole drive can take a while.
        _go = Add(new Button("Search", ButtonStyle.Secondary, () =>
        {
            if (_searching)
                StopSearch();
            else
                StartSearch();
        }));
        _filter = Add(new TextField("Filter by name"));
        _filter.Changed = ApplyFilter;
        _list = Add(new FoundList(UpdateAddButton));
        _selectAll = Add(new Button("Select all", ButtonStyle.Ghost, ToggleAll));
        _addButton = Add(new Button("Add", ButtonStyle.Primary, AddChosen));
        StartSearch();
    }

    public override string Title => "Search a location";
    public override (string name, Widget widget)[] Named => [("location", _location), ("search_go", _go), ("filter", _filter), ("add_chosen", _addButton), ("select_all", _selectAll)];

    public override bool OnKey(int key)
    {
        if (key == Win32.VK_RETURN && Window.Focused == _location)
        {
            StartSearch();
            return true;
        }
        return false;
    }

    public override void Leaving() => _stop?.Cancel();

    public override void OnWorker()
    {
        if (Interlocked.Exchange(ref _refreshPending, 0) == 1)
            ApplyFilter();
    }

    public override void Layout(Rect card, Rect bar)
    {
        int inset = S(20);
        int y = card.Y + inset;
        int right = card.Right - inset;
        int goWidth = _go.PreferredWidth();
        int browseWidth = _browse.PreferredWidth();
        _go.Bounds = new Rect(right - goWidth, y, goWidth, S(34));
        _browse.Bounds = new Rect(_go.Bounds.X - S(8) - browseWidth, y, browseWidth, S(34));
        _location.Bounds = new Rect(card.X + inset, y, _browse.Bounds.X - S(8) - card.X - inset, S(34));
        y += S(42);
        _filter.Bounds = new Rect(card.X + inset, y, card.W - inset * 2, S(34));
        y += S(46);
        _list.Bounds = new Rect(card.X + S(8), y, card.W - S(16), card.Bottom - S(8) - y);

        _barLeft = bar.X + S(16) + _selectAll.PreferredWidth() + S(8);
        _barRight = PlaceBarButtons(bar, _addButton);
        _selectAll.Bounds = new Rect(bar.X + S(16), bar.Y + (bar.H - S(36)) / 2, _selectAll.PreferredWidth(), S(36));
    }

    private int _barLeft;
    private int _barRight;

    public override void Paint(Gfx g, Rect card, Rect bar)
    {
        var p = Theme.P;
        g.FillRound(card, S(10), p.Surface);
        PaintBarText(g, bar, _barLeft + S(8), _barRight, _status, p.SubText);
    }

    private void Browse()
    {
        if (FileDialogs.OpenFolders(Window.Handle, "Choose where to search", multiple: false).FirstOrDefault() is not { } folder)
            return;
        _location.Value = folder;
        StartSearch();
    }

    private void StartSearch()
    {
        _stop?.Cancel();
        _stopped = false;
        string root = _location.Value.Trim().Trim('"');
        s_lastLocation = root;
        lock (_gate)
            _found.Clear();
        _list.SetFiles([]);
        if (!Directory.Exists(root))
        {
            _searching = false;
            UpdateAddButton();
            _status = root.Length > 0 ? $"'{root}' isn't a folder here." : "";
            Window.Invalidate();
            return;
        }

        var stop = new CancellationTokenSource();
        _stop = stop;
        _searching = true;
        UpdateAddButton();
        var worker = new Thread(() => Search(root, stop.Token)) { IsBackground = true, Name = "Search" };
        worker.Start();
    }

    private void StopSearch()
    {
        _stop?.Cancel();
        _searching = false;
        _stopped = true;
        UpdateAddButton();
    }

    private void Search(string root, CancellationToken token)
    {
        var options = new EnumerationOptions
        {
            RecurseSubdirectories = true,
            IgnoreInaccessible = true,
            MatchType = MatchType.Simple,
            MatchCasing = MatchCasing.CaseInsensitive,
            AttributesToSkip = FileAttributes.ReparsePoint | FileAttributes.Offline,
        };
        try
        {
            foreach (string path in Directory.EnumerateFiles(root, "*", options))
            {
                if (token.IsCancellationRequested)
                    return;
                if (!GameArchive.IsGameFile(path))
                    continue;
                long size;
                try
                {
                    size = new FileInfo(path).Length;
                }
                catch (IOException)
                {
                    continue;
                }
                bool compressed = Path.GetFileName(path).Contains("[LZ4]", StringComparison.OrdinalIgnoreCase);
                lock (_gate)
                    _found.Add(new FoundFile(path, size) { Chosen = !compressed });
                PostRefresh();
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // Whatever was found until now is still useful.
        }
        if (token.IsCancellationRequested)
            return;
        _searching = false;
        PostRefresh();
    }

    private void PostRefresh()
    {
        if (!Window.IsClosed && Interlocked.Exchange(ref _refreshPending, 1) == 0)
            Window.PostFromWorker();
    }

    private void ApplyFilter()
    {
        string filter = _filter.Value.Trim();
        List<FoundFile> files;
        lock (_gate)
            files = _found.Where(f => filter.Length == 0 || f.Path.Contains(filter, StringComparison.OrdinalIgnoreCase)).ToList();
        _list.SetFiles(files);
        UpdateAddButton();
    }

    private void UpdateAddButton()
    {
        _go.Text = _searching ? "Stop" : "Search";
        var visible = _list.Files;
        int chosen = visible.Count(f => f.Chosen);
        _addButton.Text = chosen == 1 ? "Add 1 file" : $"Add {chosen} files";
        _addButton.Enabled = chosen > 0;
        _selectAll.Text = visible.Count > 0 && chosen == visible.Count ? "Select none" : "Select all";
        long bytes = visible.Where(f => f.Chosen).Sum(f => f.Size);
        _status = (_searching ? "Searching…  " : _stopped ? "Stopped.  " : "") + $"{visible.Count} found" + (chosen > 0 ? $", {ProgressReporter.Format(bytes)} chosen" : "");
        Window.Relayout();
        Window.Invalidate();
    }

    private void ToggleAll()
    {
        var visible = _list.Files;
        bool all = visible.All(f => f.Chosen);
        foreach (var file in visible)
            file.Chosen = !all;
        UpdateAddButton();
    }

    private void AddChosen()
    {
        var chosen = _list.Files.Where(f => f.Chosen).Select(f => f.Path).ToList();
        if (chosen.Count == 0)
            return;
        Window.ClosePage();
        _add(chosen);
    }
}

/// <summary>What people most often need to know, a topic at a time with where to read the rest, and reporting a problem.</summary>
internal sealed class HelpPage : Page
{
    private const int SidebarWidth = 230;

    private readonly List<Button> _topics = [];
    private readonly Button _more;
    private readonly Button _report;
    private readonly Button _done;
    private readonly Func<string> _reportText;
    private int _topic;
    private string? _saved;
    private string? _failed;
    private Rect _sidebar;
    private Rect _view;
    private int _barTextRight;

    public HelpPage(MainWindow window, Func<string> reportText) : base(window)
    {
        _reportText = reportText;
        for (int i = 0; i < Help.Topics.Length; i++)
        {
            int topic = i;
            _topics.Add(Add(new Button(Help.Topics[i].Title, ButtonStyle.Ghost, () => ShowTopic(topic)) { AlignLeft = true }));
        }
        _more = Add(new Button("Read more online", ButtonStyle.Secondary, () => Explorer.OpenWebPage(Help.Topics[_topic].Url)));
        _report = Add(new Button("Report a problem", ButtonStyle.Secondary, Report));
        _done = Add(new Button("Done", ButtonStyle.Primary, window.ClosePage));
    }

    public override string Title => "Help";
    public override (string name, Widget widget)[] Named => [("done", _done), ("report", _report), ("more", _more), .. _topics.Select((t, i) => ($"topic_{i}", (Widget)t))];

    private void ShowTopic(int topic)
    {
        _topic = topic;
        Window.Relayout();
        Window.Invalidate();
    }

    /// <summary>Saved on the desktop and shown there, then the button takes people to where to post it.</summary>
    private void Report()
    {
        if (_saved is not null)
        {
            Explorer.OpenWebPage(Help.NewIssue);
            return;
        }
        try
        {
            string path = Help.SaveReport(_reportText());
            Help.ShowReport(path);
            _saved = $"Saved as {path}, with no keys in it. Post it, and what you were doing, as a new issue on GitLab.";
            _report.Text = "Open GitLab";
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            _failed = $"The report couldn't be saved: {e.Message}";
        }
        Window.Relayout();
        Window.Invalidate();
    }

    public override void Layout(Rect card, Rect bar)
    {
        _sidebar = new Rect(card.X, card.Y, S(SidebarWidth), card.H);
        for (int i = 0; i < _topics.Count; i++)
            _topics[i].Bounds = new Rect(card.X + S(10), card.Y + S(12) + i * S(38), S(SidebarWidth) - S(20), S(34));
        _view = new Rect(_sidebar.Right, card.Y, card.Right - _sidebar.Right, card.H);
        int width = Math.Min(_view.W - S(48), S(720));
        string text = Help.Topics[_topic].Text;
        int textTop = card.Y + S(14) + S(30) + S(16);
        int height = Window.TextHeight(text, Fonts.Body, width);
        _more.Bounds = new Rect(_view.X + S(24), textTop + height + S(18), _more.PreferredWidth(), S(36));
        _barTextRight = PlaceBarButtons(bar, _done, _report);
    }

    public override void Paint(Gfx g, Rect card, Rect bar)
    {
        var p = Theme.P;
        g.FillRound(card, S(10), p.Surface);
        g.Fill(new Rect(_sidebar.Right - 1, card.Y + S(10), 1, card.H - S(20)), p.Border);
        var selected = _topics[_topic].Bounds;
        g.FillRound(selected, S(6), p.Hover);
        g.FillRound(new Rect(selected.X, selected.Y + S(8), S(3), selected.H - S(16)), S(2), p.Accent);

        var topic = Help.Topics[_topic];
        int left = _view.X + S(24);
        int width = Math.Min(_view.W - S(48), S(720));
        g.Text(topic.Title, new Rect(left, card.Y + S(14), width, S(30)), Fonts.Heading, p.Text);
        int textTop = card.Y + S(14) + S(30) + S(16);
        int height = Window.TextHeight(topic.Text, Fonts.Body, width);
        g.Text(topic.Text, new Rect(left, textTop, width, height), Fonts.Body, p.Text, TextFlags.WordBreak | TextFlags.EditControl | TextFlags.NoPrefix);

        if ((_saved ?? _failed) is { } said)
            PaintBarText(g, bar, bar.X + S(20), _barTextRight, said, _saved is null ? p.Bad : p.SubText);
    }
}

/// <summary>What this is, which used to be a message box.</summary>
internal sealed class AboutPage : Page
{
    private const string Description = OptionCatalog.WelcomeIntro;

    private const string License = "Free software under the GNU General Public License, version 2.";

    private readonly Button _done;

    public AboutPage(MainWindow window) : base(window) => _done = Add(new Button("Done", ButtonStyle.Primary, window.ClosePage));

    public override string Title => "About";
    public override (string name, Widget widget)[] Named => [("done", _done)];

    public override void Layout(Rect card, Rect bar) => PlaceBarButtons(bar, _done);

    public override void Paint(Gfx g, Rect card, Rect bar)
    {
        var p = Theme.P;
        g.FillRound(card, S(10), p.Surface);
        int width = Math.Min(card.W - S(64), S(760));
        int left = card.X + (card.W - width) / 2;
        int y = card.Y + S(28);
        g.Text($"{AppInfo.Name} {AppInfo.Version}", new Rect(left, y, width, S(34)), Fonts.Heading, p.Text);
        y += S(34) + S(8);
        int h = Window.TextHeight(Description, Fonts.Body, width);
        g.Text(Description, new Rect(left, y, width, h), Fonts.Body, p.Text, TextFlags.WordBreak | TextFlags.EditControl | TextFlags.NoPrefix);
        y += h + S(12);
        g.Text(License, new Rect(left, y, width, S(22)), Fonts.Body, p.SubText, TextFlags.Line);
    }
}
