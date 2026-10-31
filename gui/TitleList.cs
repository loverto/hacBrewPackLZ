namespace HacBrewPackLz;

/// <summary>The list on the main window: a title per row, then anything that couldn't be used.</summary>
internal sealed class TitleList(Action<TitleRow> remove, Action<InputIssue> removeIssue, Action<string> showOutput) : Widget
{
    private const int HeaderHeight = 34;
    private const int RowHeight = 56;
    private const int NoteHeight = 34;
    private const int ButtonSize = 28;
    private const int ColumnNow = 96;
    private const int ColumnAfter = 104;
    private const int ColumnSaved = 68;
    private const int ColumnActions = 72;

    private enum Part
    {
        None,
        Row,
        Remove,
        Output,
        ScrollBar,
    }

    private readonly ScrollMath _scroll = new();
    private TitleRow[] _rows = [];
    private InputIssue[] _issues = [];
    private string[] _notes = [];
    private bool _busy;
    private int _hoverIndex = -1;
    private Part _hoverPart;
    private int _selected = -1;

    /// <summary>Space kept free at the bottom of the card for the buttons that add more.</summary>
    public int FooterHeight { get; set; }

    /// <summary>Files are being held over the window.</summary>
    public bool DropHover { get; set; }

    public bool IsEmpty => _rows.Length == 0 && _issues.Length == 0 && _notes.Length == 0;

    public override bool CanFocus => !IsEmpty;

    private int ItemCount => _rows.Length + _issues.Length + _notes.Length;

    public void SetData(SessionSnapshot state)
    {
        _rows = state.Rows;
        _issues = state.Issues;
        _notes = state.Notes;
        _busy = state.IsBusy;
        _selected = Math.Min(_selected, _rows.Length - 1);
        Measure();
    }

    public override void BoundsChanged() => Measure();

    private Rect ListArea => new(Bounds.X, Bounds.Y + S(HeaderHeight), Bounds.W, Bounds.H - S(HeaderHeight) - S(FooterHeight));

    private int ItemHeight(int index) => index >= _rows.Length + _issues.Length ? S(NoteHeight) : S(RowHeight);

    private int ItemTop(int index)
    {
        int rowHeight = S(RowHeight);
        int top = Math.Min(index, _rows.Length + _issues.Length) * rowHeight;
        return top + Math.Max(index - _rows.Length - _issues.Length, 0) * S(NoteHeight);
    }

    private void Measure() => _scroll.Measure(ItemTop(ItemCount), Math.Max(ListArea.H, 1));

    public override void Paint(Gfx g)
    {
        var p = Theme.P;
        g.FillRound(Bounds, S(10), p.Surface);
        if (IsEmpty)
        {
            PaintDropZone(g);
            return;
        }

        var (columnNow, columnAfter, columnSaved) = Columns();
        g.Text("Title", new Rect(Bounds.X + S(16), Bounds.Y, S(120), S(HeaderHeight)), Fonts.Small, p.Faint);
        var header = new Rect(0, Bounds.Y, 0, S(HeaderHeight));
        if (columnNow > 0)
            g.Text("Now", header with { X = columnNow, W = S(ColumnNow) }, Fonts.Small, p.Faint, TextFlags.Line | TextFlags.Right);
        g.Text("After", header with { X = columnAfter, W = S(ColumnAfter) }, Fonts.Small, p.Faint, TextFlags.Line | TextFlags.Right);
        if (columnSaved > 0)
            g.Text("Saved", header with { X = columnSaved, W = S(ColumnSaved) }, Fonts.Small, p.Faint, TextFlags.Line | TextFlags.Right);
        g.Fill(new Rect(Bounds.X, Bounds.Y + S(HeaderHeight) - 1, Bounds.W, 1), p.Border);

        var area = ListArea;
        g.Clip(area);
        for (int i = 0; i < ItemCount; i++)
        {
            int top = area.Y + ItemTop(i) - _scroll.Offset;
            int height = ItemHeight(i);
            if (top + height <= area.Y || top >= area.Bottom)
                continue;
            var row = new Rect(Bounds.X, top, Bounds.W, height);
            if (i < _rows.Length)
                PaintRow(g, _rows[i], i, row, columnNow, columnAfter, columnSaved);
            else if (i < _rows.Length + _issues.Length)
                PaintIssue(g, _issues[i - _rows.Length], i, row);
            else
                PaintNote(g, _notes[i - _rows.Length - _issues.Length], row);
        }
        g.ResetClip();

        _scroll.Paint(g, new Rect(Bounds.Right - S(8), area.Y + S(4), S(4), area.H - S(8)), _hoverPart == Part.ScrollBar || _scroll.Dragging);
        if (FooterHeight > 0)
            g.Fill(new Rect(Bounds.X, area.Bottom, Bounds.W, 1), p.Border);

        if (DropHover)
        {
            g.StrokeRound(Bounds, S(10), p.Accent, S(2));
        }
        else if (IsFocused && Window.KeyboardCues)
        {
            g.StrokeRound(Bounds, S(10), p.Accent, S(2));
        }
    }

