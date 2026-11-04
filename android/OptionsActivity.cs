using Android.App;
using Android.Content;
using Android.Content.PM;
using Android.Content.Res;
using Android.OS;
using Android.Views;
using Android.Views.InputMethods;
using Android.Widget;

namespace HacBrewPackLz;

/// <summary>The same options as the Windows GUI, made from the same list, and kept the same way.</summary>
[Activity(Label = "Options", Exported = false,
    ConfigurationChanges = ConfigChanges.Orientation | ConfigChanges.ScreenSize | ConfigChanges.ScreenLayout | ConfigChanges.SmallestScreenSize
        | ConfigChanges.Keyboard | ConfigChanges.KeyboardHidden)]
public sealed class OptionsActivity : Activity
{
    private const int FolderCode = 20;

    /// <summary>The keys are chosen from the main screen's menu and kept inside the app, so there's no path to set here.</summary>
    private static readonly HashSet<string> Left = ["--keyset"];

    /// <summary>What most people never need to touch, kept behind Advanced so the everyday settings come first.</summary>
    private static readonly HashSet<string> Advanced = ["--blocksize", "--threads", "--tempdir", "--keepncadir", "--ncadir"];
    private static readonly OptionGroup[] AdvancedGroups = [OptionCatalog.Keys, OptionCatalog.Versions];

    /// <summary>Only mean anything while compressing, so they go while compression is off, as on the Switch.</summary>
    private static readonly HashSet<string> CompressionOnly = ["--level", "--blocksize", "--minsaving"];

    private bool _showAdvanced;

    private Session _session = null!;
    private LinearLayout _rows = null!;
    private OptionSpec? _choosing;
    private TextView? _updateOutcome;

    protected override void OnCreate(Bundle? savedInstanceState)
    {
        base.OnCreate(savedInstanceState);
        Look.Refresh(this);
        _session = AppState.Session(this);
        var p = Look.P;

        var root = Look.Column(this);
        root.SetBackgroundColor(p.Background);
        Look.KeepClearOfBars(root);
        var header = Look.Row(this);
        // The same height as the main screen's bar.
        header.SetPadding(Look.Dp(4), 0, Look.Dp(16), 0);
        header.AddView(Look.IconButton(this, Resource.Drawable.ic_back, "Back", Finish), Look.Square(48));
        header.AddView(Look.Text(this, "Options", 18, p.Text, bold: true), Look.Wrap(Look.Dp(8)));
        root.AddView(header, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MatchParent, Look.Dp(56)));

