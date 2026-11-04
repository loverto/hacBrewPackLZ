using System.Text;

namespace HacBrewPackLz;

/// <summary>
/// The screen people get by double clicking the program or dropping files on it. It takes over the whole window and
/// draws every row to fit the window's current size, so resizing just draws it again. It stays open until told to quit.
/// </summary>
internal sealed class Tui
{
    private const int MinimumWidth = 30;
    private const int MinimumHeight = 9;
    private const int Margin = 2;
    private const int PasteLength = 4;

    private enum View
    {
        Titles,
        Job,
        Options,
        Help,

        /// <summary>The first time it opens: what it's for and the few options most people want a say in, as on the Switch.</summary>
        Welcome,
    }

    private enum Prompt
    {
        None,
        Path,
        Check,
        Menu,
        ConfirmStop,
        ConfirmQuit,
        NoUpdate,
        EditOption,
    }

    private readonly Session _session = new();
    private readonly List<OptionSpec> _allOptions;
    private readonly List<OptionSpec> _welcomeOptions;

    /// <summary>The end of the welcome, as the last thing on it.</summary>
    private static readonly OptionSpec StartSpec = new("start", "Start", OptionKind.Action, 0, OptionCatalog.WelcomeLater) { Verb = "Start" };

    /// <summary>What the options screen goes through: all of them, or the welcome's few.</summary>
    private List<OptionSpec> _options => _view == View.Welcome ? _welcomeOptions : _allOptions;
    private View _view;
    private Prompt _prompt;
    private string _input = "";
    private int _promptRow;
    private int _menuSelected;
    private int _menuFirst;
    private int _menuColumnRows = 1;
    private string? _message;
    private int _selected;
    private int _optionSelected;
    private int _titlesFirst;
    private int _optionsFirst;
    private int _helpScroll;
    private int _width;
    private int _height;
    private string[] _shown = [];
    private volatile bool _dirty = true;
    private const int SpinnerStep = 120;
    private bool _spinning;
    private long _spinnerFrame;
    private bool _quit;
    /// <summary>The job screen's technical lines, such as each NCA written, which are only shown when asked for, as behind the GUI's Details.</summary>
    private bool _showDetails;

    private Tui()
    {
        _allOptions = OptionCatalog.GeneralGroups.SelectMany(g => g.Options).ToList();
        _welcomeOptions = [.. OptionCatalog.Welcome.Options, StartSpec];
        _session.Changed += () => _dirty = true;
        // It only comes the once, however it's left: everything on it is under Options too.
        // Only leaving it counts as having seen it: quitting from it brings it back next time, as in the GUI.
        if (!_session.Settings.Welcomed)
            _view = View.Welcome;
    }

    public static int Run(IReadOnlyList<string> inputs)
    {
        var tui = new Tui();
        Ui.Sink = tui._session;
        if (inputs.Count > 0)
            tui._session.AddInputs(inputs);
        tui.Loop();
        return 0;
    }

    private void Loop()
    {
        uint? inputMode = Terminal.DisableSelection();
        Console.TreatControlCAsInput = true;
        Console.Title = AppInfo.Name;
        AppDomain.CurrentDomain.ProcessExit += (_, _) => LeaveScreen(inputMode);
        Console.Out.Write("\x1b[?1049h\x1b[?7l\x1b[?25l\x1b[2J\x1b[H");
        try
        {
            while (!_quit)
            {
                ReadKeys();
                var size = (Terminal.Width, Terminal.Height);
                // The spinner turns on its own, so it can be seen that reading hasn't stuck.
                if (_spinning && Environment.TickCount64 / SpinnerStep != _spinnerFrame)
                    _dirty = true;
                if (size != (_width, _height) || _dirty)
                    Draw(size.Width, size.Height);
                Thread.Sleep(30);
            }
        }
        finally
        {
            _session.Dispose();
            LeaveScreen(inputMode);
        }
    }

    private static void LeaveScreen(uint? inputMode)
    {
        Console.Out.Write($"\x1b[?25h\x1b[?7h\x1b[?1049l{Sgr.Reset}");
        Terminal.ShowScrollBars(true);
        Terminal.RestoreInputMode(inputMode);
    }

    private void Draw(int width, int height)
    {
        _dirty = false;
        _spinning = false;
        _spinnerFrame = Environment.TickCount64 / SpinnerStep;
        var snapshot = _session.Snapshot();
        if (_view == View.Job && !IsLongJob(snapshot.Activity) && snapshot.Summary is null && !snapshot.IsBusy)
            _view = View.Titles;

        // One cell is left free so nothing can ever touch the right edge while the window is being resized.
        int usable = width - 1;
        List<string> rows = width < MinimumWidth || height < MinimumHeight
            ? [new Line(usable).Add(AppInfo.Name + ": make this window larger", Sgr.Dim).ToString()]
            : _view switch
            {
                View.Job => DrawJob(snapshot, usable, height),
                View.Options or View.Welcome => DrawOptions(usable, height),
                View.Help => DrawHelp(usable, height),
                _ => DrawTitles(snapshot, usable, height),
            };

        var output = new StringBuilder();
        if (width != _width || height != _height)
        {
            Terminal.ShowScrollBars(false);
            output.Append("\x1b[2J");
            _shown = new string[height];
            _width = width;
            _height = height;
        }
        for (int y = 0; y < height; y++)
        {
            string row = y < rows.Count ? rows[y] : "";
            if (row != _shown[y])
            {
                output.Append($"\x1b[{y + 1};1H\x1b[K").Append(row);
                _shown[y] = row;
            }
        }

        bool editing = _prompt is Prompt.Path or Prompt.Check or Prompt.EditOption;
        if (editing)
        {
            int column = Math.Min(Margin + Terminal.DisplayWidth(PromptQuestion()) + 2 + Terminal.DisplayWidth(_input), usable - 1);
            output.Append($"\x1b[{_promptRow + 1};{column + 1}H\x1b[?25h");
        }
        else
        {
            output.Append("\x1b[?25l");
        }
        Console.Out.Write(output.ToString());
    }

    /// <summary>
    /// The first row to show, moved only as far as it takes to keep the selected row on screen. Moving the selection
    /// then changes two rows rather than all of them, which a console window redraws a lot faster.
    /// </summary>
    private static int KeepInView(int first, int selected, int visible, int count) =>
        Math.Clamp(Math.Clamp(first, selected - visible + 1, selected), 0, Math.Max(count - visible, 0));

    /// <summary>What the list leaves out, or shows that it would otherwise leave out, as the GUI says under its list. U shows it, or hides it again.</summary>
    private static List<string> HiddenNotes(SessionSnapshot s)
    {
        var notes = new List<string>();
        if (s.IsBusy)
            return notes;
        bool anyHidden = AnyHidden(s);
        void Note(int hidden, int shown, string one, string many)
        {
            int count = hidden > 0 ? hidden : shown;
            if (count == 0)
                return;
            string what = string.Format(count == 1 ? one : many, count, hidden > 0 ? "hidden" : "shown");
            string key = hidden > 0 ? $" U shows {(count == 1 ? "it" : "them")}." : anyHidden ? "" : $" U hides {(count == 1 ? "it" : "them")} again.";
            notes.Add(what + key);
        }
        Note(s.HiddenCompressed, s.ShownCompressed, "{0} already compressed game is {1}.", "{0} already compressed games are {1}.");
        Note(s.HiddenUnusable, s.ShownUnusable, "{0} file found in folders can't be used, and is {1}.", "{0} files found in folders can't be used, and are {1}.");
        Note(s.HiddenSmall, s.ShownSmall, "{0} game under 1 MB is {1}.", "{0} games under 1 MB are {1}.");
        return notes;
    }

    private static bool AnyHidden(SessionSnapshot s) => s.HiddenCompressed > 0 || s.HiddenUnusable > 0 || s.HiddenSmall > 0;

    private static bool AnyShown(SessionSnapshot s) => s.ShownCompressed > 0 || s.ShownUnusable > 0 || s.ShownSmall > 0;

