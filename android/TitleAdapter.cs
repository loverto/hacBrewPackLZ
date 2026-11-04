using Android.Content.Res;
using Android.Graphics;
using Android.Text;
using Android.Views;
using Android.Widget;

namespace HacBrewPackLz;

/// <summary>The rows of the list: titles, then what couldn't be added, then notes, as in the Windows GUI.</summary>
internal sealed class TitleAdapter(MainActivity screen) : BaseAdapter
{
    public abstract record Item
    {
        public sealed record Title(TitleRow Row) : Item;
        public sealed record Issue(InputIssue Value) : Item;
        /// <param name="Flag">The setting its link changes, to show or hide what it's about.</param>
        public sealed record Note(string Text, string Link, string Flag = "--showcompressed") : Item;
    }

    private readonly Dictionary<string, (byte[] data, Bitmap? picture)> _pictures = [];

    /// <summary>Each game is a card, outlined while it's ticked, and lit up while it's pressed. Each row has its own.</summary>
    private static Android.Graphics.Drawables.Drawable Card(bool ticked)
    {
        var p = Look.P;
        var outline = new Color(p.Accent.R, p.Accent.G, p.Accent.B, (byte)0x80);
        return new Android.Graphics.Drawables.RippleDrawable(ColorStateList.ValueOf(p.Hover),
            Look.Rounded(p.Surface, 16, ticked ? outline : p.Surface), Look.Rounded(Color.White, 16));
    }
    private SessionSnapshot? _state;

    public List<Item> Items { get; private set; } = [];

    public void SetData(SessionSnapshot state)
    {
        _state = state;
        var items = new List<Item>();
        items.AddRange(state.Rows.Select(r => new Item.Title(r)));
        items.AddRange(state.Issues.Select(i => new Item.Issue(i)));
        items.AddRange(state.Notes.Select(n => new Item.Note(n, "")));
        // Said even when nothing else is listed, as a list with every game hidden would otherwise look as if nothing had been found.
        {
            int compressed = state.HiddenCompressed > 0 ? state.HiddenCompressed : state.ShownCompressed;
            if (compressed > 0 && !state.IsBusy)
                items.Add(new Item.Note($"{compressed} already compressed {(compressed == 1 ? "game is" : "games are")} {(state.HiddenCompressed > 0 ? "hidden" : "shown")}.",
                    state.HiddenCompressed > 0 ? "Show them" : "Hide them"));
            int unusable = state.HiddenUnusable > 0 ? state.HiddenUnusable : state.ShownUnusable;
            if (unusable > 0 && !state.IsBusy)
                items.Add(new Item.Note($"{unusable} {(unusable == 1 ? "file" : "files")} found in folders can't be used, and {(unusable == 1 ? "is" : "are")} {(state.HiddenUnusable > 0 ? "hidden" : "shown")}.",
                    state.HiddenUnusable > 0 ? "Show them" : "Hide them", "--showunusable"));
            int small = state.HiddenSmall > 0 ? state.HiddenSmall : state.ShownSmall;
            if (small > 0 && !state.IsBusy)
                items.Add(new Item.Note($"{small} {(small == 1 ? "game" : "games")} under 1 MB {(small == 1 ? "is" : "are")} {(state.HiddenSmall > 0 ? "hidden" : "shown")}.",
                    state.HiddenSmall > 0 ? "Show them" : "Hide them", "--hidesmall"));
        }
        Items = items;

        foreach (string key in _pictures.Keys.Where(k => !state.Rows.Any(r => r.Key == k)).ToList())
        {
            _pictures[key].picture?.Recycle();
            _pictures.Remove(key);
        }
        NotifyDataSetChanged();
    }

    public override int Count => Items.Count;
    public override Java.Lang.Object? GetItem(int position) => null;
    public override long GetItemId(int position) => position;
    public override int ViewTypeCount => 3;
    public override int GetItemViewType(int position) => Items[position] switch { Item.Title => 0, Item.Issue => 1, _ => 2 };
    public override bool IsEnabled(int position) => Items[position] is not Item.Note { Link.Length: 0 };

    public override View GetView(int position, View? convertView, ViewGroup? parent) => Items[position] switch
    {
        Item.Title(var row) => TitleView(row, convertView as TitleHolder ?? new TitleHolder(screen)),
        Item.Issue(var issue) => IssueView(issue, convertView as TextView ?? NoteText(true)),
        Item.Note note => NoteView(note, convertView as TextView ?? NoteText(false)),
        _ => throw new InvalidOperationException(),
    };