        var scroll = new ScrollView(this);
        _rows = Look.Column(this);
        FitWidth();
        scroll.AddView(_rows);
        root.AddView(scroll, Look.Stretch(false));
        SetContentView(root);
        Build();
        _session.Changed += OnChanged;
    }

    /// <summary>On a wide screen, as with the phone on its side, the settings stay a width that reads well, in the middle.</summary>
    private void FitWidth()
    {
        int width = Resources!.Configuration!.ScreenWidthDp;
        int side = Math.Max(16, (width - 680) / 2);
        _rows.SetPadding(Look.Dp(side), 0, Look.Dp(side), Look.Dp(24));
    }

    public override void OnConfigurationChanged(Android.Content.Res.Configuration newConfig)
    {
        base.OnConfigurationChanged(newConfig);
        FitWidth();
    }

    protected override void OnDestroy()
    {
        _session.Changed -= OnChanged;
        base.OnDestroy();
    }

    /// <summary>Checking for updates says how it went.</summary>
    private void OnChanged() => RunOnUiThread(() =>
    {
        if (_updateOutcome is not null)
        {
            _updateOutcome.Text = _session.Snapshot().UpdateNote ?? "";
            _updateOutcome.Visibility = _updateOutcome.Text.Length > 0 ? ViewStates.Visible : ViewStates.Gone;
        }
    });

    private void Build()
    {
        var p = Look.P;
        _rows.RemoveAllViews();
        _updateOutcome = null;
        bool compressing = _session.Settings.Get("--nocompress") != "1";
        bool Shown(OptionSpec o) => !Left.Contains(o.Flag) && (compressing || !CompressionOnly.Contains(o.Flag));

        foreach (var group in OptionCatalog.GeneralGroups.Where(g => !AdvancedGroups.Any(a => a.Title == g.Title)))
            AddGroup(group.Title, group.Options.Where(o => Shown(o) && !Advanced.Contains(o.Flag)).ToList());

        // Advanced, folded away until it's asked for.
        var toggle = Look.Row(this);
        toggle.SetPadding(Look.Dp(4), Look.Dp(16), Look.Dp(4), Look.Dp(8));
        toggle.Clickable = true;
        toggle.Background = new Android.Graphics.Drawables.RippleDrawable(ColorStateList.ValueOf(p.Hover), null, Look.Rounded(Android.Graphics.Color.White, 8));
        var label = Look.Column(this);
        label.AddView(Look.Text(this, "Advanced", 14, p.Accent, bold: true), Look.Wrap());
        label.AddView(Look.Text(this, "Threads, block size, extra folders, keys, signing and versions", 13, p.SubText), Look.Wrap(0, Look.Dp(2)));
        toggle.AddView(label, Look.Stretch(true));
        var chevron = new ImageView(this) { ImageTintList = ColorStateList.ValueOf(p.Accent) };
        chevron.SetImageResource(_showAdvanced ? Resource.Drawable.ic_chevron_down : Resource.Drawable.ic_chevron_right);
        toggle.AddView(chevron, Look.Square(24));
        toggle.Click += (_, _) =>
        {
            _showAdvanced = !_showAdvanced;
            Build();
        };
        _rows.AddView(toggle, Look.Fill());
        if (!_showAdvanced)
            return;

        foreach (var group in OptionCatalog.GeneralGroups)
        {
            bool whole = AdvancedGroups.Any(a => a.Title == group.Title);
            AddGroup(group.Title, group.Options.Where(o => Shown(o) && (whole || Advanced.Contains(o.Flag))).ToList());
        }
    }

    private void AddGroup(string title, List<OptionSpec> options)
    {
        var p = Look.P;
        if (options.Count == 0)
            return;
        _rows.AddView(Look.Text(this, title, 14, p.Accent, bold: true), Look.Fill(Look.Dp(4), Look.Dp(20), 0, Look.Dp(8)));
        var card = Look.Column(this);
        card.Background = Look.Rounded(p.Surface, 10);
        for (int i = 0; i < options.Count; i++)
        {
            if (i > 0)
            {
                var line = new View(this);
                line.SetBackgroundColor(p.Border);
                card.AddView(line, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MatchParent, Math.Max(Look.Dp(1), 1)) { LeftMargin = Look.Dp(16), RightMargin = Look.Dp(16) });
            }
            card.AddView(OptionRow(options[i]), Look.Fill());
        }
        _rows.AddView(card, Look.Fill());
    }

    private View OptionRow(OptionSpec option)
    {
        var p = Look.P;
        string value = _session.Settings.Get(option.Flag);
        var row = Look.Column(this);
        row.SetPadding(Look.Dp(16), Look.Dp(12), Look.Dp(16), Look.Dp(12));
        var top = Look.Row(this);
        var words = Look.Column(this);
        words.AddView(Look.Text(this, option.Label, 15, p.Text, bold: true), Look.Wrap());
        words.AddView(Look.Text(this, option.Help, 13, p.SubText), Look.Wrap(0, Look.Dp(2)));
        top.AddView(words, Look.Stretch(true));
        row.AddView(top, Look.Fill());
        var problem = Look.Text(this, "", 13, p.Bad);
        problem.Visibility = ViewStates.Gone;

        void Commit(string chosen)
        {
            string? error = Set(option, chosen);
            problem.Text = error ?? "";
            problem.Visibility = error is null ? ViewStates.Gone : ViewStates.Visible;
        }

        switch (option.Kind)
        {
            case OptionKind.Toggle:
            {
                var toggle = new Switch(this) { Checked = option.ToggleOn(value) != option.Inverted };
                // Off, as in the Windows GUI: a grey knob on an outlined track, which has to stand out from the card.
                toggle.ThumbTintList = new ColorStateList([[Android.Resource.Attribute.StateChecked], []], [p.Accent.ToArgb(), p.SubText.ToArgb()]);
                toggle.TrackTintList = new ColorStateList([[Android.Resource.Attribute.StateChecked], []], [p.Accent.ToArgb(), p.StrongBorder.ToArgb()]);
                toggle.CheckedChange += (_, e) => Commit(option.ToggleValue(e.IsChecked != option.Inverted));
                top.AddView(toggle, Look.Wrap(Look.Dp(12)));
                row.Click += (_, _) => toggle.Toggle();
                break;
            }
            case OptionKind.Slider:
            {
                int current = int.TryParse(value.Length > 0 ? value : option.Default, out int number) ? number : option.Min;
                var shown = Look.Text(this, current.ToString(), 15, p.Text, bold: true);
                top.AddView(shown, Look.Wrap(Look.Dp(12)));
                var slider = new SeekBar(this) { Max = option.Max - option.Min, Progress = current - option.Min };
                slider.ProgressTintList = slider.ThumbTintList = ColorStateList.ValueOf(p.Accent);
                slider.ProgressChanged += (_, e) => shown.Text = (e.Progress + option.Min).ToString();
                slider.StopTrackingTouch += (_, _) =>
                {
                    string chosen = (slider.Progress + option.Min).ToString();
                    Commit(chosen == option.Default ? "" : chosen);
                };
                row.AddView(slider, Look.Fill(0, Look.Dp(8)));
                break;
            }
            case OptionKind.Choice:
            {
                var spinner = new Spinner(this, SpinnerMode.Dropdown);
                var adapter = new ArrayAdapter<string>(this, Android.Resource.Layout.SimpleSpinnerItem, option.Choices);
                adapter.SetDropDownViewResource(Android.Resource.Layout.SimpleSpinnerDropDownItem);
                spinner.Adapter = adapter;
                string chosenNow = value.Length > 0 ? value : option.Default;
                int at = Array.FindIndex(option.Choices, c => c.Equals(chosenNow, StringComparison.OrdinalIgnoreCase));
                spinner.SetSelection(Math.Max(at, 0), false);
                spinner.ItemSelected += (_, e) =>
                {
                    string chosen = option.Choices[e.Position];
                    Commit(chosen == option.Default ? "" : chosen);
                };
                row.AddView(spinner, Look.Wrap(0, Look.Dp(6)));
                break;
            }
            case OptionKind.Action:
            {
                top.AddView(Look.Button(this, option.Verb, Style.Secondary, () =>
                {
                    if (option == OptionCatalog.CheckForUpdates)
                        _session.CheckForUpdates();
                }), Look.Wrap(Look.Dp(12)));
                _updateOutcome = Look.Text(this, _session.Snapshot().UpdateNote ?? "", 13, p.Text);
                _updateOutcome.Visibility = _updateOutcome.Text.Length > 0 ? ViewStates.Visible : ViewStates.Gone;
                row.AddView(_updateOutcome, Look.Fill(0, Look.Dp(6)));
                break;
            }
            case OptionKind.Folder or OptionKind.File:
            {
                // The whole row opens the folder picker, with where it is now below, as in Android's own settings.
                var path = Look.Text(this, value.Length > 0 ? Storage.Friendly(value) : option.Placeholder, 14, value.Length > 0 ? p.Accent : p.Faint);
                ((LinearLayout)top.GetChildAt(0)!).AddView(path, Look.Wrap(0, Look.Dp(6)));
                var chevron = new ImageView(this) { ImageTintList = ColorStateList.ValueOf(p.SubText) };
                chevron.SetImageResource(Resource.Drawable.ic_chevron_right);
                top.AddView(chevron, Look.Square(24));
                row.Clickable = true;
                row.Background = new Android.Graphics.Drawables.RippleDrawable(ColorStateList.ValueOf(p.Hover), null, Look.Rounded(Android.Graphics.Color.White, 10));
                row.Click += (_, _) =>
                {
                    _choosing = option;
                    try
                    {
                        StartActivityForResult(Storage.PickFolder(), FolderCode);
                    }
                    catch (ActivityNotFoundException)
                    {
                    }
                };
                if (value.Length > 0)
                    row.AddView(Look.Button(this, "Use the default", Style.Ghost, () => { Commit(""); Build(); }), Look.Wrap(-Look.Dp(18), Look.Dp(2)));
                break;
            }
            default:
            {
                var field = new EditText(this) { Text = value, Hint = option.Placeholder };
                field.SetSingleLine(true);
                field.SetTextColor(p.Text);
                field.SetHintTextColor(p.Faint);
                field.BackgroundTintList = ColorStateList.ValueOf(p.Accent);
                field.InputType = option.Kind == OptionKind.Number ? Android.Text.InputTypes.ClassNumber : Android.Text.InputTypes.ClassText;
                field.ImeOptions = ImeAction.Done;
                field.EditorAction += (_, e) =>
                {
                    e.Handled = false;
                    if (e.ActionId == ImeAction.Done)
                        Commit(field.Text?.Trim() ?? "");
                };
                field.FocusChange += (_, e) =>
                {
                    if (!e.HasFocus)
                        Commit(field.Text?.Trim() ?? "");
                };
                row.AddView(field, Look.Fill(0, Look.Dp(4)));
                break;
            }
        }
        row.AddView(problem, Look.Fill(0, Look.Dp(4)));
        return row;
    }

    /// <summary>Checks the value the way the command line would, keeps it, and tells the list. Returns what's wrong with it.</summary>
    private string? Set(OptionSpec option, string value)
    {
        var settings = _session.Settings;
        string old = settings.Get(option.Flag);
        if (old == value)
            return null;
        settings.Set(option.Flag, value);
        try
        {
            settings.ToOptions(option.Use);
        }
        catch (ToolException e)
        {
            settings.Set(option.Flag, old);
            return e.Message;
        }
        settings.Save();
        _session.OptionChanged(option.Flag);
        if (option.Flag == "--nocompress")
            _rows.Post(Build);
        return null;
    }

    protected override void OnActivityResult(int requestCode, Result resultCode, Intent? data)
    {
        base.OnActivityResult(requestCode, resultCode, data);
        if (requestCode != FolderCode || resultCode != Result.Ok || _choosing is not { } option)
            return;
        if (Storage.FolderFrom(data) is { } folder)
        {
            if (Set(option, folder) is { } problem)
                Toast.MakeText(this, problem, ToastLength.Long)!.Show();
            Build();
        }
        else
        {
            Toast.MakeText(this, "Couldn't use that folder. Choose one on the phone's storage or memory card.", ToastLength.Long)!.Show();
        }
    }
}