    private static string HiddenLabel(SessionSnapshot s) => AnyHidden(s) ? "Show what's hidden" : "Hide those again";

    /// <summary>Everything hidden comes into view, or with nothing hidden, whatever was shown goes again.</summary>
    private void ToggleHidden(SessionSnapshot s)
    {
        bool show = AnyHidden(s);
        foreach (var (flag, hidden, shown) in new[] { ("--showcompressed", s.HiddenCompressed, s.ShownCompressed), ("--showunusable", s.HiddenUnusable, s.ShownUnusable), ("--hidesmall", s.HiddenSmall, s.ShownSmall) })
        {
            if (show ? hidden > 0 : shown > 0)
                _session.ShowHidden(flag, show);
        }
    }

    private static bool IsLongJob(SessionActivity activity) =>
        activity is SessionActivity.Compressing or SessionActivity.Extracting or SessionActivity.Verifying;

    // ---------------------------------------------------------------------------------------------------------------
    // Shared parts of the screen

    private static void Header(List<string> rows, int width, string right, string rightStyle)
    {
        rows.Add("");
        rows.Add(new Line(width).To(Margin).Add(AppInfo.Name, Sgr.Title).Add("  ").Add(AppInfo.Version, Sgr.Dim).Right(right, rightStyle).ToString());
        rows.Add(RuleRow(width));
    }

    private static string RuleRow(int width) =>
        new Line(width).To(Margin).Add(new string(Terminal.Rule, Math.Max(width - Margin * 2, 0)), Sgr.Dim).ToString();

    private static void Pad(List<string> rows, int upTo)
    {
        while (rows.Count < upTo)
            rows.Add("");
    }

    /// <summary>Key hints. In a narrow window the middle ones go first, and the last one, usually how to leave, always stays.</summary>
    private static string Hints(int width, params (string key, string label)[] hints) => HintRows(width, 1, hints)[0];

    /// <summary>
    /// The keys to press, over as many rows as it takes up to <paramref name="maxRows"/>. Only when that isn't enough
    /// are any left out, from the end but always keeping the last, which is how to leave.
    /// </summary>
    private static List<string> HintRows(int width, int maxRows, params (string key, string label)[] hints) => HintRows(width, maxRows, false, hints);

    private static List<string> HintRows(int width, int maxRows, bool emphasizeFirst, params (string key, string label)[] hints)
    {
        const int Gap = 3;
        static int Cells((string key, string label) hint) => Terminal.DisplayWidth(hint.key) + 1 + Terminal.DisplayWidth(hint.label);

        int room = width - Margin * 2;
        List<List<(string key, string label)>> Pack(List<(string key, string label)> shown)
        {
            var rows = new List<List<(string key, string label)>> { new() };
            int used = 0;
            foreach (var hint in shown)
            {
                if (rows[^1].Count > 0 && used + Gap + Cells(hint) > room)
                {
                    rows.Add([]);
                    used = 0;
                }
                used += (rows[^1].Count > 0 ? Gap : 0) + Cells(hint);
                rows[^1].Add(hint);
            }
            return rows;
        }

        var shown = hints.ToList();
        var packed = Pack(shown);
        while (packed.Count > maxRows && shown.Count > 1)
        {
            shown.RemoveAt(shown.Count - 2);
            packed = Pack(shown);
        }

        return packed.Select(row =>
        {
            var line = new Line(width).To(Margin);
            for (int i = 0; i < row.Count; i++)
            {
                if (i > 0)
                    line.Add(new string(' ', Gap));
                bool next = ReferenceEquals(row, packed[0]) && i == 0 && emphasizeFirst;
                line.Add(row[i].key, Sgr.Accent).Add(" " + row[i].label, next ? Sgr.Strong : "");
            }
            return line.ToString();
        }).ToList();
    }

    // ---------------------------------------------------------------------------------------------------------------
    // The list of titles

    private List<string> DrawTitles(SessionSnapshot s, int width, int height)
    {
        var rows = new List<string>();
        int ticked = s.Rows.Count(r => r.Selected);
        string games = $"{s.Rows.Length} game{(s.Rows.Length == 1 ? "" : "s")}";
        string keyState = s.KeyProblem is not null ? "keys not found" : s.Rows.Length == 0 ? "" : ticked == s.Rows.Length ? games : $"{games}, {ticked} ticked";
        Header(rows, width, keyState, s.KeyProblem is not null ? Sgr.Warn : Sgr.Dim);

        // Only the keys for what comes next are along the bottom. The rest are in the menu, which opens upwards over the
        // end of the list.
        var hints = HintRows(width, 2, !s.IsBusy && _prompt == Prompt.None && s.Rows.Length > 0, TitleHints(s));
        int footer = height - 4 - hints.Count;
        if (s.Rows.Length == 0 && s.Issues.Length == 0)
            DrawEmpty(rows, s, width, footer);
        else
            DrawTable(rows, s, width, footer);

        Pad(rows, footer);
        if (_prompt == Prompt.Menu)
        {
            var menu = MenuRows(MenuItems(s), width, footer - 3);
            rows.RemoveRange(rows.Count - menu.Count, menu.Count);
            rows.AddRange(menu);
        }
        _promptRow = rows.Count;
        rows.AddRange(StatusRows(s, width));
        rows.Add(RuleRow(width));
        rows.AddRange(hints);
        rows.Add("");
        return rows;
    }

    private (string key, string label)[] TitleHints(SessionSnapshot s)
    {
        if (s.IsBusy)
            return [("Esc", "Stop")];
        switch (_prompt)
        {
            case Prompt.Path:
                return [("Enter", "Add"), ("Esc", "Cancel")];
            case Prompt.Check:
                return [("Enter", "Check"), ("Esc", "Cancel")];
            case Prompt.ConfirmQuit:
                return [("Y", "Quit"), ("N", "Stay")];
            case Prompt.NoUpdate:
                return [("U", "Untick them"), ("R", "Repack them too"), ("Esc", "Cancel")];
            case Prompt.Menu:
                return [("Enter", "Choose"), ("Esc", "Close")];
        }

        // With every game hidden, bringing them back is what comes next.
        if (s.Rows.Length == 0 && AnyHidden(s))
            return [("U", HiddenLabel(s)), ("P", "Add a path"), ("O", "Options"), ("M", "More"), ("Q", "Quit")];
        if (s.Rows.Length == 0)
            return [("P", "Add a path"), ("O", "Options"), ("M", "More"), ("Q", "Quit")];
        var hints = new List<(string key, string label)>();
        if (s.Rows.Any(r => r.LeftToCompress(Compressing)))
            hints.Add(("C", CompressLabel()));
        else if (SendNext(s))
            hints.Add(("S", "Send to Switch"));
        // Only while a ticked game can use it.
        if (s.Rows.Any(r => r.Selected && r.NeedsEstimate && !r.IsCompressed))
            hints.Add(("A", "Analyze"));
        if (!s.Rows.Any(r => r.LeftToCompress(Compressing)) && OutputToShow(s) is not null)
            hints.Add(("F", "Show in folder"));
        hints.AddRange([("Space", "Tick"), ("O", "Options"), ("M", "More"), ("Q", "Quit")]);
        return hints.ToArray();
    }

    /// <summary>Everything else that can be done right now, with the key that does it straight away.</summary>
    private List<(string key, string label)> MenuItems(SessionSnapshot s)
    {
        var items = new List<(string key, string label)>();
        if (s.Rows.Length > 0)
            items.AddRange([("S", "Send to Switch"), ("E", "Extract to folders")]);
        if (OutputToShow(s) is not null)
            items.Add(("F", "Show in folder"));
        if (s.Rows.Length > 0)
            items.AddRange([("T", s.Rows.All(r => r.Selected) ? "Untick all" : "Tick all"), ("D", "Take this one off the list")]);
        if (AnyHidden(s) || AnyShown(s))
            items.Add(("U", HiddenLabel(s)));
        items.AddRange([("P", "Add a path"), ("V", "Check an NSP")]);
        if (s.Rows.Length > 0 || s.Issues.Length > 0)
            items.Add(("X", "Clear the list"));
        items.AddRange([("R", "Report a problem"), ("H", "Help")]);
        return items;
    }