    private View TitleView(TitleRow row, TitleHolder holder)
    {
        var p = Look.P;
        bool busy = _state?.IsBusy == true;
        holder.Row = row;
        if (holder.Ticked != row.Selected || holder.Background is null)
        {
            holder.Background = Card(row.Selected);
            holder.Ticked = row.Selected;
        }
        holder.Tick.Checked = row.Selected;
        holder.Tick.Enabled = !busy;
        if (Picture(row) is { } picture)
        {
            holder.Icon.SetScaleType(ImageView.ScaleType.CenterCrop);
            holder.Icon.ImageTintList = null;
            holder.Icon.SetImageBitmap(picture);
        }
        else
        {
            holder.Icon.SetScaleType(ImageView.ScaleType.Center);
            holder.Icon.ImageTintList = ColorStateList.ValueOf(p.Faint);
            holder.Icon.SetImageResource(row.IsFolder ? Resource.Drawable.ic_folder : Resource.Drawable.ic_game);
        }
        holder.Name.Text = row.Name;
        holder.Name.SetTextColor(row.Selected ? p.Text : p.Faint);
        holder.Info.Visibility = row.Notes.Length > 0 ? ViewStates.Visible : ViewStates.Gone;

        // The line below: its size now and after, or how it's getting on, or else what it's made of. The game's sheet
        // has all of it.
        var (after, afterColor, saved, savedColor, isSize) = Result(row);
        var line = new SpannableStringBuilder(ProgressReporter.Format(row.InputBytes));
        bool failed = row.State == RowState.Failed && row.Failure is not null;
        string rest = failed ? row.Failure!
            : after.Length > 0 ? after
            : row.BelowMinimum is not null ? "Left out, saves too little"
            : Capitalized(row.Detail);
        int start = line.Length() + 4;
        line.Append((isSize ? "  \u2192  " : "  \u00B7  ") + rest);
        Color restColor = failed ? p.Bad : after.Length > 0 ? afterColor : row.BelowMinimum is not null ? p.Warn : p.SubText;
        line.SetSpan(new Android.Text.Style.ForegroundColorSpan(row.Selected ? restColor : p.Faint), start, line.Length(), SpanTypes.ExclusiveExclusive);
        holder.Detail.SetText(line, TextView.BufferType.Spannable);
        holder.Detail.SetTextColor(row.Selected ? p.SubText : p.Faint);
        holder.Saved.Text = saved;
        holder.Saved.SetTextColor(row.Selected ? savedColor : p.Faint);
        holder.Saved.Visibility = saved.Length > 0 ? ViewStates.Visible : ViewStates.Gone;
        return holder;
    }

    /// <summary>What comes after its size now: the size after, as an arrow to it, or else how it's getting on.</summary>
    private (string after, Color afterColor, string saved, Color savedColor, bool isSize) Result(TitleRow row)
    {
        var p = Look.P;
        // While sending, what the Switch has read of each one is what matters.
        if (_state?.Send is { } send && _state.Activity == SessionActivity.Sending && send.Of(row.Files) is { length: > 0 } sent)
        {
            return sent.read >= sent.length
                ? ("Sent", p.Good, "", p.Text, false)
                : ($"Sending, {sent.read * 100 / sent.length}%", p.Accent, "", p.Text, false);
        }
        switch (row.State)
        {
            case RowState.Working:
                return ("Working…", p.Accent, "", p.Text, false);
            case RowState.Failed:
                return ("Failed", p.Bad, "", p.Text, false);
            case RowState.Done when row.DoneAs == BatchMode.Extract:
                return ("Extracted", p.Good, "", p.Text, false);
            case RowState.Done:
                return (ProgressReporter.Format(row.OutputBytes), p.Good, Smaller(row.InputBytes, row.OutputBytes), p.Good, true);
        }
        if (row.Estimate is not { } estimate)
            return ("", p.Text, "", p.Text, false);
        string approximately = estimate.MarginBytes > 0 ? "~" : "";
        return (approximately + ProgressReporter.Format(estimate.OutputBytes), p.Text, Smaller(estimate.InputBytes, estimate.OutputBytes),
            row.BelowMinimum is not null ? p.Warn : estimate.SavedBytes >= 0 ? p.Good : p.Warn, true);
    }

    /// <summary>A game's picture at the size the list shows it, made the first time it's needed. The game's sheet uses it too.</summary>
    internal Bitmap? Picture(TitleRow row)
    {
        if (row.Icon is not { } data)
            return null;
        if (_pictures.TryGetValue(row.Key, out var known) && known.data == data)
            return known.picture;
        known.picture?.Recycle();
        int size = Look.Dp(48);
        var decoded = BitmapFactory.DecodeByteArray(data, 0, data.Length);
        Bitmap? picture = decoded is null ? null : Bitmap.CreateScaledBitmap(decoded, size, size, true);
        if (decoded is not null && picture != decoded)
            decoded.Recycle();
        _pictures[row.Key] = (data, picture);
        return picture;
    }

