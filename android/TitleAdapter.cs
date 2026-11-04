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
        public sealed record Note(string Text, string Link) : Item;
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
            if (state.HiddenSmall > 0)
                items.Add(new Item.Note($"{state.HiddenSmall} {(state.HiddenSmall == 1 ? "game" : "games")} under 1 MB {(state.HiddenSmall == 1 ? "is" : "are")} hidden, as Options says.", ""));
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
        bool failed = row.State == RowState.Failed && row.Failure is not null;
        string detail = failed ? row.Failure! : Capitalized(row.DetailWithEstimate);
        holder.Detail.Text = $"{ProgressReporter.Format(row.InputBytes)}  ·  {detail}";
        holder.Detail.SetTextColor(failed ? p.Bad : row.BelowMinimum is not null ? p.Warn : p.SubText);
        holder.Info.Visibility = row.Notes.Length > 0 ? ViewStates.Visible : ViewStates.Gone;

        var (after, afterColor, saved, savedColor) = Result(row);
        holder.After.Text = after;
        holder.After.SetTextColor(row.Selected ? afterColor : p.Faint);
        holder.Saved.Text = saved;
        holder.Saved.SetTextColor(row.Selected ? savedColor : p.Faint);
        holder.Saved.Visibility = saved.Length > 0 ? ViewStates.Visible : ViewStates.Gone;
        return holder;
    }

    private (string after, Color afterColor, string saved, Color savedColor) Result(TitleRow row)
    {
        var p = Look.P;
        // While sending, what the Switch has read of each one is what matters.
        if (_state?.Send is { } send && _state.Activity == SessionActivity.Sending && send.Of(row.Files) is { length: > 0 } sent)
        {
            return sent.read >= sent.length
                ? ("Sent", p.Good, "", p.Text)
                : ($"Sending {sent.read * 100 / sent.length}%", p.Accent, "", p.Text);
        }
        switch (row.State)
        {
            case RowState.Working:
                return ("Working…", p.Accent, "", p.Text);
            case RowState.Failed:
                return ("Failed", p.Bad, "", p.Text);
            case RowState.Done when row.DoneAs == BatchMode.Extract:
                return ("Extracted", p.Good, "", p.Text);
            case RowState.Done:
                return (ProgressReporter.Format(row.OutputBytes), p.Good, Smaller(row.InputBytes, row.OutputBytes), p.Good);
        }
        if (row.Estimate is not { } estimate)
            return ("", p.Text, "", p.Text);
        string approximately = estimate.MarginBytes > 0 ? "~" : "";
        return (approximately + ProgressReporter.Format(estimate.OutputBytes), p.Text, Smaller(estimate.InputBytes, estimate.OutputBytes),
            estimate.SavedBytes >= 0 ? p.Good : p.Warn);
    }

    private Bitmap? Picture(TitleRow row)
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
        public readonly TextView Name, Detail, After, Saved, Info;
        public TitleRow? Row;
        public bool Ticked;

        public TitleHolder(MainActivity screen) : base(screen)
        {
            var p = Look.P;
            Orientation = Android.Widget.Orientation.Horizontal;
            SetGravity(GravityFlags.CenterVertical);
            SetPadding(Look.Dp(6), Look.Dp(14), Look.Dp(16), Look.Dp(14));
            DescendantFocusability = DescendantFocusability.BlockDescendants;

            // Tapping the row ticks it, so the box only shows.
            Tick = new CheckBox(screen) { ButtonTintList = ColorStateList.ValueOf(p.Accent), Clickable = false, Focusable = false };
            AddView(Tick, Look.Wrap());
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
                    screen.ShowNotes(Row);
            };
            nameRow.AddView(Info, Look.Wrap());
            words.AddView(nameRow, Look.Fill());
            Detail = Look.Text(screen, "", 13, p.SubText);
            Detail.SetMaxLines(2);
            Detail.Ellipsize = TextUtils.TruncateAt.End;
            words.AddView(Detail, Look.Fill(0, Look.Dp(2)));
            AddView(words, new LayoutParams(0, ViewGroup.LayoutParams.WrapContent, 1));

            var numbers = Look.Column(screen);
            numbers.SetGravity(GravityFlags.End);
            After = Look.Text(screen, "", 14, p.Text);
            After.Gravity = GravityFlags.End;
            numbers.AddView(After, Look.Wrap());
            Saved = Look.Text(screen, "", 14, p.Good, bold: true);
            Saved.Gravity = GravityFlags.End;
            numbers.AddView(Saved, Look.Wrap());
            AddView(numbers, Look.Wrap(Look.Dp(10)));
        }
    }
}
