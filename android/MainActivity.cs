using Android;
using Android.App;
using Android.Content;
using Android.Content.PM;
using Android.Content.Res;
using Android.Graphics;
using Android.Graphics.Drawables;
using Android.OS;
using Android.Text;
using Android.Text.Style;
using Android.Util;
using Android.Views;
using Android.Widget;

namespace HacBrewPackLz;

/// <summary>
/// The screen people see: the games, and a panel with how it's going and what to do next. Upright, the panel is along
/// the bottom; on its side, the phone has the room to put it beside the list. Everything else is in the top bar.
/// </summary>
[Activity(Label = "hacBrewPackLZ", MainLauncher = true, Exported = true, LaunchMode = LaunchMode.SingleTop,
    ConfigurationChanges = ConfigChanges.Orientation | ConfigChanges.ScreenSize | ConfigChanges.ScreenLayout | ConfigChanges.SmallestScreenSize
        | ConfigChanges.Keyboard | ConfigChanges.KeyboardHidden | ConfigChanges.Navigation)]
public sealed class MainActivity : Activity
{
    private const int AddFilesCode = 10;
    private const int AddFolderCode = 11;
    private const int KeysCode = 12;
    private const int VerifyCode = 13;

    private Session _session = null!;
    private SessionSnapshot _state = null!;
    private int _pending;
    private bool _wasBusy;
    private bool _sendNext;
    private bool _wide;
    private string _banners = "?";

    private LinearLayout _bannerHost = null!;
    private View _listPart = null!;
    private View _emptyPart = null!;
    private View _panel = null!;
    private TextView _emptyTitle = null!;
    private TextView _emptyText = null!;
    private ProgressBar _emptySpinner = null!;
    private ImageView _emptyIcon = null!;
    private LinearLayout _emptyButtons = null!;
    private TextView _count = null!;
    private Button _selectAll = null!;
    private ListView _list = null!;
    private TitleAdapter _adapter = null!;
    private ImageButton _add = null!, _options = null!, _more = null!, _details = null!;
    private Button _analyze = null!, _compress = null!, _compressMenu = null!, _stop = null!;
    private ProgressBar _progress = null!;
    private TextView _statusFirst = null!, _statusSecond = null!;
    private TextView? _logText;
    private ScrollView? _logScroll;
    private int _logShown = -1;

    private const string EmptyText = "Choose NSP, NSZ, XCI or XCZ files, or a folder to look through for them. Your files are never changed.";

    protected override void OnCreate(Bundle? savedInstanceState)
    {
        base.OnCreate(savedInstanceState);
        Look.Refresh(this);
        _session = AppState.Session(this);
        _state = _session.Snapshot();
        _wide = Look.Wide(this);
        SetContentView(BuildScreen());

        if (OperatingSystem.IsAndroidVersionAtLeast(33) && CheckSelfPermission(Manifest.Permission.PostNotifications) != Permission.Granted)
            RequestPermissions([Manifest.Permission.PostNotifications], 2);

        _session.Changed += OnChanged;
        AppState.PackageReady += OnChanged;
        Refresh();
    }

    /// <summary>Turning the phone lays the screen out again, beside or below the list, keeping the list where it was.</summary>
    public override void OnConfigurationChanged(Configuration newConfig)
    {
        base.OnConfigurationChanged(newConfig);
        bool wide = Look.Wide(this);
        if (wide == _wide)
            return;
        _wide = wide;
        int first = _list.FirstVisiblePosition;
        SetContentView(BuildScreen());
        _banners = "?";
        Refresh();
        _list.SetSelection(first);
    }

    protected override void OnDestroy()
    {
        _session.Changed -= OnChanged;
        AppState.PackageReady -= OnChanged;
        base.OnDestroy();
    }

    protected override void OnResume()
    {
        base.OnResume();
        // Access to files may have just been given in the system settings.
        _banners = "?";
        Refresh();
    }

    private void OnChanged()
    {
        if (Interlocked.Exchange(ref _pending, 1) == 0)
            RunOnUiThread(Refresh);
    }