    private void PaintDropZone(Gfx g)
    {
        var p = Theme.P;
        var zone = Bounds.Inset(S(10));
        g.StrokeRound(zone, S(8), DropHover ? p.Accent : p.StrongBorder, DropHover ? S(2) : 1);
        if (DropHover)
            g.FillRound(zone.Inset(S(2)), S(7), p.Hover);

        int middle = Bounds.Y + Bounds.H / 2;
        g.Icon(Glyph.Download, new Rect(Bounds.X, middle - S(96), Bounds.W, S(44)), 34, DropHover ? p.Accent : p.Faint);
        g.Text("Drop NSP files or folders here", new Rect(Bounds.X, middle - S(48), Bounds.W, S(28)), Fonts.Hero, p.Text, TextFlags.Line | TextFlags.Center);
        g.Text("Your originals are never changed. New files go beside them.", new Rect(Bounds.X + S(20), middle - S(18), Bounds.W - S(40), S(22)), Fonts.Body, p.SubText, TextFlags.Line | TextFlags.Center);
    }

    private void PaintRow(Gfx g, TitleRow row, int index, Rect r, int columnNow, int columnAfter, int columnSaved)
    {
        var p = Theme.P;
        bool hovered = _hoverIndex == index;
        if (hovered && !_busy)
            g.Fill(r, p.Hover);
        else if (index == _selected && IsFocused && Window.KeyboardCues)
            g.Fill(r, p.Hover);

        int textRight = (columnNow > 0 ? columnNow : columnAfter) - S(8);
        var name = new Rect(r.X + S(16), r.Y + S(8), textRight - r.X - S(16), S(22));
        var detail = name with { Y = r.Y + S(29), H = S(18) };
        g.Text(row.Name, name, Fonts.Strong, p.Text);
        bool failed = row.State == RowState.Failed && row.Failure is not null;
        g.Text(failed ? row.Failure! : Capitalized(row.DetailWithEstimate), detail, Fonts.Small, failed ? p.Bad : p.SubText);

        var numbers = new Rect(0, r.Y, 0, r.H);
        if (columnNow > 0)
            g.Text(ProgressReporter.Format(row.InputBytes), numbers with { X = columnNow, W = S(ColumnNow) }, Fonts.Body, p.SubText, TextFlags.Line | TextFlags.Right);

        var (after, afterColor, saved, savedColor) = Result(row);
        g.Text(after, numbers with { X = columnAfter, W = S(ColumnAfter) }, Fonts.Body, afterColor, TextFlags.Line | TextFlags.Right);
        if (columnSaved > 0)
            g.Text(saved, numbers with { X = columnSaved, W = S(ColumnSaved) }, Fonts.Strong, savedColor, TextFlags.Line | TextFlags.Right);

        if (hovered && !_busy)
        {
            if (row.OutputPath is not null)
                PaintRowButton(g, OutputButton(r), Glyph.FolderOpen, _hoverPart == Part.Output);
            PaintRowButton(g, RemoveButton(r), Glyph.Close, _hoverPart == Part.Remove);
        }
        g.Fill(new Rect(r.X + S(16), r.Bottom - 1, r.W - S(32), 1), p.Border);
    }

