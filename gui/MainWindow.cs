namespace HacBrewPackLz;

/// <summary>The window people see: a list, and what can be done with it. Everything else is a click further away.</summary>
internal sealed class MainWindow : AppWindow
{
    private readonly Session _session;
    private readonly TitleList _list;
    private readonly Button _addFiles;
    private readonly Button _addFolder;
    private readonly Button _search;
    private readonly Button _clear;
    private readonly Button _options;
    private readonly Button _more;
    private readonly Button _chooseKeys;
    private readonly Button _analyze;
    private readonly Button _extract;
    private readonly Button _compress;
    private readonly Button _stop;
    private readonly Button _details;
    private readonly Button _showOutput;
    private readonly ProgressLine _progress;
    private readonly LogView _log;
    private int _refreshPending;
    private SessionSnapshot _state;
    private bool _showDetails;
    private bool _closeWhenIdle;
    private SessionActivity _lastActivity;

    public MainWindow(Session session)
    {
        _session = session;
        _state = session.Snapshot();
        CreateTopLevel(AppInfo.Name, 920, 620, null);

        _list = Add(new TitleList(row => _session.Remove(row), issue => _session.Remove(issue), Explorer.Show));
        _addFiles = Add(new Button("Add files", ButtonStyle.Secondary, AddFiles, Glyph.Add));
        _addFolder = Add(new Button("Add folder", ButtonStyle.Secondary, AddFolder, Glyph.Folder));
        _search = Add(new Button("Search a location", ButtonStyle.Secondary, OpenSearch, Glyph.Search));
        _clear = Add(new Button("Clear", ButtonStyle.Ghost, () => _session.RemoveAll()));
        _options = Add(new Button("Options", ButtonStyle.Ghost, OpenOptions, Glyph.Settings));
        _more = Add(new Button("", ButtonStyle.Ghost, OpenMore, Glyph.More));
        _chooseKeys = Add(new Button("Choose keys", ButtonStyle.Secondary, ChooseKeys));
        _details = Add(new Button("Details", ButtonStyle.Ghost, ToggleDetails));
        _analyze = Add(new Button("Analyze", ButtonStyle.Secondary, () => _session.Analyze()));
        _extract = Add(new Button("Extract", ButtonStyle.Secondary, () => _session.Extract()));
        _compress = Add(new Button("Compress", ButtonStyle.Primary, () => _session.Compress()));
        _stop = Add(new Button("Stop", ButtonStyle.Secondary, () => _session.Stop()));
        _showOutput = Add(new Button("Show in folder", ButtonStyle.Ghost, ShowLastOutput, Glyph.FolderOpen));
        _progress = Add(new ProgressLine());
        _log = Add(new LogView { Visible = false });

        session.Changed += () =>
        {
            if (Interlocked.Exchange(ref _refreshPending, 1) == 0)
                PostFromWorker();
        };
        DropTarget.Register(Handle, hover =>
        {
            _list.DropHover = hover;
            Invalidate();
        }, files => _session.AddInputs(files));

        Refresh();
        Relayout();
    }

    protected override (int width, int height) MinimumSize => (660, 460);

    protected override void OnMessageFromWorker()
    {
        Interlocked.Exchange(ref _refreshPending, 0);
        Refresh();
    }

    protected override void OnThemeChanged() => _log.ApplyTheme();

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

    protected override void OnClosed() => Win32.PostQuitMessage(0);