    /// <summary>
    /// The menu in as many columns as fit across the window, filled from the top down so related items stay together.
    /// Only in a window too short for it does it scroll.
    /// </summary>
    private List<string> MenuRows(List<(string key, string label)> items, int width, int room)
    {
        const int Gap = 3;
        int labelWidth = items.Max(i => Terminal.DisplayWidth(i.label));
        int cellWidth = Margin + 3 + labelWidth + Gap;
        int columns = Math.Clamp((width - Margin - (Margin + 3 + labelWidth)) / cellWidth + 1, 1, items.Count);
        _menuColumnRows = (items.Count + columns - 1) / columns;
        columns = (items.Count + _menuColumnRows - 1) / _menuColumnRows;

        _menuSelected = Math.Clamp(_menuSelected, 0, items.Count - 1);
        int visible = Math.Clamp(room - 1, 1, _menuColumnRows);
        _menuFirst = KeepInView(_menuFirst, _menuSelected % _menuColumnRows, visible, _menuColumnRows);
        var rows = new List<string> { RuleRow(width) };
        for (int row = _menuFirst; row < _menuFirst + visible; row++)
        {
            var line = new Line(width);
            for (int column = 0; column < columns; column++)
            {
                int i = column * _menuColumnRows + row;
                if (i >= items.Count)
                    break;
                bool chosen = i == _menuSelected;
                int x = column * cellWidth;
                line.To(x).Add(chosen ? Terminal.Pointer.ToString() : " ", Sgr.Accent).To(x + Margin)
                    .Add(items[i].key, Sgr.Accent).To(x + Margin + 3).Add(items[i].label, chosen ? Sgr.Strong : "");
            }
            rows.Add(line.ToString());
        }
        return rows;
    }

    /// <summary>Everything ticked is compressed already, so what's left is putting it on the Switch.</summary>
    private bool SendNext(SessionSnapshot s) =>
        !s.Rows.Any(r => r.LeftToCompress(Compressing)) && s.Rows.Any(r => r.Selected && (r.IsDone(BatchMode.Convert) || r.IsCompressed));

    private bool Compressing => _session.Settings.Get("--nocompress") != "1";

    private string CompressLabel() => _session.Settings.Get("--nocompress") == "1" ? "Repack" : "Compress";

    /// <summary>What's being asked for, ahead of what's typed.</summary>
    private string PromptQuestion() => _prompt != Prompt.Check ? "" : "NSP to check ";

    private void StartCompressing()
    {
        if (_session.Compress())
            _view = View.Job;
        else
            _message = _session.Snapshot().Rows.Any(r => r.Selected) ? "Those are all compressed already." : "Nothing is ticked. Press Space to tick a game.";
    }

    private static void DrawEmpty(List<string> rows, SessionSnapshot s, int width, int bottom)
    {
        var message = new List<(string text, string style)>();
        if (s.KeyProblem is not null)
        {
            message.Add(("Your keys are needed first", Sgr.Warn));
            message.Add(("", ""));
            message.Add(("Put prod.keys beside this program, or drop it on this window.", ""));
            message.Add(("", ""));
            message.Add(("", ""));
        }
        message.Add(("Drop game files or folders on this window", Sgr.Strong));
        message.Add(("", ""));
        message.Add(("NSP, NSZ, XCI and XCZ. Your originals are never changed.", Sgr.Dim));
        var hidden = HiddenNotes(s);
        if (hidden.Count > 0)
        {
            message.Add(("", ""));
            message.AddRange(hidden.Select(note => (note, "")));
        }

        // Each line wraps, centred, rather than being cut short in a narrow window.
        var lines = message.SelectMany(m => m.text.Length == 0 ? [("", "")] : Terminal.Wrap(m.text, width - Margin * 2).Select(row => (row, m.style))).ToList();
        int top = rows.Count + Math.Max((bottom - rows.Count - lines.Count) / 2, 0);
        Pad(rows, top);
        foreach (var (text, style) in lines)
        {
            if (rows.Count >= bottom)
                break;
            rows.Add(new Line(width).To((width - Terminal.DisplayWidth(text)) / 2).Add(text, style).ToString());
        }
    }

    private void DrawTable(List<string> rows, SessionSnapshot s, int width, int bottom)
    {
        const int SavedColumn = 7;
        const int AfterColumn = 11;
        const int NowColumn = 11;
        bool showNow = width >= 60;
        bool showSaved = width >= 45;
        int right = width - Margin;
        int savedStart = right - (showSaved ? SavedColumn : 0);
        int afterStart = savedStart - AfterColumn;
        int nowStart = afterStart - (showNow ? NowColumn : 0);

        string Row(string pointer, string tick, string name, string nameStyle, string detail, string now, string after, string afterStyle, string saved, string savedStyle)
        {
            var line = new Line(width).Add(pointer, Sgr.Accent).To(Margin);
            if (tick.Length > 0)
                line.Add(tick, Sgr.Accent).Add(" ");
            line.Add(Terminal.Fit(name, nowStart - line.Used - 1), nameStyle);
            if (detail.Length > 0 && line.Used + 3 < nowStart)
                line.Add("  ").Add(Terminal.Fit(detail, nowStart - line.Used - 1), Sgr.Dim);
            if (showNow)
                line.To(afterStart - now.Length).Add(now, Sgr.Dim);
            line.To(savedStart - Terminal.DisplayWidth(after)).Add(after, afterStyle);
            if (showSaved)
                line.To(right - saved.Length).Add(saved, savedStyle);
            return line.ToString();
        }

        _selected = Math.Clamp(_selected, 0, Math.Max(s.Rows.Length - 1, 0));
        rows.Add(Row("", "", "Game", Sgr.Dim, "", "Now", "After", Sgr.Dim, "Saved", Sgr.Dim));

        // What there is to know about the title the pointer's on, as the GUI has behind each row's info button, what's hidden, and
        // whatever needs saying about files that can't be used, each wrapped. Room is kept below the rows and the total for all of
        // it, and for the longest notes any title has, so the list doesn't jump about while moving through it. Only a window too
        // short for that and a few rows cuts it short.
        int noteWidth = width - Margin * 2 - 2;
        List<string> Wrapped(IEnumerable<string> texts) => texts.SelectMany(t => Terminal.Wrap(t, noteWidth, 2)).ToList();
        var hiddenRows = Wrapped(HiddenNotes(s));
        var issueRows = Wrapped(s.Issues.Select(i => i.Message));
        int titleNotes = s.IsBusy ? 0 : s.Rows.Select(r => Wrapped(r.Notes).Count).DefaultIfEmpty(0).Max();
        int noteRows = titleNotes + hiddenRows.Count;
        int reserve = (s.Rows.Length > 1 ? 2 : 0) + (noteRows > 0 ? noteRows + 1 : 0) + (issueRows.Count > 0 ? issueRows.Count + 1 : 0);
        int visible = Math.Max(bottom - rows.Count - reserve, Math.Min(s.Rows.Length, 3));
        int first = _titlesFirst = KeepInView(_titlesFirst, _selected, visible, s.Rows.Length);
        for (int i = first; i < Math.Min(first + visible, s.Rows.Length) && rows.Count < bottom; i++)
        {
            var row = s.Rows[i];
            bool chosen = i == _selected && !s.IsBusy;
            var (after, afterStyle, saved, savedStyle) = RowResult(row);
            string nameStyle = chosen ? Sgr.Strong : row.Selected ? "" : Sgr.Dim;
            rows.Add(Row(chosen ? Terminal.Pointer.ToString() : "", row.Selected ? "[x]" : "[ ]", row.Name, nameStyle, row.DetailWithEstimate, ProgressReporter.Format(row.InputBytes), after, row.Selected ? afterStyle : Sgr.Dim, saved, row.Selected ? savedStyle : Sgr.Dim));
        }

        if (s.Rows.Length > 1 && rows.Count < bottom - 1 && s.Rows.Any(r => r.AfterBytes is not null))
        {
            var known = s.Rows.Where(r => r.Selected && r.AfterBytes is not null).ToList();
            long before = known.Sum(r => r.InputBytes);
            long after = known.Sum(r => r.AfterBytes!.Value);
            rows.Add(RuleRow(width));
            rows.Add(Row("", "", known.Count == s.Rows.Length ? "All games" : $"{known.Count} of {s.Rows.Length} games", "", "",
                ProgressReporter.Format(before), ProgressReporter.Format(after), "", Percent(before, after), Sgr.Good));
        }

        var notes = s.Rows.Length > 0 && !s.IsBusy ? Wrapped(s.Rows[_selected].Notes) : [];
        notes.AddRange(hiddenRows);
        AddBlock(notes, Sgr.Dim);
        AddBlock(issueRows, Sgr.Warn);

        // A blank row and then the lines, the last one that fits saying with an ellipsis that there's more.
        void AddBlock(List<string> lines, string style)
        {
            if (lines.Count == 0 || rows.Count >= bottom - 1)
                return;
            rows.Add("");
            for (int i = 0; i < lines.Count && rows.Count < bottom; i++)
            {
                string text = lines[i];
                if (rows.Count == bottom - 1 && i < lines.Count - 1)
                    text = Terminal.Fit(text.TrimEnd() + Terminal.Ellipsis, noteWidth);
                rows.Add(new Line(width).To(Margin).Add(text, style).ToString());
            }
        }
    }