    private void PaintIssue(Gfx g, InputIssue issue, int index, Rect r)
    {
        var p = Theme.P;
        bool hovered = _hoverIndex == index;
        if (hovered && !_busy)
            g.Fill(r, p.Hover);
        g.Icon(Glyph.Warning, new Rect(r.X + S(14), r.Y, S(20), r.H), 15, p.Warn);
        var text = new Rect(r.X + S(44), r.Y + S(6), r.W - S(44) - S(ColumnActions), r.H - S(12));
        g.Text(issue.Message, text, Fonts.Small, p.Warn, TextFlags.Wrapped);
        if (hovered && !_busy)
            PaintRowButton(g, RemoveButton(r), Glyph.Close, _hoverPart == Part.Remove);
        g.Fill(new Rect(r.X + S(16), r.Bottom - 1, r.W - S(32), 1), p.Border);
    }

    private void PaintNote(Gfx g, string note, Rect r)
    {
        var p = Theme.P;
        g.Icon(Glyph.Info, new Rect(r.X + S(14), r.Y, S(20), r.H), 13, p.Faint);
        g.Text(note, new Rect(r.X + S(44), r.Y, r.W - S(60), r.H), Fonts.Small, p.Faint);
    }

    private void PaintRowButton(Gfx g, Rect r, char glyph, bool hovered)
    {
        var p = Theme.P;
        if (hovered)
            g.FillRound(r, S(4), p.Pressed);
        g.Icon(glyph, r, 12, hovered ? p.Text : p.SubText);
    }

    private static string Capitalized(string text) => text.Length > 0 ? char.ToUpperInvariant(text[0]) + text[1..] : text;

    private static (string after, Rgb afterColor, string saved, Rgb savedColor) Result(TitleRow row)
    {
        var p = Theme.P;
        switch (row.State)
        {
            case RowState.Working:
                return ("Working…", p.Accent, "", p.Text);
            case RowState.Failed:
                return ("Failed", p.Bad, "", p.Text);
            case RowState.Done when row.DoneAs == BatchMode.Extract:
                return ("Extracted", p.Good, "", p.Text);
            case RowState.Done:
                return (ProgressReporter.Format(row.OutputBytes), p.Good, Percent(row.InputBytes, row.OutputBytes), p.Good);
        }
        if (row.Estimate is not { } estimate)
            return ("", p.Text, "", p.Text);
        string approximately = estimate.MarginBytes > 0 ? "~" : "";
        return (approximately + ProgressReporter.Format(estimate.OutputBytes), p.Text, Percent(estimate.InputBytes, estimate.OutputBytes), estimate.SavedBytes >= 0 ? p.Good : p.Warn);
    }

    public static string Percent(long before, long after)
    {
        if (before <= 0)
            return "";
        double saved = (before - after) * 100.0 / before;
        return saved >= 0 ? $"{saved:0}%" : $"+{-saved:0}%";
    }

    /// <summary>Columns from the right. In a small window, Saved goes first and then Now, so the title always has room.</summary>
    private (int now, int after, int saved) Columns()
    {
        int right = Bounds.Right - S(ColumnActions);
        bool showSaved = Bounds.W >= S(480);
        bool showNow = Bounds.W >= S(600);
        int saved = showSaved ? right - S(ColumnSaved) : 0;
        int after = (showSaved ? saved : right) - S(ColumnAfter);
        int now = showNow ? after - S(ColumnNow) : 0;
        return (now, after, saved);
    }

    private Rect RemoveButton(Rect row) => new(row.Right - S(16) - S(ButtonSize), row.Y + (row.H - S(ButtonSize)) / 2, S(ButtonSize), S(ButtonSize));

    private Rect OutputButton(Rect row) => RemoveButton(row) with { X = row.Right - S(16) - S(ButtonSize) * 2 - S(2) };