    protected override bool OnKey(int key)
    {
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
        string compressLabel = _session.Settings.Get("--nocompress") == "1" ? "Rebuild" : "Compress";
        bool layoutChanged = compressLabel != _compress.Text || state.Rows.Length > 0 != _state.Rows.Length > 0 || state.IsBusy != _state.IsBusy
            || _list.IsEmpty != (state.Rows.Length == 0 && state.Issues.Length == 0 && state.Notes.Length == 0) || (state.Log.Length > 0) != (_state.Log.Length > 0)
            || (state.KeyProblem is null) != (_state.KeyProblem is null) || (state.Summary is null) != (_state.Summary is null)
            || (state.LastOutput is null) != (_state.LastOutput is null) || (state.Issues.Length == 0) != (_state.Issues.Length == 0);

        // Work that's only reported in text is worth showing as it starts and ends. In between, the button decides.
        bool started = state.Activity != _lastActivity && (state.Activity is SessionActivity.Verifying or SessionActivity.Building
            || (state.Activity == SessionActivity.Analyzing && state.Rows.Length == 0));
        bool finished = _lastActivity is SessionActivity.Verifying or SessionActivity.Building && !state.IsBusy;
        if ((started || finished) && !_showDetails)
            ToggleDetails();
        _lastActivity = state.Activity;

        _state = state;
        _list.SetData(state);
        _log.SetLines(state.Log);
        _compress.Text = compressLabel;
        UpdateEnabled();
        TaskbarProgress.Set(Handle, state.Activity is SessionActivity.Compressing or SessionActivity.Extracting or SessionActivity.Building or SessionActivity.Verifying
            && state.Progress is { Total: > 0 } progress ? (double)progress.Done / progress.Total : null);
        if (layoutChanged)
            Relayout();
        Invalidate();

        if (_closeWhenIdle && !state.IsBusy)
            Win32.DestroyWindow(Handle);
    }

    private void UpdateEnabled()
    {
        bool idle = !_state.IsBusy;
        _addFiles.Enabled = _addFolder.Enabled = _search.Enabled = _options.Enabled = _more.Enabled = _clear.Enabled = idle;
        _analyze.Enabled = idle && _state.Rows.Any(r => r.NeedsEstimate);
        _extract.Enabled = idle && _state.Rows.Any(r => !r.IsDone(BatchMode.Extract));
        _compress.Enabled = idle && _state.Rows.Any(r => !r.IsDone(BatchMode.Convert));
    }

    protected override void Layout(int width, int height)
    {
        if (_list is null)
            return;

        int pad = S(20);
        int top = S(62);
        bool busy = _state.IsBusy;

        // Header
        int headerY = S(16);
        int buttonHeight = S(34);
        _more.Bounds = new Rect(width - pad - S(36), headerY, S(36), buttonHeight);
        int optionsWidth = _options.PreferredWidth();
        _options.Bounds = new Rect(_more.Bounds.X - optionsWidth - S(4), headerY, optionsWidth, buttonHeight);

        // Keys banner
        bool keysMissing = _state.KeyProblem is not null;
        _chooseKeys.Visible = keysMissing;
        if (keysMissing)
        {
            int chooseWidth = _chooseKeys.PreferredWidth();
            _chooseKeys.Bounds = new Rect(width - pad - S(12) - chooseWidth, top + S(11), chooseWidth, buttonHeight);
            top += S(56) + S(12);
        }

        // Bottom bar
        int barHeight = S(68);
        int barY = height - barHeight;
        _progress.Visible = busy;
        _progress.Bounds = new Rect(0, barY, width, S(3));

        int x = width - pad;
        void PlaceRight(Button button, bool visible)
        {
            button.Visible = visible;
            if (!visible)
                return;
            int w = button.PreferredWidth();
            x -= w;
            button.Bounds = new Rect(x, barY + (barHeight - S(36)) / 2, w, S(36));
            x -= S(8);
        }

        PlaceRight(_stop, busy);
        PlaceRight(_compress, !busy);
        PlaceRight(_extract, !busy);
        PlaceRight(_analyze, !busy);
        PlaceRight(_details, busy || _state.Log.Length > 0);
        PlaceRight(_showOutput, !busy && _state.LastOutput is not null);
        _statusRight = x;

        // Details drawer, which is only there while its button is, then the list takes what's left.
        int listBottom = barY - S(8);
        bool showLog = _showDetails && _details.Visible;
        if (showLog)
        {
            int logHeight = Math.Clamp((listBottom - top) / 2, S(100), S(220));
            _log.Bounds = new Rect(pad, listBottom - logHeight, width - pad * 2, logHeight);
            listBottom -= logHeight + S(10);
        }
        _log.Visible = showLog;

        _list.FooterHeight = _list.IsEmpty ? 0 : 56;
        _list.Bounds = new Rect(pad, top, width - pad * 2, listBottom - top);
        var card = _list.Bounds;

        // The buttons that add things sit in the middle of an empty list, or along the bottom of a full one.
        bool empty = _list.IsEmpty;
        int[] widths = [_addFiles.PreferredWidth(), _addFolder.PreferredWidth(), _search.PreferredWidth()];
        if (empty)
        {
            int total = widths.Sum() + S(8) * 2;
            int y = card.Y + card.H / 2 + S(22);
            int left = card.X + (card.W - total) / 2;
            _addFiles.Bounds = new Rect(left, y, widths[0], S(36));
            _addFolder.Bounds = new Rect(_addFiles.Bounds.Right + S(8), y, widths[1], S(36));
            _search.Bounds = new Rect(_addFolder.Bounds.Right + S(8), y, widths[2], S(36));
            _clear.Visible = false;
        }
        else
        {
            int y = card.Bottom - S(56) + (S(56) - S(34)) / 2;
            int left = card.X + S(12);
            _addFiles.Bounds = new Rect(left, y, widths[0], S(34));
            _addFolder.Bounds = new Rect(_addFiles.Bounds.Right + S(8), y, widths[1], S(34));
            _search.Bounds = new Rect(_addFolder.Bounds.Right + S(8), y, widths[2], S(34));
            _clear.Visible = true;
            int clearWidth = _clear.PreferredWidth();
            _clear.Bounds = new Rect(card.Right - S(12) - clearWidth, y, clearWidth, S(34));
        }
    }