    /// <summary>"−71%" for smaller and "+4%" for larger, which reads without a column heading.</summary>
    private static string Smaller(long before, long after)
    {
        if (before <= 0)
            return "";
        double saved = (before - after) * 100.0 / before;
        return saved >= 0 ? $"−{saved:0}%" : $"+{-saved:0}%";
    }

    private static string Capitalized(string text) => text.Length > 0 ? char.ToUpperInvariant(text[0]) + text[1..] : text;

    private TextView NoteText(bool issue)
    {
        var p = Look.P;
        var view = Look.Text(screen, "", 14, issue ? p.Text : p.SubText);
        if (issue)
        {
            // What couldn't be added stands out as a card of its own.
            view.Background = Look.Rounded(p.WarnSurface, 16);
            view.SetPadding(Look.Dp(16), Look.Dp(14), Look.Dp(16), Look.Dp(14));
            // The whole of it is a tap away.
            view.SetMaxLines(3);
            view.Ellipsize = TextUtils.TruncateAt.End;
        }
        else
        {
            view.SetPadding(Look.Dp(8), Look.Dp(6), Look.Dp(8), Look.Dp(6));
        }
        return view;
    }

    private static View IssueView(InputIssue issue, TextView view)
    {
        view.Text = "⚠  " + issue.Message;
        return view;
    }

    private static View NoteView(Item.Note note, TextView view)
    {
        if (note.Link.Length == 0)
        {
            view.Text = note.Text;
            return view;
        }
        var text = new SpannableString($"{note.Text} {note.Link}");
        text.SetSpan(new Android.Text.Style.ForegroundColorSpan(Look.P.Accent), note.Text.Length + 1, text.Length(), SpanTypes.ExclusiveExclusive);
        view.SetText(text, TextView.BufferType.Spannable);
        return view;
    }

    /// <summary>One title's row, made once and filled in again for whichever title scrolls into it.</summary>
    private sealed class TitleHolder : LinearLayout
    {
        public readonly CheckBox Tick;
        public readonly ImageView Icon;
        public readonly TextView Name, Detail, Saved, Info;
        public TitleRow? Row;
        public bool Ticked;

        public TitleHolder(MainActivity screen) : base(screen)
        {
            var p = Look.P;
            Orientation = Android.Widget.Orientation.Horizontal;
            SetGravity(GravityFlags.CenterVertical);
            SetPadding(Look.Dp(6), Look.Dp(14), Look.Dp(16), Look.Dp(14));
            DescendantFocusability = DescendantFocusability.BlockDescendants;

            // The tick box ticks it; tapping anywhere else on the card opens all there is to know about it.
            Tick = new CheckBox(screen) { ButtonTintList = ColorStateList.ValueOf(p.Accent), Focusable = false };
            Tick.Click += (_, _) =>
            {
                if (Row is not null)
                    screen.Toggle(Row);
            };
            AddView(Tick, new LayoutParams(Look.Dp(48), Look.Dp(48)));
            // Rounded like the Switch's own icons, with a plain tile until there's a picture.
            Icon = new ImageView(screen) { Background = Look.Rounded(p.Hover, 8), ClipToOutline = true };
            Icon.SetScaleType(ImageView.ScaleType.CenterCrop);
            AddView(Icon, new LayoutParams(Look.Dp(48), Look.Dp(48)) { RightMargin = Look.Dp(12) });

            var words = Look.Column(screen);
            var nameRow = Look.Row(screen);
            Name = Look.Text(screen, "", 15, p.Text, bold: true);
            Name.SetSingleLine(true);
            Name.Ellipsize = TextUtils.TruncateAt.End;
            nameRow.AddView(Name, new LayoutParams(0, ViewGroup.LayoutParams.WrapContent, 1));
            // What there is to know about a title is always a tap away when there's something.
            Info = Look.Text(screen, "ⓘ", 17, p.Accent);
            Info.SetPadding(Look.Dp(8), 0, Look.Dp(4), 0);
            Info.Clickable = true;
            Info.Click += (_, _) =>
            {
                if (Row is not null)
                    screen.ShowGame(Row);
            };
            nameRow.AddView(Info, Look.Wrap());
            words.AddView(nameRow, Look.Fill());
            // Below the name, across the card: sizes, or how it's getting on, with how much it saves at the end.
            var below = Look.Row(screen);
            Detail = Look.Text(screen, "", 14, p.SubText);
            Detail.SetMaxLines(1);
            Detail.Ellipsize = TextUtils.TruncateAt.End;
            below.AddView(Detail, new LayoutParams(0, ViewGroup.LayoutParams.WrapContent, 1));
            Saved = Look.Text(screen, "", 15, p.Good, bold: true);
            below.AddView(Saved, Look.Wrap(Look.Dp(8)));
            words.AddView(below, Look.Fill(0, Look.Dp(3)));
            AddView(words, new LayoutParams(0, ViewGroup.LayoutParams.WrapContent, 1));
        }
    }
}