    private (int index, Part part) PartAt(int x, int y)
    {
        var area = ListArea;
        if (IsEmpty || !area.Contains(x, y))
            return (-1, Part.None);
        if (_scroll.Max > 0 && x >= Bounds.Right - S(14))
            return (-1, Part.ScrollBar);

        int relative = y - area.Y + _scroll.Offset;
        for (int i = 0; i < ItemCount; i++)
        {
            int top = ItemTop(i);
            if (relative < top || relative >= top + ItemHeight(i))
                continue;
            var row = new Rect(Bounds.X, area.Y + top - _scroll.Offset, Bounds.W, ItemHeight(i));
            if (i < _rows.Length + _issues.Length && RemoveButton(row).Contains(x, y))
                return (i, Part.Remove);
            if (i < _rows.Length && _rows[i].OutputPath is not null && OutputButton(row).Contains(x, y))
                return (i, Part.Output);
            return (i, Part.Row);
        }
        return (-1, Part.None);
    }

    public override void MouseMove(int x, int y)
    {
        if (_scroll.Dragging)
        {
            _scroll.Drag(new Rect(Bounds.Right - S(8), ListArea.Y + S(4), S(4), ListArea.H - S(8)), y);
            Window.Invalidate();
            return;
        }
        var (index, part) = PartAt(x, y);
        if (index != _hoverIndex || part != _hoverPart)
        {
            _hoverIndex = index;
            _hoverPart = part;
            Window.Invalidate();
        }
    }

    public override void MouseLeave()
    {
        _hoverIndex = -1;
        _hoverPart = Part.None;
    }

    public override void MouseDown(int x, int y)
    {
        var (index, part) = PartAt(x, y);
        if (part == Part.ScrollBar)
        {
            _scroll.Begin(new Rect(Bounds.Right - S(8), ListArea.Y + S(4), S(4), ListArea.H - S(8)), x, y, S(14));
        }
        else if (index >= 0 && index < _rows.Length)
        {
            _selected = index;
        }
    }

    public override void MouseUp(int x, int y)
    {
        if (_scroll.Dragging)
        {
            _scroll.End();
            return;
        }
        if (_busy)
            return;
        var (index, part) = PartAt(x, y);
        if (part == Part.Remove)
        {
            if (index < _rows.Length)
                remove(_rows[index]);
            else
                removeIssue(_issues[index - _rows.Length]);
        }
        else if (part == Part.Output && _rows[index].OutputPath is { } path)
        {
            showOutput(path);
        }
    }

    public override void DoubleClick(int x, int y)
    {
        var (index, part) = PartAt(x, y);
        if (part == Part.Row && index < _rows.Length && _rows[index].OutputPath is { } path)
            showOutput(path);
    }

    public override bool Wheel(int delta)
    {
        if (_scroll.Max == 0)
            return false;
        _scroll.ScrollBy(-delta * S(RowHeight) / 120);
        return true;
    }

    public override bool KeyDown(int key)
    {
        switch (key)
        {
            case Win32.VK_UP:
                Select(Math.Max(_selected - 1, 0));
                return true;
            case Win32.VK_DOWN:
                Select(Math.Min(_selected + 1, _rows.Length - 1));
                return true;
            case Win32.VK_HOME:
                Select(0);
                return true;
            case Win32.VK_END:
                Select(_rows.Length - 1);
                return true;
            case Win32.VK_DELETE when _selected >= 0 && _selected < _rows.Length && !_busy:
                remove(_rows[_selected]);
                return true;
            case Win32.VK_RETURN when _selected >= 0 && _selected < _rows.Length && _rows[_selected].OutputPath is { } path:
                showOutput(path);
                return true;
        }
        return false;
    }

    private void Select(int index)
    {
        if (_rows.Length == 0)
            return;
        _selected = Math.Clamp(index, 0, _rows.Length - 1);
        _scroll.ScrollInto(ItemTop(_selected), ItemHeight(_selected));
    }
}