    private int _statusRight;

    protected override void PaintWindow(Gfx g)
    {
        var p = Theme.P;
        int pad = S(20);
        int titleWidth = TextWidth(AppInfo.Name, Fonts.Title);
        g.Text(AppInfo.Name, new Rect(pad + S(4), S(16), titleWidth + S(4), S(34)), Fonts.Title, p.Text);
        g.Text(AppInfo.Version, new Rect(pad + S(4) + titleWidth + S(10), S(21), S(60), S(30)), Fonts.Small, p.Faint);

        if (_state.KeyProblem is not null)
        {
            var banner = new Rect(pad, S(62), ClientWidth - pad * 2, S(56));
            g.FillRound(banner, S(8), p.WarnSurface);
            g.Icon(Glyph.Warning, new Rect(banner.X + S(12), banner.Y, S(24), banner.H), 16, p.Warn);
            int textWidth = _chooseKeys.Bounds.X - banner.X - S(56);
            g.Text("Your keys are needed first", new Rect(banner.X + S(46), banner.Y + S(8), textWidth, S(20)), Fonts.Strong, p.Text);
            g.Text("Put prod.keys beside this program, or drop it on this window.", new Rect(banner.X + S(46), banner.Y + S(28), textWidth, S(18)), Fonts.Small, p.SubText);
        }

        PaintStatus(g);
    }

    private void PaintStatus(Gfx g)
    {
        var p = Theme.P;
        int barHeight = S(68);
        int barY = ClientHeight - barHeight;
        var (first, firstColor, firstFont, second) = StatusText();
        var area = new Rect(S(24), barY, Math.Max(_statusRight - S(36), 0), barHeight);
        bool twoLines = second.Length > 0;
        if (first.Length > 0)
            g.Text(first, area with { Y = barY + (twoLines ? S(13) : 0), H = twoLines ? S(22) : barHeight }, firstFont, firstColor);
        if (twoLines)
            g.Text(second, area with { Y = barY + (first.Length > 0 ? S(36) : 0), H = first.Length > 0 ? S(18) : barHeight }, Fonts.Small, p.SubText, TextFlags.Line);
    }