    private View BuildScreen()
    {
        var p = Look.P;
        var root = Look.Column(this);
        root.SetBackgroundColor(p.Background);

        // The top bar: the name, and what's always there.
        var bar = Look.Row(this);
        bar.SetPadding(Look.Dp(20), 0, Look.Dp(4), 0);
        bar.AddView(Look.Text(this, AppInfo.Name, 20, p.Text, bold: true), Look.Wrap());
        bar.AddView(Look.Text(this, AppInfo.Version, 12, p.Faint), Look.Wrap(Look.Dp(8), Look.Dp(3)));
        bar.AddView(new View(this), Look.Gap());
        _add = Look.IconButton(this, Resource.Drawable.ic_add, "Add games", OpenAdd);
        _options = Look.IconButton(this, Resource.Drawable.ic_options, "Options", () => StartActivity(new Intent(this, typeof(OptionsActivity))));
        _more = Look.IconButton(this, Resource.Drawable.ic_more, "More", OpenMore);
        bar.AddView(_add, Look.Square(48));
        bar.AddView(_options, Look.Square(48));
        bar.AddView(_more, Look.Square(48));
        root.AddView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MatchParent, Look.Dp(60)));

        _bannerHost = Look.Column(this);
        _bannerHost.SetPadding(Look.Dp(16), 0, Look.Dp(16), 0);
        root.AddView(_bannerHost, Look.Fill());

        // The games, or what to do first while there are none.
        var content = new FrameLayout(this);
        content.AddView(BuildList(), new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MatchParent, ViewGroup.LayoutParams.MatchParent));
        content.AddView(BuildEmpty(), new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MatchParent, ViewGroup.LayoutParams.MatchParent));

        _panel = BuildPanel();
        if (_wide)
        {
            var side = Look.Row(this, GravityFlags.Top);
            side.AddView(content, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MatchParent, 1));
            _panel.Background = Look.Rounded(p.Surface, 20);
            side.AddView(_panel, new LinearLayout.LayoutParams(Look.Dp(380), ViewGroup.LayoutParams.MatchParent)
            {
                LeftMargin = Look.Dp(4), RightMargin = Look.Dp(16), BottomMargin = Look.Dp(16),
            });
            root.AddView(side, Look.Stretch(false));
        }
        else
        {
            root.AddView(content, Look.Stretch(false));
            _panel.Background = Look.Corners(p.Surface, 24, 24, 0, 0);
            root.AddView(_panel, Look.Fill());
        }
        // Upright, the panel runs on under the navigation bar.
        Look.KeepClearOfBars(root, _wide ? null : _panel);
        return root;
    }

    private View BuildList()
    {
        var p = Look.P;
        var part = Look.Column(this);
        var header = Look.Row(this);
        header.SetPadding(Look.Dp(20), Look.Dp(4), Look.Dp(8), Look.Dp(4));
        _count = Look.Text(this, "", 14, p.SubText);
        header.AddView(_count, Look.Stretch(true));
        _selectAll = Look.Button(this, "Select all", Style.Ghost, () =>
        {
            if (!_state.IsBusy)
                _session.SelectAll(!_state.Rows.All(r => r.Selected));
        });
        _selectAll.SetTextColor(p.Accent);
        header.AddView(_selectAll, Look.Wrap());
        part.AddView(header, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MatchParent, Look.Dp(52)));

        _adapter = new TitleAdapter(this);
        _list = new ListView(this) { Adapter = _adapter, Divider = new ColorDrawable(Color.Transparent), DividerHeight = Look.Dp(8) };
        _list.SetSelector(Android.Resource.Color.Transparent);
        _list.SetPadding(Look.Dp(12), 0, Look.Dp(12), Look.Dp(12));
        _list.SetClipToPadding(false);
        _list.ScrollBarStyle = ScrollbarStyles.OutsideOverlay;
        _list.ItemClick += (_, e) => ItemTapped(e.Position);
        _list.ItemLongClick += (_, e) => ItemHeld(e.View!, e.Position);
        part.AddView(_list, Look.Stretch(false));
        _listPart = part;
        return part;
    }

    private View BuildEmpty()
    {
        var p = Look.P;
        // In a scroller, so a phone on its side still gets to the buttons.
        var scroll = new ScrollView(this) { FillViewport = true };
        var empty = Look.Column(this);
        empty.SetGravity(GravityFlags.Center);
        empty.SetPadding(Look.Dp(32), Look.Dp(_wide ? 0 : 16), Look.Dp(32), Look.Dp(_wide ? 16 : 32));
        _emptyIcon = new ImageView(this);
        _emptyIcon.SetImageResource(Resource.Mipmap.icon);
        int iconSize = Look.Dp(_wide ? 56 : 96);
        empty.AddView(_emptyIcon, new LinearLayout.LayoutParams(iconSize, iconSize) { BottomMargin = Look.Dp(_wide ? 10 : 16) });
        _emptySpinner = new ProgressBar(this) { Indeterminate = true, IndeterminateTintList = ColorStateList.ValueOf(p.Accent) };
        empty.AddView(_emptySpinner, Look.Wrap(0, 0, 0, Look.Dp(16)));
        _emptyTitle = Look.Text(this, "Add your games", 22, p.Text, bold: true);
        _emptyTitle.Gravity = GravityFlags.Center;
        empty.AddView(_emptyTitle, Look.Wrap());
        _emptyText = Look.Text(this, EmptyText, 15, p.SubText);
        _emptyText.Gravity = GravityFlags.Center;
        _emptyText.SetMaxWidth(Look.Dp(420));
        empty.AddView(_emptyText, Look.Wrap(0, Look.Dp(8), 0, Look.Dp(_wide ? 16 : 24)));
        // Stacked upright; side by side on its side, where there's width to spare and little height.
        _emptyButtons = _wide ? Look.Row(this, GravityFlags.Center) : Look.Column(this);
        _emptyButtons.AddView(Look.Button(this, "Add files", Style.Primary, AddFiles, Resource.Drawable.ic_add),
            new LinearLayout.LayoutParams(Look.Dp(_wide ? 200 : 240), ViewGroup.LayoutParams.WrapContent));
        var folder = new LinearLayout.LayoutParams(Look.Dp(_wide ? 200 : 240), ViewGroup.LayoutParams.WrapContent);
        if (_wide)
            folder.LeftMargin = Look.Dp(12);
        else
            folder.TopMargin = Look.Dp(10);
        _emptyButtons.AddView(Look.Button(this, "Add folder", Style.Secondary, AddFolder, Resource.Drawable.ic_folder), folder);
        empty.AddView(_emptyButtons, Look.Wrap());
        scroll.AddView(empty);
        _emptyPart = scroll;
        return scroll;
    }

    /// <summary>How it's going and what to do next: below the list upright, beside it on its side.</summary>
    private View BuildPanel()
    {
        var p = Look.P;
        var panel = Look.Column(this);
        panel.SetPadding(Look.Dp(20), Look.Dp(18), Look.Dp(20), Look.Dp(16));

        var top = Look.Row(this, GravityFlags.Top);
        var words = Look.Column(this);
        _statusFirst = Look.Text(this, "", 16, p.Text, bold: true);
        words.AddView(_statusFirst, Look.Fill());
        _statusSecond = Look.Text(this, "", 14, p.SubText);
        // Instructions, like how to get the Switch to find the phone, are said in full.
        _statusSecond.SetMaxLines(_wide ? 12 : 6);
        _statusSecond.Ellipsize = TextUtils.TruncateAt.End;
        words.AddView(_statusSecond, Look.Fill(0, Look.Dp(4)));
        top.AddView(words, Look.Stretch(true));
        _details = Look.IconButton(this, Resource.Drawable.ic_log, "Details", ShowDetails);
        _details.ImageTintList = ColorStateList.ValueOf(p.SubText);
        top.AddView(_details, new LinearLayout.LayoutParams(Look.Dp(44), Look.Dp(44)) { LeftMargin = Look.Dp(8), TopMargin = -Look.Dp(10), RightMargin = -Look.Dp(10) });
        panel.AddView(top, Look.Fill());

        if (_wide)
            panel.AddView(new View(this), Look.Stretch(false));

        _progress = new ProgressBar(this, null, Android.Resource.Attribute.ProgressBarStyleHorizontal)
        {
            Max = 1000,
            ProgressTintList = ColorStateList.ValueOf(p.Accent),
            IndeterminateTintList = ColorStateList.ValueOf(p.Accent),
            ProgressBackgroundTintList = ColorStateList.ValueOf(p.Border),
        };
        panel.AddView(_progress, Look.Fill(0, Look.Dp(12)));

        // The buttons share the width, so the panel reads as one piece whatever's on it.
        var actions = Look.Row(this);
        _analyze = Look.Button(this, "Analyze", Style.Secondary, () => _session.Analyze());
        _compress = Look.Button(this, "Compress", Style.Primary, PressCompress, 0, 10, 0);
        _compressMenu = Look.Button(this, "", Style.Primary, OpenCompressMenu, Resource.Drawable.ic_chevron_down, 0, 10);
        _compressMenu.ContentDescription = "More things to do with the list";
        _compressMenu.SetPadding(0, 0, 0, 0);
        _stop = Look.Button(this, "Stop", Style.Secondary, () => _session.Stop());
        actions.AddView(_analyze, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WrapContent, 1) { RightMargin = Look.Dp(10) });
        actions.AddView(_compress, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WrapContent, 1.4f) { RightMargin = Math.Max(Look.Dp(1), 1) });
        actions.AddView(_compressMenu, new LinearLayout.LayoutParams(Look.Dp(48), ViewGroup.LayoutParams.WrapContent));
        actions.AddView(_stop, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WrapContent, 1));
        panel.AddView(actions, Look.Fill(0, Look.Dp(14)));
        return panel;
    }

    private void Refresh()
    {
        Interlocked.Exchange(ref _pending, 0);
        var s = _session.Snapshot();
        _state = s;
        bool busy = s.IsBusy;
        bool repack = _session.Settings.Get("--nocompress") == "1";
        int ticked = s.Rows.Count(r => r.Selected);

        _adapter.SetData(s);
        bool empty = _adapter.Count == 0;
        _listPart.Visibility = empty ? ViewStates.Gone : ViewStates.Visible;
        _emptyPart.Visibility = empty ? ViewStates.Visible : ViewStates.Gone;
        bool reading = s.Activity == SessionActivity.Reading;
        _emptySpinner.Visibility = reading ? ViewStates.Visible : ViewStates.Gone;
        _emptyIcon.Visibility = reading ? ViewStates.Gone : ViewStates.Visible;
        _emptyTitle.Text = reading ? "Reading your games" : "Add your games";
        _emptyText.Text = reading ? s.ReadingText : EmptyText;
        _emptyButtons.Visibility = reading ? ViewStates.Gone : ViewStates.Visible;

        int games = s.Rows.Length;
        string counted = $"{games} {(games == 1 ? "game" : "games")}";
        _count.Text = games == 0 ? "" : ticked == games ? counted : $"{counted}  ·  {ticked} ticked";
        _selectAll.Text = games > 0 && s.Rows.All(r => r.Selected) ? "Select none" : "Select all";
        Show(_selectAll, games > 0);
        Look.Enable(_selectAll, !busy);
        foreach (var button in new View[] { _add, _options, _more })
            Look.Enable(button, !busy);

        // What comes next goes on the big button: compressing while anything ticked is left to do, and then sending it to the Switch.
        bool canCompress = s.Rows.Any(r => r.Selected && !r.IsDone(BatchMode.Convert));
        _sendNext = !canCompress && s.Rows.Any(r => r.IsDone(BatchMode.Convert) || r.IsCompressed);
        Look.Label(_compress, _sendNext ? "Send to Switch" : (repack ? "Repack" : "Compress") + (ticked < games && ticked > 0 ? $" {ticked}" : ""),
            _sendNext ? Resource.Drawable.ic_send : 0);
        bool listed = games > 0;
        Show(_stop, busy);
        Show(_compress, !busy && listed);
        Show(_compressMenu, !busy && listed);
        // Only while a ticked game can use it, rather than greyed out.
        Show(_analyze, !busy && s.Rows.Any(r => r.Selected && r.NeedsEstimate && !r.IsCompressed));
        Look.Enable(_compress, canCompress || _sendNext);
        Show(_details, s.Log.Length > 0);

        var fraction = Status.Fraction(s);
        Show(_progress, busy);
        _progress.Indeterminate = busy && fraction is null;
        if (fraction is { } done)
            _progress.Progress = (int)(done * 1000);

        var (first, tone, second) = Status.Describe(s, _session.Settings);
        var p = Look.P;
        _statusFirst.Text = first;
        _statusFirst.SetTextColor(tone switch { Tone.Good => p.Good, Tone.Warn => p.Warn, Tone.Bad => p.Bad, Tone.Quiet => p.SubText, _ => p.Text });
        Show(_statusFirst, first.Length > 0);
        _statusSecond.Text = second;
        Show(_statusSecond, second.Length > 0);
        // With nothing listed and nothing going on, the empty list says it all.
        bool panel = !empty || busy || s.Summary is not null;
        if (panel != (_panel.Visibility == ViewStates.Visible))
        {
            Show(_panel, panel);
            _panel.RequestApplyInsets();
        }

        if (_logText is not null && s.Log.Length != _logShown)
            ShowLog(s.Log);
        RefreshBanners(s);

        // A job keeps going with the screen off, which takes the service.
        if (busy && !_wasBusy)
            WorkService.Start(this);
        _wasBusy = busy;
    }

    private static void Show(View view, bool shown) => view.Visibility = shown ? ViewStates.Visible : ViewStates.Gone;

    /// <summary>Everything that's been said, in a window of its own, kept up to date while it's open.</summary>
    private void ShowDetails()
    {
        var p = Look.P;
        _logText = Look.Text(this, "", 12, p.SubText);
        _logText.Typeface = Typeface.Monospace;
        _logText.SetTextIsSelectable(true);
        _logText.SetPadding(Look.Dp(20), Look.Dp(8), Look.Dp(20), Look.Dp(8));
        _logScroll = new ScrollView(this);
        _logScroll.AddView(_logText);
        _logShown = -1;
        ShowLog(_state.Log);
        new AlertDialog.Builder(this)
            .SetTitle("Details")!
            .SetView(_logScroll)!
            .SetPositiveButton("Close", (_, _) => { })!
            .SetOnDismissListener(new Dismissed(() =>
            {
                _logText = null;
                _logScroll = null;
            }))!
            .Show();
    }

    private sealed class Dismissed(Action dismissed) : Java.Lang.Object, IDialogInterfaceOnDismissListener
    {
        public void OnDismiss(IDialogInterface? dialog) => dismissed();
    }

    private void ShowLog(LogLine[] lines)
    {
        if (_logText is null)
            return;
        var p = Look.P;
        var text = new SpannableStringBuilder();
        foreach (var line in lines.TakeLast(400))
        {
            int start = text.Length();
            text.Append(line.Text + "\n");
            Color? color = line.Level switch { UiLevel.Error => p.Bad, UiLevel.Warning => p.Warn, UiLevel.Success => p.Good, UiLevel.Heading => p.Text, _ => null };
            if (color is { } c)
                text.SetSpan(new ForegroundColorSpan(c), start, text.Length(), SpanTypes.ExclusiveExclusive);
        }
        _logText.SetText(text, TextView.BufferType.Spannable);
        _logShown = lines.Length;
        _logScroll?.Post(() => _logScroll?.FullScroll(FocusSearchDirection.Down));
    }

    /// <summary>Adding is one button at the top: files, or a folder to look through.</summary>
    private void OpenAdd()
    {
        var menu = new PopupMenu(this, _add, GravityFlags.End);
        menu.Menu!.Add(0, 1, 0, "Add files");
        menu.Menu.Add(0, 2, 0, "Add folder");
        menu.MenuItemClick += (_, e) =>
        {
            if (e.Item!.ItemId == 1)
                AddFiles();
            else
                AddFolder();
        };
        menu.Show();
    }

    /// <summary>What needs doing before anything else, at the top: access to files, the keys, and a newer version.</summary>
    private void RefreshBanners(SessionSnapshot s)
    {
        bool access = Storage.HasAccess(this);
        string key = $"{access}|{s.KeyProblem is null}|{AppState.PendingVersion}";
        if (key == _banners)
            return;
        _banners = key;
        _bannerHost.RemoveAllViews();
        if (!access)
            AddBanner("Allow access to your files", "It reads your games where they are and saves the compressed copies beside them.", "Allow",
                () => Storage.AskForAccess(this));
        if (s.KeyProblem is not null)
            AddBanner("Your keys are needed first", "Choose the prod.keys file from your Switch. It's kept inside this app.", "Choose keys", ChooseKeys);
        if (AppState.PendingVersion is { } version)
            AddBanner($"Version {version} is ready", "It's been downloaded and checked. Android asks before installing it.", "Install",
                () => Try(() => AppState.InstallPending(this)));
    }

    private void AddBanner(string title, string text, string action, Action click)
    {
        var p = Look.P;
        var banner = Look.Row(this);
        banner.Background = Look.Rounded(p.WarnSurface, 16);
        banner.SetPadding(Look.Dp(14), Look.Dp(10), Look.Dp(8), Look.Dp(10));
        var words = Look.Column(this);
        words.AddView(Look.Text(this, title, 15, p.Text, bold: true), Look.Wrap());
        words.AddView(Look.Text(this, text, 13, p.SubText), Look.Wrap(0, Look.Dp(2)));
        banner.AddView(words, Look.Stretch(true));
        banner.AddView(Look.Button(this, action, Style.Secondary, click), Look.Wrap(Look.Dp(8)));
        _bannerHost.AddView(banner, Look.Fill(0, 0, 0, Look.Dp(12)));
    }

    private void ItemTapped(int position)
    {
        if (_state.IsBusy)
            return;
        switch (_adapter.Items[position])
        {
            case TitleAdapter.Item.Title(var row):
                _session.Toggle(row);
                break;
            case TitleAdapter.Item.Issue(var issue):
                new AlertDialog.Builder(this)
                    .SetMessage(issue.Message)!
                    .SetPositiveButton("Remove from the list", (_, _) => _session.Remove(issue))!
                    .SetNegativeButton("Close", (_, _) => { })!
                    .Show();
                break;
            case TitleAdapter.Item.Note { Link.Length: > 0 } note:
                bool show = note.Link == "Show them";
                _session.Settings.Set("--showcompressed", show ? "1" : "0");
                _session.Settings.Save();
                _session.OptionChanged("--showcompressed");
                break;
        }
    }

    private void ItemHeld(View view, int position)
    {
        if (_state.IsBusy || _adapter.Items[position] is not TitleAdapter.Item.Title(var row))
            return;
        var menu = new PopupMenu(this, view, GravityFlags.End);
        if (row.Notes.Length > 0)
            menu.Menu!.Add(0, 1, 0, "What's to know");
        menu.Menu!.Add(0, 2, 0, "Remove from the list");
        menu.MenuItemClick += (_, e) =>
        {
            if (e.Item!.ItemId == 1)
                ShowNotes(row);
            else
                _session.Remove(row);
        };
        menu.Show();
    }

    internal void ShowNotes(TitleRow row) =>
        new AlertDialog.Builder(this).SetTitle(row.Name)!.SetMessage(string.Join("\n\n", row.Notes))!
            .SetPositiveButton("Close", (_, _) => { })!
            .SetNeutralButton("Remove from the list", (_, _) =>
            {
                if (!_state.IsBusy)
                    _session.Remove(row);
            })!
            .Show();

    private void PressCompress()
    {
        if (_sendNext)
        {
            _session.SendToSwitch();
            return;
        }
        if (!_state.Rows.Any(r => r.Selected && !r.IsDone(BatchMode.Convert)))
            return;
        var names = _session.TickedWithoutUpdate();
        if (names.Length == 0)
        {
            _session.Compress();
            return;
        }
        const int NamesShown = 6;
        string list = string.Join("\n", names.Take(NamesShown)) + (names.Length > NamesShown ? $"\nand {names.Length - NamesShown} more" : "");
        new AlertDialog.Builder(this)
            .SetMessage($"With compression off, repacking only makes a title smaller by making its update part of it, and these have none:\n\n{list}\n\nUntick them?")!
            .SetPositiveButton("Untick them", (_, _) =>
            {
                _session.UntickWithoutUpdate();
                _session.Compress();
            })!
            .SetNeutralButton("Repack them too", (_, _) => _session.Compress())!
            .SetNegativeButton("Cancel", (_, _) => { })!
            .Show();
    }

    private void OpenCompressMenu()
    {
        bool repack = _session.Settings.Get("--nocompress") == "1";
        var menu = new PopupMenu(this, _compressMenu, GravityFlags.End);
        menu.Menu!.Add(0, 1, 0, repack ? "Repack" : "Compress");
        menu.Menu.Add(0, 2, 0, "Send to Switch");
        if (_state.Rows.Any(r => r.Selected && !r.IsFolder && !r.IsDone(BatchMode.Extract)))
            menu.Menu.Add(0, 3, 0, "Extract to folders");
        menu.MenuItemClick += (_, e) =>
        {
            switch (e.Item!.ItemId)
            {
                case 1: PressCompress(); break;
                case 2: _session.SendToSwitch(); break;
                case 3: _session.Extract(); break;
            }
        };
        menu.Show();
    }

    private void OpenMore()
    {
        var menu = new PopupMenu(this, _more, GravityFlags.End);
        menu.Menu!.Add(0, 1, 0, "Choose keys…");
        menu.Menu.Add(0, 2, 0, "Check an NSP…");
        if (_state.Rows.Length + _state.Issues.Length > 0)
            menu.Menu.Add(0, 4, 0, "Clear the list");
        menu.Menu.Add(0, 3, 0, "About");
        menu.MenuItemClick += (_, e) =>
        {
            switch (e.Item!.ItemId)
            {
                case 1: ChooseKeys(); break;
                case 2: Pick(Storage.PickFiles(false), VerifyCode); break;
                case 3: ShowAbout(); break;
                case 4: _session.RemoveAll(); break;
            }
        };
        menu.Show();
    }

    private void ShowAbout() => new AlertDialog.Builder(this)
        .SetTitle($"{AppInfo.Name} {AppInfo.Version}")!
        .SetMessage("Builds NSP files, and converts NSP, NSZ, XCI and XCZ files to them, with the game data LZ4 compressed through the NCA compression layer. Your original files are never changed.\n\nFree software under the GNU General Public License, version 2.")!
        .SetPositiveButton("Close", (_, _) => { })!
        .Show();

    private void AddFiles()
    {
        if (NeedsAccess())
            return;
        Pick(Storage.PickFiles(true), AddFilesCode);
    }

    private void AddFolder()
    {
        if (NeedsAccess())
            return;
        Pick(Storage.PickFolder(), AddFolderCode);
    }

    private void ChooseKeys() => Pick(Storage.PickFiles(false), KeysCode);

    /// <summary>Games can only be read where they are with access to files, so it's asked for first.</summary>
    private bool NeedsAccess()
    {
        if (Storage.HasAccess(this))
            return false;
        new AlertDialog.Builder(this)
            .SetTitle("Allow access to your files")!
            .SetMessage("hacBrewPackLZ reads your games where they are and saves the compressed copies beside them, as on a PC. Android calls that access to all files.")!
            .SetPositiveButton("Allow", (_, _) => Storage.AskForAccess(this))!
            .SetNegativeButton("Not now", (_, _) => { })!
            .Show();
        return true;
    }

    private void Pick(Intent intent, int code)
    {
        try
        {
            StartActivityForResult(intent, code);
        }
        catch (ActivityNotFoundException)
        {
            Say("This phone has no file picker to choose with.");
        }
    }

    protected override void OnActivityResult(int requestCode, Result resultCode, Intent? data)
    {
        base.OnActivityResult(requestCode, resultCode, data);
        if (resultCode != Result.Ok)
            return;
        switch (requestCode)
        {
            case AddFilesCode:
            {
                var (paths, failed) = Storage.PathsFrom(this, data);
                if (paths.Count > 0)
                    _session.AddInputs(paths);
                if (failed.Count > 0)
                    Say($"Couldn't find where {string.Join(", ", failed)} {(failed.Count == 1 ? "is" : "are")} stored. Choose from the phone's storage or memory card in the picker's menu, rather than from Recent.");
                break;
            }
            case AddFolderCode:
                if (Storage.FolderFrom(data) is { } folder)
                    _session.AddInputs([folder]);
                else
                    Say("Couldn't use that folder. Choose one on the phone's storage or memory card.");
                break;
            case KeysCode:
                if (Storage.KeepKeys(this, data) is { } problem)
                {
                    Say(problem);
                    break;
                }
                // The keys kept inside the app are what's used from now on.
                _session.Settings.Set("--keyset", "");
                _session.Settings.Save();
                _session.ReloadKeys();
                Toast.MakeText(this, "Keys saved", ToastLength.Short)!.Show();
                break;
            case VerifyCode:
            {
                var (paths, failed) = Storage.PathsFrom(this, data);
                if (paths.Count > 0)
                    _session.Verify(paths[0], null, null);
                else if (failed.Count > 0)
                    Say("Couldn't find where that file is stored. Choose it from the phone's storage or memory card.");
                break;
            }
        }
    }

    private void Say(string message) =>
        new AlertDialog.Builder(this).SetMessage(message)!.SetPositiveButton("OK", (_, _) => { })!.Show();

    private void Try(Action action)
    {
        try
        {
            action();
        }
        catch (Exception e) when (e is IOException or Java.Lang.Exception)
        {
            Say(e.Message);
        }
    }
}