    private static (string after, string afterStyle, string saved, string savedStyle) RowResult(TitleRow row)
    {
        switch (row.State)
        {
            case RowState.Working:
                return ("working", Sgr.Accent, "", "");
            case RowState.Failed:
                return ("failed", Sgr.Bad, "", "");
            case RowState.Done when row.DoneAs == BatchMode.Extract:
                return ("extracted", Sgr.Good, "", "");
            case RowState.Done:
                return (ProgressReporter.Format(row.OutputBytes), Sgr.Good, Percent(row.InputBytes, row.OutputBytes), Sgr.Good);
        }
        if (row.Estimate is not { } estimate)
            return ("", "", "", "");
        string prefix = estimate.MarginBytes > 0 ? "~" : "";
        return (prefix + ProgressReporter.Format(estimate.OutputBytes), "", Percent(estimate.InputBytes, estimate.OutputBytes), estimate.SavedBytes >= 0 ? Sgr.Good : Sgr.Warn);
    }

    private static string Percent(long before, long after)
    {
        if (before <= 0)
            return "";
        double saved = (before - after) * 100.0 / before;
        return saved >= 0 ? $"{saved:0}%" : $"+{-saved:0}%";
    }

    /// <summary>
    /// What's going on, in two rows above the keys: a line that says it, and a word more about it below, as the GUI's
    /// panel has. A question being asked takes the first row.
    /// </summary>
    private List<string> StatusRows(SessionSnapshot s, int width)
    {
        var (first, firstStyle, second) = StatusText(s);
        var top = new Line(width).To(Margin);
        if (_prompt is Prompt.Path or Prompt.Check)
            top.Add(PromptQuestion(), Sgr.Strong).Add("> ", Sgr.Accent).Add(_input);
        else if (first.Length > 0)
            top.Add(Terminal.Fit(first, width - Margin * 2), firstStyle);
        var below = new Line(width).To(Margin);
        if (second.Length > 0 && _prompt is not (Prompt.Path or Prompt.Check))
            below.Add(Terminal.Fit(second, width - Margin * 2), Sgr.Dim);
        return [top.ToString(), below.ToString()];
    }

    private (string first, string style, string second) StatusText(SessionSnapshot s)
    {
        if (_prompt == Prompt.ConfirmQuit)
            return ("Quit?", Sgr.Strong, "");
        // Kept clear while the menu is open, so nothing below it reads as one of its items.
        if (_prompt is Prompt.Menu or Prompt.Path or Prompt.Check)
            return ("", "", "");
        if (_prompt == Prompt.NoUpdate)
        {
            int count = _session.TickedWithoutUpdate().Length;
            return (count == 1 ? "This one has no update, so repacking it gains nothing." : $"{count} of these have no update, so repacking them gains nothing.", Sgr.Strong, "");
        }
        if (_message is not null)
        {
            // A second line, when there is one, goes below the first.
            int split = _message.IndexOf('\n');
            return split < 0 ? (_message, Sgr.Warn, "") : (_message[..split], Sgr.Warn, _message[(split + 1)..]);
        }

        string output = _session.Settings.Get("--nspdir") is { Length: > 0 } folder ? $"Saves to {folder}" : "Saves beside the source files";
        switch (s.Activity)
        {
            case SessionActivity.Reading:
                _spinning = true;
                return ("|/-\\"[(int)(_spinnerFrame % 4)] + " " + s.ReadingText + Terminal.Ellipsis, Sgr.Dim, "");
            case SessionActivity.Analyzing:
                string title = s.CurrentCount > 0 ? $"Analyzing {s.CurrentIndex} of {s.CurrentCount}: {s.CurrentTitle}" : "Analyzing";
                string done = s.Progress is { Total: > 0 } p ? $"{p.Done * 100.0 / p.Total:0}%  {Terminal.TimeLeft(p)}" : "";
                return (title + Terminal.Ellipsis, Sgr.Accent, done);
            case SessionActivity.Sending:
                return Sending(s);
        }

        if (s.Rows.Any(r => r.BelowMinimum is not null && !r.Selected))
        {
            int below = s.Rows.Count(r => r.BelowMinimum is not null && !r.Selected);
            return ($"{below} left out for saving too little", Sgr.Strong, "Press Space to tick any you want anyway.");
        }
        var estimated = s.Rows.Where(r => r.Selected && r.Estimate is not null && r.State != RowState.Done).ToList();
        if (estimated.Count > 0)
        {
            long before = estimated.Sum(r => r.InputBytes);
            long after = estimated.Sum(r => r.Estimate!.OutputBytes);
            long margin = (long)Math.Sqrt(estimated.Sum(r => (double)r.Estimate!.MarginBytes * r.Estimate.MarginBytes));
            string change = after <= before ? $"{Percent(before, after)} smaller" : $"{Percent(before, after).TrimStart('+')} larger";
            return ($"{ProgressReporter.Format(before)} to {(margin > 0 ? "about " : "")}{ProgressReporter.Format(after)}, {change}", Sgr.Strong,
                margin > 0 ? $"Estimated from a sample, give or take {ProgressReporter.Format(margin)}. Nothing has been written." : "Worked out from the headers. Nothing has been written.");
        }
        if (s.UpdateNote is not null)
            return (s.UpdateNote, Sgr.Strong, output + ".");
        if (s.Summary is not null)
            return (s.Summary, Sgr.For(s.SummaryLevel), output + ".");
        if (SendNext(s))
            return ("Ready for the Switch", Sgr.Strong, "S shares the games with the Switch, which installs them from here.");
        if (s.Rows.Length > 0 && !s.Rows.Any(r => r.Selected))
            return ("Nothing is ticked", Sgr.Strong, $"Space ticks the games to work on.  {output}.");
        if (s.Rows.Length > 0)
            return (s.Rows.Count(r => r.Selected) is var ticked && ticked < s.Rows.Length
                ? $"{ticked} of {s.Rows.Length} games ticked, {ProgressReporter.Format(s.Rows.Where(r => r.Selected).Sum(r => r.InputBytes))}"
                : $"{s.Rows.Length} game{(s.Rows.Length == 1 ? "" : "s")}, {ProgressReporter.Format(s.Rows.Sum(r => r.InputBytes))}", Sgr.Strong,
                "S sends them to the Switch as they are, C compresses them here.");
        return ("", "", "");
    }