    private (string first, Rgb firstColor, Font firstFont, string second) StatusText()
    {
        var p = Theme.P;
        var s = _state;
        if (s.Activity == SessionActivity.Reading)
            return ("Reading files…", p.SubText, Fonts.Body, "");

        if (s.IsBusy)
        {
            string name = s.Activity switch
            {
                SessionActivity.Analyzing => "Analyzing",
                SessionActivity.Compressing => "Compressing",
                SessionActivity.Extracting => "Extracting",
                SessionActivity.Building => "Building",
                _ => "Checking",
            };
            string first = s.CurrentCount > 0 ? $"{name} {s.CurrentIndex} of {s.CurrentCount}: {s.CurrentTitle}" : name + "…";
            string second = "";
            if (s.Progress is { } progress)
            {
                _progress.Fraction = progress.Total > 0 ? (double)progress.Done / progress.Total : 1;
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
        if (s.Summary is not null)
        {
            var color = s.SummaryLevel switch { UiLevel.Success => p.Good, UiLevel.Warning => p.Warn, _ => p.Bad };
            return (s.Summary, color, Fonts.Strong, s.LastOutput ?? output);
        }

        var known = s.Rows.Where(r => r.Estimate is not null).ToList();
        if (known.Count > 0)
        {
            long before = known.Sum(r => r.InputBytes);
            long after = known.Sum(r => r.Estimate!.OutputBytes);
            long margin = (long)Math.Sqrt(known.Sum(r => (double)r.Estimate!.MarginBytes * r.Estimate.MarginBytes));
            string scope = known.Count == s.Rows.Length ? "" : $" for {known.Count} of {s.Rows.Length} titles";
            string change = after <= before ? $"{TitleList.Percent(before, after)} smaller" : $"{TitleList.Percent(before, after).TrimStart('+')} larger";
            string about = margin > 0 ? "about " : "";
            string estimate = margin > 0 ? $"Estimate, give or take {ProgressReporter.Format(margin)}. " : "";
            return ($"{ProgressReporter.Format(before)} to {about}{ProgressReporter.Format(after)}, {change}{scope}", p.Text, Fonts.Strong, $"{estimate}Nothing has been written.  {output}.");
        }

        return s.Rows.Length > 0
            ? ($"{s.Rows.Length} title{(s.Rows.Length == 1 ? "" : "s")}, {ProgressReporter.Format(s.Rows.Sum(r => r.InputBytes))}", p.Text, Fonts.Strong, $"Analyze shows how small they'd get, without writing anything.  {output}.")
            : ("", p.Text, Fonts.Body, output + ".");
    }

    private void AddFiles()
    {
        var files = FileDialogs.OpenFiles(Handle, "Add game files", "Game files", GameArchive.DialogFilter, multiple: true);
        if (files.Count > 0)
            _session.AddInputs(files);
    }

    private void AddFolder()
    {
        var folders = FileDialogs.OpenFolders(Handle, "Add folders to search for game files", multiple: true);
        if (folders.Count > 0)
            _session.AddInputs(folders);
    }

    private void OpenSearch() => new SearchWindow(this, files => _session.AddInputs(files)).ShowModalOver(this);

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
        new FormWindow(this, "Options", OptionCatalog.GeneralGroups, store, [new FormAction("Done", ButtonStyle.Primary, () => null)]).ShowModalOver(this);
    }

    private void OpenMore()
    {
        var items = new (string, char, Action)[]
        {
            ("Build from folders…", Glyph.Folder, OpenBuild),
            ("Check an NSP…", Glyph.Check, OpenVerify),
            ("About", Glyph.Info, ShowAbout),
        };
        var anchor = _more.Bounds with { X = _more.Bounds.Right - S(210), W = S(210) };
        _ = new PopupList(this, anchor, items);
    }

    private void OpenBuild()
    {
        var store = new SettingsStore(_session);
        var actions = new[]
        {
            new FormAction("Estimate size", ButtonStyle.Secondary, () =>
            {
                _session.EstimateBuild();
                if (!_showDetails)
                    ToggleDetails();
                return null;
            }),
            new FormAction("Build", ButtonStyle.Primary, () =>
            {
                _session.Build();
                return null;
            }),
        };
        new FormWindow(this, "Build from folders", [OptionCatalog.BuildFolders, OptionCatalog.BuildTitle, OptionCatalog.Compression, OptionCatalog.Output, OptionCatalog.Keys, OptionCatalog.Versions], store, actions).ShowModalOver(this);
    }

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
        new FormWindow(this, "Check an NSP", [group], store, actions).ShowModalOver(this);
    }

    private static string? EmptyToNull(string value) => value.Length > 0 ? value : null;

    private void ShowAbout() => Win32.MessageBoxW(Handle,
        $"{AppInfo.Name} {AppInfo.Version}\n\nBuilds NSP files, and converts NSP, NSZ, XCI and XCZ files to them, with the game data LZ4 compressed through the NCA compression layer. Your original files are never changed.\n\nFree software under the GNU General Public License, version 2.",
        $"About {AppInfo.Name}", Win32.MB_OK | Win32.MB_ICONINFORMATION);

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