    /// <summary>Whether the Switch is there yet, how to get it there, and what it's reading, as the GUI says it.</summary>
    private static (string, string, string) Sending(SessionSnapshot s)
    {
        if (s.Send is not { } send)
            return ("Getting ready to send to the Switch" + Terminal.Ellipsis, Sgr.Accent, "");
        string sharing = $"Sharing {s.Rows.Length} {(s.Rows.Length == 1 ? "game" : "games")}";
        if (send.Connected.Length == 0)
        {
            string cable = OperatingSystem.IsWindows() ? " or a USB cable" : "";
            return ($"{sharing}. Waiting for the Switch", Sgr.Accent,
                $"On the Switch, open hacBrewPackLZ: these games come up on Game files, as being on {send.Machine}. Same network{cable}.");
        }
        string connected = $"connected {string.Join(" and ", send.Connected)}";
        if (send.Reading is not { } file || !send.Files.TryGetValue(file, out var sent))
            return ($"{sharing}. The Switch is {connected}", Sgr.Accent, "Choose a game on the Switch to install it. Leave this open until it's done.");
        string speed = send.BytesPerSecond > 0 ? $"  {send.BytesPerSecond / 1048576.0:0.0} MB/s" : "";
        return ($"Sending {Path.GetFileName(file)}", Sgr.Accent, $"{ProgressReporter.Format(sent.read)} of {ProgressReporter.Format(sent.length)}{speed}  {connected}");
    }

    // ---------------------------------------------------------------------------------------------------------------
    // A running or finished job

    private List<string> DrawJob(SessionSnapshot s, int width, int height)
    {
        var rows = new List<string>();
        string state = s.IsBusy
            ? s.CurrentCount > 1 ? $"{ActivityName(s.Activity)} {s.CurrentIndex} of {s.CurrentCount}" : ActivityName(s.Activity)
            : s.SummaryLevel switch { UiLevel.Success => "Finished", UiLevel.Warning => "Stopped", _ => "Problems" };
        Header(rows, width, state, s.IsBusy ? Sgr.Accent : Sgr.For(s.SummaryLevel));
        rows.Add("");
        if (s.CurrentTitle is not null)
            rows.Add(new Line(width).To(Margin).Add(s.CurrentTitle, Sgr.Strong).ToString());
        else if (s.Summary is not null)
            AddWrapped(rows, s.Summary, width, Sgr.For(s.SummaryLevel));

        if (s.Progress is { } p)
        {
            double fraction = p.Total > 0 ? (double)p.Done / p.Total : 1;
            string percent = $"{fraction * 100:0}%";
            rows.Add("");
            rows.Add(new Line(width).To(Margin).Add(p.Label).Right(percent, Sgr.Accent).ToString());
            int barWidth = Math.Max(width - Margin * 2, 1);
            rows.Add(new Line(width).To(Margin).AddStyled(Terminal.Bar(barWidth, fraction), barWidth).ToString());

            var details = new List<string>();
            if (p.ShowSizes)
                details.Add($"{ProgressReporter.Format(p.Done)} of {ProgressReporter.Format(p.Total)}");
            if (p.ShowSizes && p.BytesPerSecond > 0)
                details.Add($"{p.BytesPerSecond / 1048576:0} MB/s");
            if (Terminal.TimeLeft(p) is { Length: > 0 } left)
                details.Add(left);
            if (p.ShowOutput && p.Done > 0)
                details.Add($"{p.Output * 100.0 / p.Done:0}% of its size so far");
            rows.Add(new Line(width).To(Margin).Add(string.Join("   ", details), Sgr.Dim).ToString());
        }

        rows.Add("");
        int footer = height - 4;
        var wrapped = new List<string>();
        foreach (var entry in s.Log.Where(e => _showDetails || e.Level != UiLevel.Detail))
            AddWrapped(wrapped, entry.Text, width, Sgr.For(entry.Level));
        int room = Math.Max(footer - rows.Count, 0);
        rows.AddRange(wrapped.Skip(Math.Max(wrapped.Count - room, 0)));

        Pad(rows, footer);
        rows.Add(_prompt == Prompt.ConfirmStop ? new Line(width).To(Margin).Add("Stop this job? Finished titles are kept.", Sgr.Strong).ToString() : "");
        rows.Add(RuleRow(width));
        rows.Add(_prompt == Prompt.ConfirmStop
            ? Hints(width, ("Y", "Stop"), ("N", "Keep going"))
            : s.IsBusy ? Hints(width, ("Esc", "Stop"), DetailsHint())
            : s.LastOutput is not null && SendNext(s) ? HintRows(width, 1, true, ("S", "Send to Switch"), ("Enter", "Back"), ("F", "Show in folder"), DetailsHint(), ("Q", "Quit"))[0]
            : s.LastOutput is not null ? Hints(width, ("Enter", "Back"), ("F", "Show in folder"), DetailsHint(), ("Q", "Quit"))
            : Hints(width, ("Enter", "Back"), DetailsHint(), ("Q", "Quit")));
        rows.Add("");
        return rows;
    }

    private (string key, string label) DetailsHint() => ("D", _showDetails ? "Fewer details" : "Details");

    private static void AddWrapped(List<string> rows, string text, int width, string style)
    {
        foreach (string row in Terminal.Wrap(text, width - Margin * 2, 4))
            rows.Add(new Line(width).To(Margin).Add(row, style).ToString());
    }

    private string ActivityName(SessionActivity activity) => activity switch
    {
        SessionActivity.Compressing => _session.Settings.Get("--nocompress") == "1" ? "Repacking" : "Compressing",
        SessionActivity.Extracting => "Extracting",
        SessionActivity.Verifying => "Verifying",
        SessionActivity.Sending => "Sending to the Switch",
        SessionActivity.Analyzing => "Analyzing",
        SessionActivity.Reading => "Reading",
        _ => "",
    };

    // ---------------------------------------------------------------------------------------------------------------
    // Options

    private List<string> DrawOptions(int width, int height)
    {
        var rows = new List<string>();
        bool welcome = _view == View.Welcome;
        Header(rows, width, welcome ? "Welcome" : "Options", Sgr.Dim);
        // What it's for comes first, as long as that leaves room for the options.
        if (welcome && height >= 24)
        {
            void Paragraph(string text, string style)
            {
                foreach (string row in Terminal.Wrap(text, width - Margin * 2))
                    rows.Add(new Line(width).To(Margin).Add(row, style).ToString());
            }

            rows.Add("");
            rows.Add(new Line(width).To(Margin).Add(OptionCatalog.Welcome.Title, Sgr.Title).ToString());
            rows.Add("");
            Paragraph(OptionCatalog.WelcomeIntro, Sgr.Dim);
            rows.Add("");
            Paragraph(OptionCatalog.WelcomeTip, Sgr.Strong);
            rows.Add("");
            Paragraph(OptionCatalog.WelcomeWarning, Sgr.Warn);
            rows.Add("");
        }

        var body = new List<(string row, int option)>();
        const int ValueColumn = 30;
        int valueStart = Math.Min(Margin + ValueColumn, width / 2);
        OptionGroup[] groups = welcome ? [OptionCatalog.Welcome with { Title = "To begin with", Options = [.. _welcomeOptions] }] : OptionCatalog.GeneralGroups;
        foreach (var group in groups)
        {
            if (body.Count > 0)
                body.Add(("", -1));
            body.Add((new Line(width).To(Margin).Add(group.Title, Sgr.Dim).ToString(), -1));
            foreach (var option in group.Options)
            {
                int index = _options.IndexOf(option);
                bool chosen = index == _optionSelected;
                var line = new Line(width).Add(chosen ? Terminal.Pointer.ToString() : " ", Sgr.Accent).To(Margin);
                line.Add(Terminal.Fit(option.Label, valueStart - Margin - 1), chosen ? Sgr.Strong : "").To(valueStart);
                string value = OptionValue(option);
                line.Add(value, IsDefault(option) ? Sgr.Dim : Sgr.Accent);
                body.Add((line.ToString(), index));
            }
        }

        // The description of the chosen option wraps, with room for the longest one so the list doesn't jump about
        // while moving through it, as long as at least a few options still show. A blank row keeps it apart from them.
        int textWidth = width - Margin * 2;
        int describeRows = _options.Max(o => Terminal.Wrap(o.Help, textWidth).Count);
        describeRows = Math.Clamp(describeRows, 1, Math.Max(1, Math.Min(4, height - rows.Count - 8)));
        int footer = height - 4 - describeRows;
        int visible = Math.Max(footer - 1 - rows.Count, 1);
        int selectedRow = body.FindIndex(b => b.option == _optionSelected);
        // The group heading above the first option stays in view when going back up to it.
        int first = _optionsFirst = KeepInView(_optionsFirst, _optionSelected == 0 ? 0 : selectedRow, visible, body.Count);
        rows.AddRange(body.Skip(first).Take(visible).Select(b => b.row));
        Pad(rows, footer);

        var description = Terminal.Wrap(_options[_optionSelected].Help, textWidth);
        for (int i = 0; i < describeRows; i++)
        {
            string text = i < describeRows - 1 || description.Count <= describeRows
                ? (i < description.Count ? description[i] : "")
                : Terminal.Fit(string.Join(" ", description.Skip(i)), textWidth);
            rows.Add(new Line(width).To(Margin).Add(text, Sgr.Dim).ToString());
        }
        _promptRow = rows.Count;
        rows.Add(_prompt == Prompt.EditOption
            ? new Line(width).To(Margin).Add("> ", Sgr.Accent).Add(_input).ToString()
            : _message is not null ? new Line(width).To(Margin).Add(_message, Sgr.Warn).ToString() : "");
        rows.Add(RuleRow(width));
        rows.Add(_prompt == Prompt.EditOption
            ? Hints(width, ("Enter", "Save"), ("Esc", "Cancel"))
            : Hints(width, OptionHints(_options[_optionSelected])));
        rows.Add("");
        return rows;
    }

    /// <summary>Only the keys that do something to the option the pointer's on.</summary>
    private (string key, string label)[] OptionHints(OptionSpec option)
    {
        var hints = new List<(string key, string label)>
        {
            ("Up/Down", "Choose"),
            option.Kind switch
            {
                OptionKind.Toggle => ("Enter", "Change"),
                OptionKind.Slider or OptionKind.Choice => ("Left/Right", "Change"),
                OptionKind.Action => ("Enter", option.Verb),
                _ => ("Enter", "Edit"),
            },
        };
        if (!IsDefault(option) && option.Kind != OptionKind.Action)
            hints.Add(("Del", "Default"));
        if (_view == View.Welcome)
        {
            if (option != StartSpec)
                hints.Add(("S", "Start"));
            hints.Add(("Q", "Quit"));
        }
        else
        {
            hints.Add(("Esc", "Back"));
        }
        return hints.ToArray();
    }

    private string OptionValue(OptionSpec option)
    {
        string value = _session.Settings.Get(option.Flag);
        return option.Kind switch
        {
            OptionKind.Toggle => option.ToggleOn(value) != option.Inverted ? "On" : "Off",
            OptionKind.Slider or OptionKind.Choice => value.Length > 0 ? value : option.Default,
            // How checking went. Starting has nothing to say.
            OptionKind.Action => option == OptionCatalog.CheckForUpdates ? _session.Snapshot().UpdateNote ?? "" : "",
            _ => value.Length > 0 ? value : option.Placeholder,
        };
    }

    private bool IsDefault(OptionSpec option) => _session.Settings.Get(option.Flag).Length == 0;

    private void ChangeOption(OptionSpec option, string value)
    {
        string old = _session.Settings.Get(option.Flag);
        _session.Settings.Set(option.Flag, value);
        try
        {
            _session.Settings.ToOptions(option.Use);
            _message = null;
        }
        catch (ToolException e)
        {
            _session.Settings.Set(option.Flag, old);
            _message = e.Message;
            return;
        }
        _session.Settings.Save();
        _session.OptionChanged(option.Flag);
        if (option.Flag == "--keyset")
            _session.ReloadKeys();
    }

    private void AdjustOption(int direction)
    {
        var option = _options[_optionSelected];
        switch (option.Kind)
        {
            case OptionKind.Toggle:
                ToggleOption(option);
                break;
            case OptionKind.Slider:
                int level = int.TryParse(OptionValue(option), out int parsed) ? parsed : option.Min;
                level = Math.Clamp(level + direction, option.Min, option.Max);
                ChangeOption(option, level.ToString() == option.Default ? "" : level.ToString());
                break;
            case OptionKind.Choice:
                int index = Math.Max(Array.IndexOf(option.Choices, OptionValue(option)), 0);
                string next = option.Choices[Math.Clamp(index + direction, 0, option.Choices.Length - 1)];
                ChangeOption(option, next == option.Default ? "" : next);
                break;
        }
    }

    private void ToggleOption(OptionSpec option) =>
        ChangeOption(option, option.ToggleValue(!option.ToggleOn(_session.Settings.Get(option.Flag))));

    // ---------------------------------------------------------------------------------------------------------------
    // Help

    /// <summary>How to use this screen comes first. What the command line takes follows, for anyone who wants it.</summary>
    private static List<(string text, UiLevel level)> HomeHelp(int width)
    {
        var lines = new List<(string text, UiLevel level)> { ("Using the home screen", UiLevel.Heading) };
        void Paragraph(string text, UiLevel level = UiLevel.Info)
        {
            // A numbered step's later rows line up after its number.
            foreach (string row in Terminal.Wrap(text, width, char.IsDigit(text[0]) ? 3 : 0))
                lines.Add((row, level));
        }

        Paragraph("1. Drop game files or folders on this window, or press P to type a path. Folders are searched for games.");
        Paragraph("2. Press A to see how much each game would save. Only the ones worth it stay ticked, and Space ticks or unticks the one the pointer is on.");
        Paragraph("3. Press C to compress the ticked games. The new files go beside the originals, ending in [LZ4].nsp.");
        lines.Add(("", UiLevel.Info));
        Paragraph("O opens the options, where updates are checked for too. Everything else is under More, M: sending games to a Switch, extracting, showing games the list hides, checking an NSP and this help. The letter beside each one also works by itself.");
        lines.Add(("", UiLevel.Info));
        foreach (var topic in Help.Topics)
        {
            lines.Add((topic.Title, UiLevel.Heading));
            foreach (string paragraph in topic.Text.Split("\n\n"))
                Paragraph(paragraph);
            Paragraph($"More: {topic.Url}", UiLevel.Detail);
            lines.Add(("", UiLevel.Info));
        }
        lines.Add(("Reporting a problem", UiLevel.Heading));
        Paragraph($"Press R. It saves a report of what happened, with no keys in it, to post with what you were doing as a new issue at {Help.NewIssue}");
        lines.Add(("", UiLevel.Info));
        lines.Add(("From a command line", UiLevel.Heading));
        Paragraph("All of this can be done from a command line too. hacbrewpacklz --help shows what follows.", UiLevel.Detail);
        lines.Add(("", UiLevel.Info));
        return lines;
    }

    private List<string> DrawHelp(int width, int height)
    {
        var rows = new List<string>();
        Header(rows, width, "Help", Sgr.Dim);
        int footer = height - 3;
        var lines = HomeHelp(width - Margin * 2);
        lines.AddRange(HelpText.Lines(width - Margin * 2));
        int visible = Math.Max(footer - rows.Count, 1);
        _helpScroll = Math.Clamp(_helpScroll, 0, Math.Max(lines.Count - visible, 0));
        foreach (var (text, level) in lines.Skip(_helpScroll).Take(visible))
            rows.Add(new Line(width).To(Margin).Add(text, Sgr.For(level)).ToString());
        Pad(rows, footer);
        rows.Add(RuleRow(width));
        rows.Add(Hints(width, ("Up/Down", "Scroll"), ("R", "Report a problem"), ("Esc", "Back")));
        rows.Add("");
        return rows;
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Keys

    private void ReadKeys()
    {
        while (Console.KeyAvailable)
        {
            var burst = new List<ConsoleKeyInfo> { Console.ReadKey(intercept: true) };
            while (Console.KeyAvailable)
                burst.Add(Console.ReadKey(intercept: true));
            if (burst.Count > 1 && LooksTyped(burst))
            {
                // Dropped files arrive as a burst of typing. Give a slow console a moment to deliver the rest of it.
                Thread.Sleep(20);
                while (Console.KeyAvailable)
                    burst.Add(Console.ReadKey(intercept: true));
            }

            _dirty = true;
            if (burst.Count >= PasteLength && LooksTyped(burst))
                HandlePaste(new string(burst.Where(k => k.KeyChar >= ' ').Select(k => k.KeyChar).ToArray()));
            else
                foreach (var key in burst)
                    HandleKey(key);
        }
    }

    /// <summary>
    /// Whether keys that came in together are text rather than one key held down, which repeats faster than the screen
    /// redraws and piles up the same way. Arrows and the like type no character at all.
    /// </summary>
    private static bool LooksTyped(List<ConsoleKeyInfo> burst) =>
        burst.All(k => k.KeyChar >= ' ') && burst.Any(k => k.KeyChar != burst[0].KeyChar);

    private void HandlePaste(string text)
    {
        if (_prompt is Prompt.EditOption or Prompt.Check)
        {
            var paths = PathList.Parse(text);
            _input += paths.Count == 1 ? paths[0] : text;
            return;
        }

        // A drop is a drop whatever's open. A menu or a question would otherwise take the letters of its path as keys.
        if (_prompt != Prompt.Path)
            _prompt = Prompt.None;
        var found = PathList.Parse(_input + text);
        if (found.Count > 0 && found.All(p => File.Exists(p) || Directory.Exists(p)))
        {
            _prompt = Prompt.None;
            _input = "";
            _message = null;
            _session.AddInputs(found);
            // Games dropped on the welcome are as good as starting.
            if (_view == View.Welcome)
                LeaveOptions();
            else if (_view != View.Job)
                _view = View.Titles;
        }
        else if (_prompt == Prompt.Path)
        {
            _input += text;
        }
        else
        {
            _message = $"Couldn't find: {text}";
        }
    }

    private void HandleKey(ConsoleKeyInfo key)
    {
        if (key.Key == ConsoleKey.C && key.Modifiers.HasFlag(ConsoleModifiers.Control))
        {
            HandleCancelKey();
            return;
        }

        switch (_prompt)
        {
            case Prompt.Path or Prompt.Check or Prompt.EditOption:
                HandleTextKey(key);
                return;
            case Prompt.Menu:
                HandleMenuKey(key);
                return;
            case Prompt.ConfirmStop:
                if (key.Key == ConsoleKey.Y)
                    _session.Stop();
                if (key.Key is ConsoleKey.Y or ConsoleKey.N or ConsoleKey.Escape)
                    _prompt = Prompt.None;
                return;
            case Prompt.ConfirmQuit:
                if (key.Key == ConsoleKey.Y)
                    _quit = true;
                if (key.Key is ConsoleKey.Y or ConsoleKey.N or ConsoleKey.Escape)
                    _prompt = Prompt.None;
                return;
            case Prompt.NoUpdate:
                if (key.Key == ConsoleKey.U)
                    _session.UntickWithoutUpdate();
                if (key.Key is ConsoleKey.U or ConsoleKey.R or ConsoleKey.Escape)
                    _prompt = Prompt.None;
                if (key.Key is ConsoleKey.U or ConsoleKey.R)
                    StartCompressing();
                return;
        }

        switch (_view)
        {
            case View.Job:
                HandleJobKey(key);
                break;
            case View.Options or View.Welcome:
                HandleOptionsKey(key);
                break;
            case View.Help:
                HandleHelpKey(key);
                break;
            default:
                HandleTitlesKey(key);
                break;
        }
    }

    private void HandleCancelKey()
    {
        var snapshot = _session.Snapshot();
        if (snapshot.IsBusy)
            _prompt = IsLongJob(snapshot.Activity) ? Prompt.ConfirmStop : Prompt.None;
        if (snapshot.Activity is SessionActivity.Analyzing or SessionActivity.Reading)
            _session.Stop();
        else if (!snapshot.IsBusy)
            _prompt = Prompt.ConfirmQuit;
    }

    private void HandleTextKey(ConsoleKeyInfo key)
    {
        switch (key.Key)
        {
            case ConsoleKey.Enter:
                if (_prompt == Prompt.EditOption)
                {
                    var option = _options[_optionSelected];
                    string value = _input.Trim().Trim('"');
                    _prompt = Prompt.None;
                    _input = "";
                    ChangeOption(option, value);
                }
                else if (_prompt == Prompt.Check)
                {
                    ContinueCheck();
                }
                else
                {
                    var paths = PathList.Parse(_input);
                    _prompt = Prompt.None;
                    _input = "";
                    if (paths.Count > 0)
                        _session.AddInputs(paths);
                }
                break;
            case ConsoleKey.Escape:
                _prompt = Prompt.None;
                _input = "";
                break;
            case ConsoleKey.Backspace:
                if (_input.Length > 0)
                    _input = _input[..^1];
                break;
            default:
                if (key.KeyChar >= ' ')
                    _input += key.KeyChar;
                break;
        }
    }

    /// <summary>Checks the NSP that was typed. Comparing it with folders is for the command line, which builds from folders.</summary>
    private void ContinueCheck()
    {
        string path = _input.Trim().Trim('"');
        _input = "";
        _prompt = Prompt.None;
        if (!File.Exists(path))
            _message = path.Length > 0 ? $"Couldn't find: {path}" : null;
        else if (_session.Verify(path))
            _view = View.Job;
    }

    /// <summary>What was written for the title the pointer's on, or else by the last job, as the GUI's folder buttons show.</summary>
    private string? OutputToShow(SessionSnapshot s) =>
        (_selected < s.Rows.Length ? s.Rows[_selected].OutputPath : null) ?? s.LastOutput;

    private void HandleMenuKey(ConsoleKeyInfo key)
    {
        var items = MenuItems(_session.Snapshot());
        string chosen;
        switch (key.Key)
        {
            case ConsoleKey.UpArrow:
                _menuSelected = Math.Max(_menuSelected - 1, 0);
                return;
            case ConsoleKey.DownArrow:
                _menuSelected = Math.Min(_menuSelected + 1, items.Count - 1);
                return;
            case ConsoleKey.LeftArrow when _menuSelected >= _menuColumnRows:
                _menuSelected -= _menuColumnRows;
                return;
            case ConsoleKey.RightArrow when _menuSelected + _menuColumnRows < items.Count:
                _menuSelected += _menuColumnRows;
                return;
            case ConsoleKey.Escape or ConsoleKey.Backspace or ConsoleKey.M:
                _prompt = Prompt.None;
                return;
            case ConsoleKey.Enter or ConsoleKey.Spacebar:
                chosen = items[Math.Clamp(_menuSelected, 0, items.Count - 1)].key;
                break;
            default:
                chosen = key.Key.ToString();
                if (!items.Any(i => i.key == chosen))
                    return;
                break;
        }

        // The same as pressing its key on the list.
        _prompt = Prompt.None;
        var pressed = Enum.Parse<ConsoleKey>(chosen);
        HandleTitlesKey(new ConsoleKeyInfo(char.ToLowerInvariant(chosen[0]), pressed, false, false, false));
    }

    private void HandleTitlesKey(ConsoleKeyInfo key)
    {
        var snapshot = _session.Snapshot();
        _message = null;
        if (snapshot.IsBusy)
        {
            if (key.Key == ConsoleKey.Escape)
                _session.Stop();
            return;
        }

        switch (key.Key)
        {
            case ConsoleKey.UpArrow:
                _selected = Math.Max(_selected - 1, 0);
                break;
            case ConsoleKey.DownArrow:
                _selected = Math.Min(_selected + 1, Math.Max(snapshot.Rows.Length - 1, 0));
                break;
            case ConsoleKey.PageUp:
                _selected = Math.Max(_selected - 10, 0);
                break;
            case ConsoleKey.PageDown:
                _selected = Math.Min(_selected + 10, Math.Max(snapshot.Rows.Length - 1, 0));
                break;
            case ConsoleKey.Home:
                _selected = 0;
                break;
            case ConsoleKey.End:
                _selected = Math.Max(snapshot.Rows.Length - 1, 0);
                break;
            case ConsoleKey.C when snapshot.Rows.Length > 0:
                if (_session.TickedWithoutUpdate().Length > 0)
                    _prompt = Prompt.NoUpdate;
                else
                    StartCompressing();
                break;
            case ConsoleKey.E when snapshot.Rows.Length > 0:
                if (_session.Extract())
                    _view = View.Job;
                else
                    _message = snapshot.Rows.Any(r => r.Selected) ? "Those are all extracted already." : "Nothing is ticked. Press Space to tick a game.";
                break;
            case ConsoleKey.A when snapshot.Rows.Length > 0:
                if (!_session.Analyze())
                    _message = snapshot.Rows.Any(r => r.Selected) ? "Those all have an answer already." : "Nothing is ticked. Press Space to tick a game.";
                break;
            case ConsoleKey.Spacebar when _selected < snapshot.Rows.Length:
                _session.Toggle(snapshot.Rows[_selected]);
                break;
            case ConsoleKey.T when snapshot.Rows.Length > 0:
                _session.SelectAll(!snapshot.Rows.All(r => r.Selected));
                break;
            case ConsoleKey.D or ConsoleKey.Delete when _selected < snapshot.Rows.Length:
                _session.Remove(snapshot.Rows[_selected]);
                break;
            case ConsoleKey.D or ConsoleKey.Delete when snapshot.Issues.Length > 0:
                _session.Remove(snapshot.Issues[0]);
                break;
            case ConsoleKey.P:
                _prompt = Prompt.Path;
                _input = "";
                break;
            case ConsoleKey.U when AnyHidden(snapshot) || AnyShown(snapshot):
                ToggleHidden(snapshot);
                break;
            case ConsoleKey.S when snapshot.Rows.Length > 0:
                _session.SendToSwitch();
                break;
            case ConsoleKey.M:
                _prompt = Prompt.Menu;
                _menuSelected = _menuFirst = 0;
                break;
            case ConsoleKey.V:
                _prompt = Prompt.Check;
                _input = "";
                break;
            case ConsoleKey.X:
                _session.RemoveAll();
                break;
            case ConsoleKey.F when OutputToShow(snapshot) is { } output:
                Explorer.Show(output);
                break;
            case ConsoleKey.O:
                _view = View.Options;
                break;
            case ConsoleKey.H or ConsoleKey.F1:
                _helpScroll = 0;
                _view = View.Help;
                break;
            case ConsoleKey.R:
                SaveReport();
                break;
            case ConsoleKey.Q:
                _quit = true;
                break;
            case ConsoleKey.Escape when snapshot.Rows.Length > 0:
                _prompt = Prompt.ConfirmQuit;
                break;
            case ConsoleKey.Escape:
                _quit = true;
                break;
        }
    }

    private void HandleJobKey(ConsoleKeyInfo key)
    {
        var snapshot = _session.Snapshot();
        if (key.Key == ConsoleKey.D)
        {
            _showDetails = !_showDetails;
            _dirty = true;
            return;
        }
        if (snapshot.IsBusy)
        {
            if (key.Key == ConsoleKey.Escape)
                _prompt = Prompt.ConfirmStop;
            return;
        }
        if (key.Key is ConsoleKey.Enter or ConsoleKey.Escape or ConsoleKey.Backspace)
            _view = View.Titles;
        else if (key.Key == ConsoleKey.F && snapshot.LastOutput is not null)
            Explorer.Show(snapshot.LastOutput);
        else if (key.Key == ConsoleKey.S && snapshot.Rows.Length > 0)
        {
            _view = View.Titles;
            _session.SendToSwitch();
        }
        else if (key.Key == ConsoleKey.Q)
            _quit = true;
    }

    private void HandleOptionsKey(ConsoleKeyInfo key)
    {
        var option = _options[_optionSelected];
        _message = null;
        switch (key.Key)
        {
            case ConsoleKey.UpArrow:
                _optionSelected = Math.Max(_optionSelected - 1, 0);
                break;
            case ConsoleKey.DownArrow:
                _optionSelected = Math.Min(_optionSelected + 1, _options.Count - 1);
                break;
            case ConsoleKey.LeftArrow:
                AdjustOption(-1);
                break;
            case ConsoleKey.RightArrow:
                AdjustOption(1);
                break;
            case ConsoleKey.Delete when option.Kind != OptionKind.Action:
                ChangeOption(option, "");
                break;
            case ConsoleKey.Enter or ConsoleKey.Spacebar:
                if (option == StartSpec)
                {
                    LeaveOptions();
                }
                else if (option == OptionCatalog.ShowWelcome)
                {
                    _view = View.Welcome;
                    _optionSelected = 0;
                    _optionsFirst = 0;
                }
                else if (option.Kind == OptionKind.Action)
                {
                    _session.CheckForUpdates();
                }
                else if (option.Kind == OptionKind.Toggle)
                {
                    ToggleOption(option);
                }
                else if (option.Kind is OptionKind.Slider or OptionKind.Choice)
                {
                    AdjustOption(1);
                }
                else
                {
                    _input = _session.Settings.Get(option.Flag);
                    _prompt = Prompt.EditOption;
                }
                break;
            case ConsoleKey.Escape or ConsoleKey.Backspace or ConsoleKey.O:
                LeaveOptions();
                break;
            case ConsoleKey.S when _view == View.Welcome:
                LeaveOptions();
                break;
            case ConsoleKey.Q:
                _quit = true;
                break;
        }
    }

    /// <summary>Back to the list, from the options or the welcome, whose lists aren't the same length.</summary>
    private void LeaveOptions()
    {
        if (_view == View.Welcome)
        {
            _optionSelected = 0;
            _optionsFirst = 0;
            _session.Settings.Welcomed = true;
            _session.Settings.Save();
        }
        _view = View.Titles;
    }

    /// <summary>Saved where people will find it, shown there, and what to do with it said in the status.</summary>
    private void SaveReport()
    {
        try
        {
            string path = Help.SaveReport(_session.ReportText());
            Help.ShowReport(path);
            _message = $"Report saved to {path}, with no keys in it.\nPost it, and what you were doing, as a new issue at {Help.NewIssue}";
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            _message = $"The report couldn't be saved: {e.Message}";
        }
    }

    private void HandleHelpKey(ConsoleKeyInfo key)
    {
        switch (key.Key)
        {
            case ConsoleKey.UpArrow:
                _helpScroll--;
                break;
            case ConsoleKey.DownArrow:
                _helpScroll++;
                break;
            case ConsoleKey.PageUp:
                _helpScroll -= 10;
                break;
            case ConsoleKey.PageDown or ConsoleKey.Spacebar:
                _helpScroll += 10;
                break;
            case ConsoleKey.Home:
                _helpScroll = 0;
                break;
            case ConsoleKey.Escape or ConsoleKey.Backspace or ConsoleKey.H or ConsoleKey.Enter:
                _view = View.Titles;
                break;
            case ConsoleKey.R:
                _view = View.Titles;
                SaveReport();
                break;
            case ConsoleKey.Q:
                _quit = true;
                break;
        }
    }
}
