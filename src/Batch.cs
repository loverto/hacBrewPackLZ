using System.Buffers.Binary;
using System.Diagnostics;
using System.Security.Cryptography;
using System.Text;

namespace HacBrewPackLz;

internal enum BatchMode
{
    Ask,
    Analyze,
    Convert,
    Extract,
}

internal enum SectionPlan
{
    CompressRomFs,
    RebuildRomFs,
    RebuildPfs0,
    PassThrough,
}

/// <summary>A file that can't be used, with the reason.</summary>
internal sealed record InputIssue(string Path, string Message);

/// <summary>What's known of a title from the start of its file.</summary>
internal sealed record TitleSummary(ulong TitleId, byte Type, uint Version, ulong LinkedId, long Bytes, bool HoldsOnlyPart, string? Name, string? DisplayVersion, byte[]? Icon);

/// <summary>Where one section of a title comes from: an update's section may still read from its base game.</summary>
internal readonly record struct SectionSource(NcaFile Owner, NcaFsSection Section, NcaFile? Original);

internal sealed class TitleItem
{
    public required GameArchive Archive { get; init; }
    public required ContentMeta Meta { get; init; }
    /// <summary>Where the content meta is, in the file.</summary>
    public required string MetaName { get; init; }
    /// <summary>What it's made with. If the content meta had to be worked out, that's the program instead.</summary>
    public required NcaFile MetaNca { get; init; }
}

/// <summary>One content of a title: an update's NCA takes over from the base game's, but may still read from it.</summary>
internal sealed record ContentPair(byte Type, byte IdOffset, NcaFile? Base, NcaFile? Patch)
{
    public NcaFile Primary => Patch ?? Base!;

    /// <summary>
    /// Section numbers in the order the sections lie in the file, which needn't be the order they're numbered in. Going
    /// through them like this means a solid NCZ gets read from front to back only once.
    /// </summary>
    public IEnumerable<int> SectionsInFileOrder() =>
        Enumerable.Range(0, Primary.Sections.Length).Where(i => SectionAt(i) is not null).OrderBy(i => SectionAt(i)!.Value.Section.Offset);

    public void ReleaseMemory()
    {
        Base?.ReleaseMemory();
        Patch?.ReleaseMemory();
    }

    public SectionSource? SectionAt(int index)
    {
        if (Patch?.Sections[index] is { } patched)
            return new SectionSource(Patch, patched, Base);
        if (Base?.Sections[index] is { } own)
            return new SectionSource(Base, own, null);
        return null;
    }
}

internal sealed class TitleJob
{
    /// <summary>It's come up: a game compressed on its own, with its original update installed beside it, doesn't open.</summary>
    public const string UpdatesWontWork = "An update made for the original game won't work with a compressed copy of it, and the game won't open with one installed. To keep an update, give it along with the game, and they come out as one title.";

    public required TitleItem Main { get; init; }
    public TitleItem? Update { get; init; }
    public required List<ContentPair> Contents { get; init; }
    public required long InputBytes { get; init; }
    public string? TitleName { get; init; }

    /// <summary>The picture the Switch shows for it, as the JPEG it's kept as.</summary>
    public byte[]? Icon { get; init; }

    public bool IsBaseGame => Main.Meta.Type == Cnmt.MetaApplication;

    /// <summary>The game it's part of: itself for a base game, and the game a DLC is for.</summary>
    public ulong ApplicationId => IsBaseGame ? Main.Meta.TitleId : Main.Meta.LinkedId;

    /// <summary>Something this tool made, which only gets made once there's nothing newer to make it from.</summary>
    public bool IsOwnOutput => Update is null && TitleSet.IsOwnOutput(Main.Archive.FilePath);

    /// <summary>What there is to know about it that isn't the title itself: other copies of it, and what was left aside.</summary>
    public List<string> Notes { get; } = [];

    public void ReleaseMemory() => Contents.ForEach(c => c.ReleaseMemory());

    public string DisplayName => TitleName ?? Path.GetFileNameWithoutExtension(Main.Archive.FilePath);

    public string Detail
    {
        get
        {
            var meta = Main.Meta;
            if (!IsBaseGame)
                return $"DLC v{meta.Version}";
            return Update is { } u
                ? $"base v{meta.Version} + update v{u.Meta.Version}, repacked as one title"
                : $"base v{meta.Version}";
        }
    }

    public string Describe() => $"{DisplayName} [{Main.Meta.TitleId:X16}]: {Detail}";

    public string Stem(uint version, bool sharedFile)
    {
        var meta = Main.Meta;
        if (IsBaseGame && TitleName is { } name)
            return $"{LocalNames.ForOutputName(name)} [{meta.TitleId:X16}][v{version}]";
        string stem = LocalNames.ForOutputName(Path.GetFileNameWithoutExtension(Main.Archive.FilePath));
        return sharedFile ? $"{stem} [{meta.TitleId:X16}]" : stem;
    }
}

/// <summary>Opens the input files and works out which titles they hold and which update goes with which base game.</summary>
internal sealed class TitleSet : IDisposable
{
    private const string OwnOutputMarker = "[LZ4]";

    /// <summary>What this tool makes is named so, which says it's compressed without reading it.</summary>
    public static bool IsOwnOutput(string path) => Path.GetFileName(path).Contains(OwnOutputMarker, StringComparison.OrdinalIgnoreCase);

    /// <summary>A game this small with nothing else to it isn't a game, but something like a forwarder.</summary>
    private const long SmallGameBytes = 1 << 20;

    private readonly Keyset _keyset;
    private readonly TicketStore _tickets;
    private readonly List<GameArchive> _archives = [];
    private readonly List<TitleItem> _items = [];

    public List<TitleJob> Jobs { get; } = [];
    public List<InputIssue> Problems { get; } = [];
    public List<string> Notes { get; } = [];

    private TitleSet(Keyset keyset)
    {
        _keyset = keyset;
        _tickets = new TicketStore(keyset);
    }

    public bool IsInputPath(string path) =>
        _archives.Any(a => string.Equals(Path.GetFullPath(a.FilePath), Path.GetFullPath(path), StringComparison.OrdinalIgnoreCase));

    public bool SharesFile(TitleJob job) => _items.Count(i => i.Archive == job.Main.Archive && i.Meta.Type != Cnmt.MetaPatch) > 1;

    /// <summary>Opens the files without putting their titles together into games, which is all <see cref="Summarize"/> needs. A lone update
    /// isn't a problem until it's to be done something with.</summary>
    public static TitleSet OpenOnly(IEnumerable<string> paths, Keyset keyset)
    {
        var set = new TitleSet(keyset);
        set.AddFiles(paths.ToList(), null);
        return set;
    }

    /// <summary>Opens every file. <paramref name="opened"/> hears how many of how many have been, as they are, from any thread.</summary>
    public static TitleSet Load(IEnumerable<string> inputs, Keyset keyset, Action<int, int>? opened = null)
    {
        var set = new TitleSet(keyset);
        set.AddFiles(Expand(inputs, set.Notes, set.Problems), opened);
        set.Group();
        return set;
    }

    public void Dispose()
    {
        foreach (var archive in _archives)
            archive.Dispose();
    }

    /// <summary>Each title in the files, without going into any more of them than that takes. The same as the Switch's, which is what asks for it.</summary>
    public List<TitleSummary> Summarize()
    {
        var list = new List<TitleSummary>();
        foreach (var item in _items)
        {
            bool part = false;
            string? name = null, displayVersion = null;
            byte[]? icon = null;
            foreach (var record in item.Meta.Records)
            {
                try
                {
                    if (record.Type == Cnmt.ContentTypeProgram && item.Meta.Type == Cnmt.MetaApplication)
                        part = part || OpenContent(item, record).HoldsOnlyPart;
                    else if (record.Type == Cnmt.ContentTypeControl)
                        (name, icon, displayVersion) = ReadControl([new ContentPair(record.Type, record.IdOffset, OpenContent(item, record), null)]);
                }
                catch (Exception e) when (e is ToolException or IOException or CryptographicException)
                {
                    // A name and an icon are only niceties. Any real damage gets reported when the title itself is gone through.
                }
            }
            list.Add(new TitleSummary(item.Meta.TitleId, item.Meta.Type, item.Meta.Version, item.Meta.LinkedId, InputBytesOf(item, null), part, name, displayVersion, icon));
        }
        return list;
    }

    /// <summary>Applies --only and --skip, which go by title ID or part of the name.</summary>
    public void Filter(Options options)
    {
        static bool Matches(TitleJob job, List<string> patterns) => patterns.Any(p =>
            p.Equals($"{job.Main.Meta.TitleId:X16}", StringComparison.OrdinalIgnoreCase) || job.DisplayName.Contains(p, StringComparison.OrdinalIgnoreCase));

        int left = Jobs.RemoveAll(job => (options.OnlyTitles.Count > 0 && !Matches(job, options.OnlyTitles)) || Matches(job, options.SkipTitles));
        if (left > 0)
            Notes.Add($"Left out {left} title(s) because of --only or --skip");
        int small = LeaveOutSmall(options);
        if (small > 0)
            Notes.Add($"Left out {small} game(s) under 1 MB because of --hidesmall");
    }

    /// <summary>Applies --hidesmall, and says how many it left out. An update or a DLC can be small and still be what's wanted, and so can a game
    /// that has DLC.</summary>
    public int LeaveOutSmall(Options options)
    {
        if (!options.HideSmall)
            return 0;
        var withDlc = Jobs.Where(j => !j.IsBaseGame).Select(j => j.ApplicationId).ToHashSet();
        return Jobs.RemoveAll(job => job.IsBaseGame && job.Update is null && job.InputBytes < SmallGameBytes && !withDlc.Contains(job.ApplicationId));
    }

    /// <summary>Turns files and folders into a list of files, searching folders and subfolders for game files. Given somewhere to put them, game
    /// folders go there instead of being searched.</summary>
    public static List<string> Expand(IEnumerable<string> inputs, List<string> notes, List<InputIssue> problems, List<string>? gameFolders = null)
    {
        var files = new List<string>();
        var seen = new HashSet<string>(LocalNames.PathComparer);
        void Add(string path)
        {
            if (seen.Add(Path.GetFullPath(path)))
                files.Add(path);
        }

        foreach (string input in inputs)
        {
            if (Directory.Exists(input))
            {
                var folders = gameFolders is null ? [] : GameFolder.FindIn(input);
                foreach (string folder in folders)
                {
                    if (!gameFolders!.Contains(folder, LocalNames.PathComparer))
                        gameFolders!.Add(folder);
                }
                var everywhere = new EnumerationOptions { RecurseSubdirectories = true, IgnoreInaccessible = true, MatchCasing = MatchCasing.CaseInsensitive, AttributesToSkip = 0 };
                var found = Directory.EnumerateFiles(input, "*", everywhere).Where(GameArchive.IsGameFile)
                    .Where(p => !folders.Any(f => p.StartsWith(f + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)))
                    .OrderBy(p => p, StringComparer.OrdinalIgnoreCase).ToList();
                // What this tool already made is read too: when it's as new as what it was made from, the title is done.
                found.ForEach(Add);
            }
            else if (!File.Exists(input))
            {
                problems.Add(new InputIssue(input, $"'{input}' not found"));
            }
            else
            {
                Add(input);
            }
        }
        return files;
    }

    private sealed class OpenedFile
    {
        public GameArchive? Archive;
        public readonly List<TitleItem> Items = [];
        public readonly List<InputIssue> Problems = [];
    }

    /// <summary>Anything unexpected comes out as itself, as it would have one at a time.</summary>
    private static void Together(int count, Action<int> work)
    {
        try
        {
            Parallel.For(0, count, work);
        }
        catch (AggregateException e) when (e.InnerException is not null)
        {
            System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(e.InnerException).Throw();
        }
    }

    /// <summary>Several at a time, as each only takes a few small reads and a little work. What comes of them goes in the order they were given.</summary>
    private void AddFiles(List<string> paths, Action<int, int>? progress)
    {
        var opened = new OpenedFile[paths.Count];
        int done = 0;
        progress?.Invoke(0, paths.Count);
        Together(paths.Count, i =>
        {
            opened[i] = OpenFile(paths[i]);
            progress?.Invoke(Interlocked.Increment(ref done), paths.Count);
        });
        foreach (var file in opened)
        {
            if (file.Archive is not null)
                _archives.Add(file.Archive);
            _items.AddRange(file.Items);
            Problems.AddRange(file.Problems);
        }
    }

    private OpenedFile OpenFile(string path)
    {
        var opened = new OpenedFile();
        try
        {
            var nsp = new GameArchive(path);
            opened.Archive = nsp;
            _tickets.AddFrom(nsp);

            var metas = nsp.Entries.Where(e => e.Name.EndsWith(".cnmt.nca", StringComparison.OrdinalIgnoreCase)).ToList();
            if (metas.Count == 0)
                opened.Problems.Add(new InputIssue(path, $"'{Path.GetFileName(path)}' has no content meta, so it isn't an installable title"));
            foreach (var entry in metas)
            {
                if (entry.Size < 0xC00)
                {
                    opened.Items.Add(ItemFromContents(nsp, entry));
                    continue;
                }
                var nca = new NcaFile(nsp.Open(entry), entry.Name, _keyset, _tickets);
                var section = nca.Sections.FirstOrDefault(s => s?.FsType == NcaFsSection.FsPartition)
                    ?? throw new ToolException($"{entry.Name} has no PFS0 section");
                var pfs = nca.OpenPfs0(section, null);
                var cnmt = pfs.Files.FirstOrDefault(f => f.Name.EndsWith(".cnmt", StringComparison.OrdinalIgnoreCase))
                    ?? throw new ToolException($"{entry.Name} holds no .cnmt file");
                opened.Items.Add(new TitleItem { Archive = nsp, MetaName = entry.Name, MetaNca = nca, Meta = ContentMeta.Parse(pfs.ReadAll(cnmt), entry.Name) });
            }
        }
        catch (Exception e) when (e is ToolException or IOException or UnauthorizedAccessException or CryptographicException)
        {
            opened.Problems.Add(new InputIssue(path, $"'{Path.GetFileName(path)}': {e.Message}"));
        }
        return opened;
    }

    /// <summary>Sphaira's forwarders have the wrong size recorded for their content meta, so that a dump of one only holds the start of it. All that
    /// was in it can be told from a program and its control data, as it's the same for all of them.</summary>
    private TitleItem ItemFromContents(GameArchive nsp, GameArchive.Entry metaEntry)
    {
        string why = $"{metaEntry.Name} is only {metaEntry.Size} bytes, where an NCA takes at least 3 KB";
        const int HeaderSize = 0x20, ExtendedSize = 0x10, RecordSize = 0x38, DigestSize = 0x20, Parts = 2;
        NcaFile? program = null;
        var entries = new GameArchive.Entry?[Parts];
        ulong id = 0;
        foreach (var entry in nsp.Entries)
        {
            if (entry.Name == metaEntry.Name || entry.Name.EndsWith(".tik", StringComparison.OrdinalIgnoreCase) || entry.Name.EndsWith(".cert", StringComparison.OrdinalIgnoreCase))
                continue;
            if (!entry.Name.EndsWith(".nca", StringComparison.OrdinalIgnoreCase))
                throw new ToolException(why);
            var nca = new NcaFile(nsp.Open(entry), entry.Name, _keyset, _tickets);
            int part = nca.ContentType == NcaContentType.Program ? 0 : nca.ContentType == NcaContentType.Control ? 1 : -1;
            if (part < 0 || entries[part] is not null || (id != 0 && id != nca.ProgramId))
                throw new ToolException(why);
            entries[part] = entry;
            id = nca.ProgramId;
            if (part == 0)
                program = nca;
        }
        if (entries[0] is null || entries[1] is null || program is null)
            throw new ToolException(why);

        var raw = new byte[HeaderSize + ExtendedSize + Parts * RecordSize + DigestSize];
        var r = raw.AsSpan();
        BinaryPrimitives.WriteUInt64LittleEndian(r, id);
        r[0x0C] = Cnmt.MetaApplication;
        BinaryPrimitives.WriteUInt16LittleEndian(r[0x0E..], ExtendedSize);
        BinaryPrimitives.WriteUInt16LittleEndian(r[0x10..], Parts);
        BinaryPrimitives.WriteUInt64LittleEndian(r[HeaderSize..], id | 0x800);
        for (int part = 0; part < Parts; part++)
        {
            var e = r.Slice(HeaderSize + ExtendedSize + part * RecordSize, RecordSize);
            var entry = entries[part]!;
            string hex = entry.Name[..^4];
            if (hex.Length != 32 || !hex.All(Uri.IsHexDigit))
                throw new ToolException(why);
            Convert.FromHexString(hex).CopyTo(e[0x20..]);
            for (int b = 0; b < 6; b++)
                e[0x30 + b] = (byte)(entry.Size >> (8 * b));
            e[0x36] = part == 0 ? Cnmt.ContentTypeProgram : Cnmt.ContentTypeControl;
        }
        return new TitleItem { Archive = nsp, MetaName = metaEntry.Name, MetaNca = program, Meta = ContentMeta.Parse(raw, metaEntry.Name) };
    }

    /// <summary>
    /// One job for each base game, with its newest update, and for each DLC. Of several copies of the same one, the newest is used, and the others
    /// are noted on the job. What this tool already compressed takes the place of what it was made from when it's as new, so it isn't done twice.
    /// </summary>
    private void Group()
    {
        var updates = _items.Where(i => i.Meta.Type == Cnmt.MetaPatch).ToList();
        var used = new HashSet<TitleItem>();
        var wanted = new List<(TitleItem Main, TitleItem? Update, List<string> Notes)>();

        foreach (var group in _items.Where(i => i.Meta.Type == Cnmt.MetaApplication).GroupBy(i => i.Meta.TitleId))
        {
            var notes = new List<string>();
            var candidates = updates.Where(u => u.Meta.LinkedId == group.Key).ToList();
            used.UnionWith(candidates);
            var originals = group.Where(i => !IsOwnOutput(i.Archive.FilePath)).ToList();
            TitleItem? main = null, update = null;
            if (originals.Count > 0)
            {
                main = NewestAndNoteOthers(originals, "base game", notes);
                if (candidates.Count > 0)
                    update = NewestAndNoteOthers(candidates, "update", notes);
                if (update is not null && !UpdateGoesWith(update, main))
                {
                    notes.Add($"Its update v{update.Meta.Version} in '{Path.GetFileName(update.Archive.FilePath)}' was left aside, as the base game is already v{main.Meta.Version}");
                    update = null;
                }
            }
            else if (candidates.Count > 0)
            {
                notes.AddRange(candidates.Select(u => $"Its update v{u.Meta.Version} is in '{Path.GetFileName(u.Archive.FilePath)}'"));
            }
            wanted.Add(PreferCompressed(group, main, update, notes));
        }

        foreach (var group in _items.Where(i => i.Meta.Type == Cnmt.MetaAddOnContent).GroupBy(i => i.Meta.TitleId))
        {
            var notes = new List<string>();
            var originals = group.Where(i => !IsOwnOutput(i.Archive.FilePath)).ToList();
            var main = originals.Count > 0 ? NewestAndNoteOthers(originals, "DLC", notes) : null;
            wanted.Add(PreferCompressed(group, main, null, notes));
        }

        // Several at a time here too, and in the same order however quickly each one comes.
        var made = new (TitleJob? Job, InputIssue? Problem)[wanted.Count];
        Together(wanted.Count, i => made[i] = MakeJob(wanted[i].Main, wanted[i].Update));
        for (int i = 0; i < made.Length; i++)
        {
            var (job, problem) = made[i];
            if (job is not null)
            {
                job.Notes.AddRange(wanted[i].Notes);
                Jobs.Add(job);
            }
            if (problem is not null)
                Problems.Add(problem);
        }

        foreach (var update in updates.Where(u => !used.Contains(u)))
        {
            Problems.Add(new InputIssue(update.Archive.FilePath, $"'{Path.GetFileName(update.Archive.FilePath)}' is an update (v{update.Meta.Version}) without its base game {update.Meta.LinkedId:X16}. " +
                         "Updates can't be rebuilt alone: add the base game to the same run"));
        }

        foreach (var other in _items.Where(i => i.Meta.Type is not (Cnmt.MetaApplication or Cnmt.MetaPatch or Cnmt.MetaAddOnContent)))
            Problems.Add(new InputIssue(other.Archive.FilePath, $"'{Path.GetFileName(other.Archive.FilePath)}' holds content meta type 0x{other.Meta.Type:x2}, which isn't supported"));
    }

    /// <summary>The newest compressed copy, if it's at least as new as what there is to make one from. Otherwise what to make one from.</summary>
    private static (TitleItem Main, TitleItem? Update, List<string> Notes) PreferCompressed(IEnumerable<TitleItem> group, TitleItem? main, TitleItem? update, List<string> notes)
    {
        var compressed = group.Where(i => IsOwnOutput(i.Archive.FilePath)).OrderByDescending(i => i.Meta.Version).ToList();
        uint madeFrom = Math.Max(main?.Meta.Version ?? 0, update?.Meta.Version ?? 0);
        if (compressed.Count > 0 && (main is null || compressed[0].Meta.Version >= madeFrom))
        {
            foreach (var older in compressed.Skip(1))
                notes.Add($"Another compressed copy, v{older.Meta.Version}, is in '{Path.GetFileName(older.Archive.FilePath)}'");
            if (main is not null)
            {
                string from = update is null ? $"'{Path.GetFileName(main.Archive.FilePath)}'" : $"'{Path.GetFileName(main.Archive.FilePath)}' and '{Path.GetFileName(update.Archive.FilePath)}'";
                notes.Insert(0, $"Compressed from {from}, which are here too");
            }
            return (compressed[0], null, notes);
        }
        foreach (var older in compressed)
            notes.Add($"An older compressed copy, v{older.Meta.Version}, is in '{Path.GetFileName(older.Archive.FilePath)}'. Compressing again makes one of v{madeFrom}");
        return (main!, update, notes);
    }

    /// <summary>An update is newer than the base game it's for, unless that base game was cut down to go with it, in which case they have the same version.</summary>
    private bool UpdateGoesWith(TitleItem update, TitleItem main)
    {
        if (update.Meta.Version != main.Meta.Version)
            return update.Meta.Version > main.Meta.Version;
        try
        {
            return main.Meta.Records.Where(r => r.Type == Cnmt.ContentTypeProgram).Any(r => OpenContent(main, r).HoldsOnlyPart);
        }
        catch (ToolException)
        {
            return false;
        }
    }

    /// <summary>The newest, and of copies just as new, one that isn't packed with NCZ, as that takes longer to read.</summary>
    private static TitleItem NewestAndNoteOthers(IEnumerable<TitleItem> items, string kind, List<string> notes)
    {
        var ordered = items.OrderByDescending(i => i.Meta.Version)
            .ThenBy(i => Path.GetExtension(i.Archive.FilePath).ToLowerInvariant() is ".nsz" or ".xcz" ? 1 : 0).ToList();
        foreach (var other in ordered.Skip(1))
        {
            string where = Path.GetFileName(other.Archive.FilePath);
            notes.Add(other.Meta.Version == ordered[0].Meta.Version
                ? $"Another copy of this {kind} is in '{where}'"
                : $"An older {kind}, v{other.Meta.Version}, is in '{where}'");
        }
        return ordered[0];
    }

    private (TitleJob? Job, InputIssue? Problem) MakeJob(TitleItem main, TitleItem? update)
    {
        try
        {
            var contents = new List<ContentPair>();
            foreach (var record in main.Meta.Records.Where(IsCopied))
                contents.Add(new ContentPair(record.Type, record.IdOffset, OpenContent(main, record), null));

            if (update is not null)
            {
                foreach (var record in update.Meta.Records.Where(IsCopied))
                {
                    var patch = OpenContent(update, record);
                    int index = contents.FindIndex(c => c.Type == record.Type && c.IdOffset == record.IdOffset);
                    if (index >= 0)
                        contents[index] = contents[index] with { Patch = patch };
                    else
                        contents.Add(new ContentPair(record.Type, record.IdOffset, null, patch));
                }
            }

            // Whatever an update doesn't take over has to be all there.
            foreach (var content in contents)
            {
                for (int i = 0; i < 4; i++)
                {
                    if (content.SectionAt(i) is { } source && source.Section.HasSparse)
                        throw new ToolException("This only holds part of the game, and the rest of it is in its update. It takes both to do anything with it");
                }
            }

            var (name, icon, _) = ReadControl(contents);
            return (new TitleJob { Main = main, Update = update, Contents = contents, InputBytes = InputBytesOf(main, update), TitleName = name, Icon = icon }, null);
        }
        catch (Exception e) when (e is ToolException or IOException or UnauthorizedAccessException or CryptographicException)
        {
            return (null, new InputIssue(main.Archive.FilePath, $"'{Path.GetFileName(main.Archive.FilePath)}': {e.Message}"));
        }
    }

    /// <summary>The size of the files a title came from, or if a file holds other titles too, just this title's share of it.</summary>
    private long InputBytesOf(TitleItem main, TitleItem? update)
    {
        long total = 0;
        var items = update is null ? [main] : new[] { main, update };
        foreach (var archive in items.Select(i => i.Archive).Distinct())
        {
            if (!_items.Any(i => i.Archive == archive && i != main && i != update))
            {
                total += archive.Length;
                continue;
            }
            var mine = items.Where(i => i.Archive == archive).SelectMany(i => i.Meta.Records).Select(r => r.Id);
            total += archive.Entries.Where(e => mine.Contains(Path.GetFileNameWithoutExtension(e.Name), StringComparer.OrdinalIgnoreCase)).Sum(e => e.Size);
            total += items.Where(i => i.Archive == archive).Sum(i => archive.Find(i.MetaName)?.Size ?? 0);
        }
        return total;
    }

    private static bool IsCopied(ContentMetaRecord record) =>
        record.Type is not (Cnmt.ContentTypeMeta or Cnmt.ContentTypeDeltaFragment);

    private NcaFile OpenContent(TitleItem item, ContentMetaRecord record)
    {
        string name = record.Id + ".nca";
        if (item.Archive.Find(name) is { } entry)
            return new NcaFile(item.Archive.Open(entry), name, _keyset, _tickets);

        string compressed = record.Id + ".ncz";
        if (item.Archive.Find(compressed) is not { } packed)
            throw new ToolException($"'{Path.GetFileName(item.Archive.FilePath)}' is missing {name}, which its content meta lists");
        var source = new NczSource(item.Archive.Open(packed), compressed);
        if (source.Length != record.Size)
            throw new ToolException($"{compressed} would decompress to {source.Length} bytes, but its content meta says {record.Size}. The file is damaged");
        return new NcaFile(source, name, _keyset, _tickets);
    }

    /// <summary>What a title's called, its icon and the version people know it by, from its control NCA.</summary>
    private static (string? name, byte[]? icon, string? displayVersion) ReadControl(List<ContentPair> contents)
    {
        string? name = null, displayVersion = null;
        byte[]? icon = null;
        try
        {
            var control = contents.FirstOrDefault(c => c.Type == Cnmt.ContentTypeControl);
            if (control is null)
                return (null, null, null);
            var nca = control.Primary;
            var section = nca.Sections.FirstOrDefault(s => s?.FsType == NcaFsSection.FsRomFs);
            if (section is null)
                return (null, null, null);

            // It only says what a title's called and what it looks like, which isn't worth reading all of the rest to check.
            var image = nca.OpenRomFsImage(section, control.Patch is not null ? control.Base : null, verify: false);
            var files = RomFsArchive.Open(image, nca.Name).Files;
            if (files.FirstOrDefault(f => f.Path == "control.nacp") is { } nacp)
            {
                var bytes = new byte[Math.Min(nacp.Size, Nacp.Size)];
                image.Read(nacp.Offset, bytes, 0, bytes.Length);
                name = Nacp.Titles(bytes).Select(t => t.Name).FirstOrDefault(n => n.Length > 0);
                displayVersion = Nacp.DisplayVersion(bytes);
            }
            const long LargestIcon = 1 << 20;
            var picture = files.FirstOrDefault(f => f.Path == "icon_AmericanEnglish.dat") ?? files.FirstOrDefault(f => f.Path.StartsWith("icon_", StringComparison.Ordinal));
            if (picture is { Size: > 0 and <= LargestIcon })
            {
                icon = new byte[picture.Size];
                image.Read(picture.Offset, icon, 0, icon.Length);
            }
        }
        catch (ToolException)
        {
            // A name and an icon are only niceties. Any real damage gets reported when the title itself is processed.
        }
        return (name, icon, displayVersion);
    }
}

/// <summary>Convert and extract several inputs. One failed title doesn't stop the rest.</summary>
internal static class Batch
{
    public static int Run(Options options, Keyset keyset, BatchMode mode)
    {
        if (options.TitleId != 0 || options.TitleName is not null || options.TitlePublisher is not null || options.NoRomfs || options.NoLogo)
            throw new ToolException("--titleid, --titlename, --titlepublisher, --noromfs and --nologo only apply when building from folders");
        if (options.Inputs.Count == 0)
            throw new ToolException("No game files or folders given");

        using var set = TitleSet.Load(options.Inputs, keyset);
        set.Filter(options);
        PrintPlan(set);
        if (set.Jobs.Count == 0)
        {
            Ui.Info("Nothing to do.");
            return 1;
        }
        if (mode == BatchMode.Analyze)
            return Analyzer.Report(set, options);
        if (options.OutputPath is not null && set.Jobs.Count > 1)
            throw new ToolException("-o can only name one output, but these inputs hold several titles. Use --nspdir instead");

        while (mode == BatchMode.Ask)
        {
            var chosen = AskMode(options.Compress);
            if (chosen is null)
                return 0;
            if (chosen == BatchMode.Analyze)
                Analyzer.Report(set, options);
            else
                mode = chosen.Value;
        }

        var converter = mode == BatchMode.Convert ? new TitleConverter(options, keyset) : null;
        var extractor = mode == BatchMode.Extract ? new TitleExtractor(options) : null;
        int failures = 0;
        int leftOut = 0;
        var clock = Stopwatch.StartNew();
        for (int i = 0; i < set.Jobs.Count; i++)
        {
            var job = set.Jobs[i];
            Ui.Info("");
            Ui.Heading($"[{i + 1}/{set.Jobs.Count}] {job.Describe()}");
            try
            {
                if (converter is not null && job.IsOwnOutput && options.Compress)
                {
                    leftOut++;
                    Ui.Info("Left out: it's already compressed");
                    continue;
                }
                if (converter is not null)
                {
                    if (SavingRule.Applies(options) && Analyzer.Estimate(job, options) is var estimate && !SavingRule.WorthCompressing(estimate, options))
                    {
                        leftOut++;
                        Ui.Warn($"Left out: {SavingRule.Reason(estimate, options)}");
                        continue;
                    }
                    converter.Run(job, set);
                }
                else
                {
                    extractor!.Run(job, set);
                }
            }
            catch (Exception e) when (e is ToolException or IOException or UnauthorizedAccessException or CryptographicException or AggregateException)
            {
                failures++;
                Ui.Error($"FAILED: {e.Message}");
            }
        }

        if (converter is not null && options.Compress && set.Jobs.Any(job => job.IsBaseGame && job.Update is null))
        {
            Ui.Info("");
            Ui.Info(TitleJob.UpdatesWontWork);
        }

        Ui.Info("");
        string summary = Summary(clock.Elapsed, set.Jobs.Count, failures, leftOut);
        if (failures == 0)
            Ui.Success(summary);
        else
            Ui.Error(summary);
        foreach (var problem in set.Problems)
            Ui.Warn($"Not processed: {problem.Message}");
        return failures > 0 || set.Problems.Count > 0 ? 1 : 0;
    }

    /// <summary>What a batch came to, in the words every version of the program uses.</summary>
    public static string Summary(TimeSpan elapsed, int titles, int failures, int leftOut)
    {
        int attempted = titles - leftOut;
        string took = $"Finished in {ProgressReporter.FormatElapsed(elapsed)}: ";
        if (attempted == 0)
            return $"{took}all {leftOut} left out as not worth it.";
        return $"{took}{attempted - failures} of {attempted} succeeded{(leftOut > 0 ? $", {leftOut} left out as not worth it" : "")}.";
    }

    private static void PrintPlan(TitleSet set)
    {
        Ui.Info($"Found {set.Jobs.Count} title(s):");
        foreach (var job in set.Jobs)
        {
            Ui.Info($"  {job.Describe()}{(job.IsOwnOutput ? ", already compressed" : "")}");
            foreach (string note in job.Notes)
                Ui.Detail($"    {note}");
        }
        foreach (string note in set.Notes)
            Ui.Detail($"  Note: {note}");
        foreach (var problem in set.Problems)
            Ui.Warn($"  {problem.Message}");
    }

    /// <summary>Null means quit.</summary>
    private static BatchMode? AskMode(bool compressing)
    {
        if (Console.IsInputRedirected)
            return BatchMode.Convert;

        Ui.Info("");
        while (true)
        {
            Console.Write(compressing ? "[C]ompress to NSP, [A]nalyze the size, [E]xtract the files, or [Q]uit? (default C): " : "[C] Repack to NSP, [A]nalyze the size, [E]xtract the files, or [Q]uit? (default C): ");
            string answer = (Console.ReadLine() ?? "").Trim();
            if (answer.Length == 0 || answer.Equals("c", StringComparison.OrdinalIgnoreCase))
                return BatchMode.Convert;
            if (answer.Equals("a", StringComparison.OrdinalIgnoreCase))
                return BatchMode.Analyze;
            if (answer.Equals("e", StringComparison.OrdinalIgnoreCase))
                return BatchMode.Extract;
            if (answer.Equals("q", StringComparison.OrdinalIgnoreCase))
                return null;
        }
    }
}

/// <summary>
/// Rebuilds a title as a new Application or DLC NSP with no ticket needed. Program and Data RomFS sections are stored
/// compressed, an update is applied onto its base, and everything else is decrypted and re-encrypted byte for byte.
/// </summary>
internal sealed class TitleConverter
{
    private readonly Options _options;
    private readonly NcaWriter _writer;
    private readonly RSA? _signer;
    private readonly byte[]? _modulus;
    private readonly Keyset _keyset;

    public TitleConverter(Options options, Keyset keyset)
    {
        _options = options;
        _keyset = keyset;
        int generationIndex = options.KeyGeneration - 1;
        var keyAreaKey = keyset.TryKeyAreaKeyApplication(generationIndex)
            ?? throw new ToolException($"key_area_key_application_{generationIndex:x2} (for keygeneration {options.KeyGeneration}) is not present in the keyset file");
        _writer = new NcaWriter(keyset.HeaderKey, keyAreaKey, options.KeyAreaKey, options.KeyGeneration, options.SdkVersion);
        if (!options.NoSignNcaSig2)
        {
            _signer = RSA.Create(2048);
            _modulus = _signer.ExportParameters(false).Modulus;
        }
    }

    /// <summary>What happens to one section. The estimate follows this too, so it can't drift from the real thing.</summary>
    public static SectionPlan Plan(ContentPair content, SectionSource source, Options options)
    {
        var (owner, section, _) = source;
        bool holdsGameData = owner.ContentType is NcaContentType.Program or NcaContentType.Data or NcaContentType.PublicData;
        bool isPatched = section.HasIndirect || section.Encryption == NcaFsSection.EncryptCtrEx;

        if (section.FsType == NcaFsSection.FsRomFs)
        {
            if (holdsGameData && options.Compress)
                return SectionPlan.CompressRomFs;
            return isPatched || (holdsGameData && section.HasCompression) ? SectionPlan.RebuildRomFs : SectionPlan.PassThrough;
        }
        return (IsExefs(content, section) && !options.NoSignNcaSig2) || isPatched ? SectionPlan.RebuildPfs0 : SectionPlan.PassThrough;
    }

    private static bool IsExefs(ContentPair content, NcaFsSection section) =>
        content.Type == Cnmt.ContentTypeProgram && section.Index == 0;

    /// <returns>The finished file and its size.</returns>
    public (string path, long bytes) Run(TitleJob job, TitleSet set)
    {
        uint version = _options.TitleVersion ?? job.Update?.Meta.Version ?? job.Main.Meta.Version;
        string path = OutputPath(job, set, version);
        string directory = Path.GetDirectoryName(Path.GetFullPath(path))!;
        Directory.CreateDirectory(directory);
        RoomCheck.ForTitle(job, _options, directory);
        string tempDir = _options.TempDir ?? directory;
        Directory.CreateDirectory(tempDir);
        NczSource.SpoolFolder = tempDir;

        bool compressed = false;
        var records = new List<ContentRecord>();
        try
        {
            using var nsp = new NspWriter(path, job.Contents.Count);
            foreach (var content in job.Contents)
                records.Add(new ContentRecord(WriteContent(nsp, content, ref compressed), content.Type, content.IdOffset));

            var meta = job.Main.Meta;
            var cnmt = meta.Rebuild(version, RequiredSystemVersion(job, compressed), records);
            var pfs0 = Pfs0Builder.Build([(Cnmt.FileName(meta.TitleId, meta.Type), new BytesSource(cnmt))]);
            var sections = new NcaSection?[] { NcaSections.Pfs0(pfs0, NcaSections.MetaHashBlockSize, !_options.Plaintext) };
            nsp.WriteNca(_writer, "Meta", NcaContentType.Meta, meta.TitleId, sections, null, ".cnmt.nca", 0, Sdk(job.Main.MetaNca));

            nsp.Finish();
            if (_options.KeepNcaDir)
                nsp.ExportNcas(_options.NcaDir);
        }
        finally
        {
            job.ReleaseMemory();
        }

        long output = new FileInfo(path).Length;
        Ui.Info($"Created: {path}");
        Ui.Success($"Size: {ProgressReporter.Format(job.InputBytes)} in, {ProgressReporter.Format(output)} out ({output * 100.0 / job.InputBytes:0.0}%)");

        if (_options.VerifyAfterBuild && Verifier.Check(path, _keyset, null, null) != 0)
            throw new ToolException($"'{path}' failed verification");
        return (path, output);
    }

    private string OutputPath(TitleJob job, TitleSet set, uint version)
    {
        if (_options.OutputPath is { } exact)
        {
            if (set.IsInputPath(exact))
                throw new ToolException("-o points at one of the input files, which are never overwritten");
            return exact;
        }

        string directory = _options.NspDirSet ? _options.NspDir : Path.GetDirectoryName(Path.GetFullPath(job.Main.Archive.FilePath))!;
        string stem = job.Stem(version, set.SharesFile(job));
        string suffix = !_options.Compress ? "" : stem.EndsWith(']') ? "[LZ4]" : " [LZ4]";
        string path = Path.Combine(directory, stem + suffix + ".nsp");
        return set.IsInputPath(path) ? Path.Combine(directory, stem + suffix + " (converted).nsp") : path;
    }

    private uint? RequiredSystemVersion(TitleJob job, bool compressed)
    {
        if (_options.RequiredSystemVersion is { } chosen)
            return chosen;
        uint required = Math.Max(job.Main.Meta.RequiredSystemVersion, job.Update?.Meta.RequiredSystemVersion ?? 0);
        return compressed ? Math.Max(required, Options.CompressionMinSystemVersion) : required;
    }

    private uint Sdk(NcaFile source) => _options.SdkVersionSet ? _options.SdkVersion : source.SdkVersion;

    private NcaInfo WriteContent(NspWriter nsp, ContentPair content, ref bool compressed)
    {
        var primary = content.Primary;
        var order = content.SectionsInFileOrder().ToList();
        bool signed = false;

        if (!order.Any(i => Plan(content, content.SectionAt(i)!.Value, _options) == SectionPlan.CompressRomFs))
        {
            var sections = new NcaSection?[primary.Sections.Length];
            foreach (int i in order)
                sections[i] = BuildSection(content, content.SectionAt(i)!.Value, ref signed);
            return nsp.WriteNca(_writer, Label(content), primary.ContentType, primary.ProgramId, sections, signed ? _signer : null,
                ".nca", primary.ContentIndex, Sdk(primary));
        }

        compressed = true;
        var builder = nsp.BeginNca(_writer);
        foreach (int i in order)
        {
            var source = content.SectionAt(i)!.Value;
            if (Plan(content, source, _options) == SectionPlan.CompressRomFs)
                Compress(builder, i, source);
            else
                builder.Add(i, BuildSection(content, source, ref signed));
        }
        return nsp.EndNca(builder, primary.ContentType, primary.ProgramId, signed ? _signer : null, primary.ContentIndex, Sdk(primary));
    }

    private NcaSection BuildSection(ContentPair content, SectionSource source, ref bool signed)
    {
        var (owner, section, original) = source;
        bool encrypted = !_options.Plaintext;
        switch (Plan(content, source, _options))
        {
            case SectionPlan.RebuildRomFs:
                var image = owner.OpenRomFsImage(section, original);
                var progress = new ProgressReporter("Checking RomFS", image.Length);
                var plain = NcaSections.RomFs(image, encrypted, progress);
                progress.Done();
                return plain;

            case SectionPlan.RebuildPfs0:
                bool isExefs = IsExefs(content, section);
                var archive = owner.OpenPfs0(section, original);
                signed |= isExefs && archive.Files.Any(f => f.Name == "main.npdm") && _modulus is not null;
                var files = new List<(string name, DataSource data)>();
                foreach (var file in archive.Files)
                {
                    files.Add(file.Name == "main.npdm" && isExefs && _modulus is not null
                        ? (file.Name, new BytesSource(Npdm.Patch(archive.ReadAll(file), $"{owner.Name} main.npdm", 0, _modulus, out _)))
                        : (file.Name, archive.Open(file)));
                }
                return NcaSections.Pfs0(Pfs0Builder.Build(files), archive.HashBlockSize, encrypted);

            default:
                return PassThrough(owner, section, encrypted);
        }
    }

    private void Compress(NcaBuilder builder, int index, SectionSource source)
    {
        var image = source.Owner.OpenRomFsImage(source.Section, source.Original);
        var progress = new ProgressReporter("Compressing RomFS", image.Length, showOutputSize: true);
        var data = builder.AddCompressed(index, image, _options.BlockSize, _options.Level, _options.Threads, !_options.Plaintext, progress);
        progress.Done();
        Ui.Detail($"  RomFS {ProgressReporter.Format(data.VirtualSize)} stored as {ProgressReporter.Format(data.DataSize)} ({data.DataSize * 100.0 / data.VirtualSize:0.0}%)");
    }

    /// <summary>The section's decrypted bytes are kept exactly as they are, so its hash tree stays valid.</summary>
    private static NcaSection PassThrough(NcaFile owner, NcaFsSection section, bool encrypted)
    {
        CheckHashes(owner, section);

        var header = (byte[])section.Header.Clone();
        bool keepEncrypted = encrypted && section.Encryption != NcaFsSection.EncryptNone;
        if (!keepEncrypted)
            header[4] = NcaFsSection.EncryptNone;
        return new NcaSection { FsHeader = header, Data = owner.OpenPhysical(section), Encrypted = keepEncrypted, UpperIv = section.UpperIv };
    }

    private static void CheckHashes(NcaFile owner, NcaFsSection section)
    {
        if (section.FsType == NcaFsSection.FsPartition)
        {
            owner.OpenPfs0(section, null);
            return;
        }

        var image = owner.OpenRomFsImage(section, null);
        var progress = new ProgressReporter("Checking section", image.Length);
        var buffer = new byte[1 << 20];
        for (long done = 0; done < image.Length;)
        {
            int n = (int)Math.Min(buffer.Length, image.Length - done);
            image.Read(done, buffer, 0, n);
            done += n;
            progress.Report(done, done);
        }
        progress.Done();
    }

    private static string Label(ContentPair content) => content.Type switch
    {
        Cnmt.ContentTypeProgram => content.IdOffset == 0 ? "Program" : $"Program {content.IdOffset}",
        Cnmt.ContentTypeData => content.IdOffset == 0 ? "Data" : $"Data {content.IdOffset}",
        Cnmt.ContentTypeControl => "Control",
        Cnmt.ContentTypeHtmlDocument => "HtmlDoc",
        Cnmt.ContentTypeLegalInformation => "LegalInfo",
        _ => $"Type {content.Type}",
    };
}

/// <summary>
/// Writes a title out as the same folders the build mode takes: exefs, romfs, logo, control, htmldoc and legalinfo.
/// With an update, the files are the updated game's.
/// </summary>
internal sealed class TitleExtractor(Options options)
{
    private const int CopyBufferSize = 1 << 22;

    /// <returns>The folder the files went to and how much was written.</returns>
    public (string path, long bytes) Run(TitleJob job, TitleSet set)
    {
        string parent = options.OutDir ?? Path.GetDirectoryName(Path.GetFullPath(job.Main.Archive.FilePath))!;
        uint version = job.Update?.Meta.Version ?? job.Main.Meta.Version;
        string root = Path.GetFullPath(Path.Combine(parent, job.Stem(version, set.SharesFile(job))));
        Directory.CreateDirectory(root);
        RoomCheck.ForExtract(job, root);
        NczSource.SpoolFolder = parent;

        long files = 0, bytes = 0;
        var buffer = new byte[CopyBufferSize];
        try
        {
            foreach (var content in job.Contents)
            {
                foreach (int i in content.SectionsInFileOrder())
                {
                    var (owner, section, original) = content.SectionAt(i)!.Value;
                    string folder = Path.Combine(root, FolderFor(content, i));
                    var (count, size) = section.FsType == NcaFsSection.FsPartition
                        ? ExtractPfs0(owner, section, original, folder, buffer)
                        : ExtractRomFs(owner, section, original, folder, buffer);
                    files += count;
                    bytes += size;
                }
            }
        }
        finally
        {
            job.ReleaseMemory();
        }
        Ui.Success($"Extracted {files} files ({ProgressReporter.Format(bytes)}) to: {root}");
        return (root, bytes);
    }

    private static string FolderFor(ContentPair content, int section)
    {
        string name = content.Type switch
        {
            Cnmt.ContentTypeProgram => section switch { 0 => "exefs", 1 => "romfs", 2 => "logo", _ => $"section{section}" },
            Cnmt.ContentTypeData => "data",
            Cnmt.ContentTypeControl => "control",
            Cnmt.ContentTypeHtmlDocument => "htmldoc",
            Cnmt.ContentTypeLegalInformation => "legalinfo",
            _ => $"type{content.Type}",
        };
        if (content.Type != Cnmt.ContentTypeProgram && section != 0)
            name += $"_section{section}";
        if (content.IdOffset == 0)
            return name;
        return content.Type == Cnmt.ContentTypeProgram ? Path.Combine($"program{content.IdOffset}", name) : $"{name}{content.IdOffset}";
    }

    private static (long files, long bytes) ExtractPfs0(NcaFile owner, NcaFsSection section, NcaFile? original, string folder, byte[] buffer)
    {
        var archive = owner.OpenPfs0(section, original);
        Directory.CreateDirectory(folder);
        var seen = new HashSet<string>(LocalNames.PathComparer);
        long bytes = 0;
        foreach (var file in archive.Files)
        {
            Copy(archive.Data, file.Offset, file.Size, Target(folder, file.Name, seen), buffer, null, 0);
            bytes += file.Size;
        }
        return (archive.Files.Count, bytes);
    }

    private static (long files, long bytes) ExtractRomFs(NcaFile owner, NcaFsSection section, NcaFile? original, string folder, byte[] buffer)
    {
        var image = owner.OpenRomFsImage(section, original);
        var archive = RomFsArchive.Open(image, owner.Name);
        Directory.CreateDirectory(folder);
        foreach (string directory in archive.Directories)
            Directory.CreateDirectory(LocalNames.Combine(folder, directory));

        long total = archive.Files.Sum(f => f.Size);
        var progress = new ProgressReporter($"Extracting {Path.GetFileName(folder)}", total);
        var seen = new HashSet<string>(LocalNames.PathComparer);
        long done = 0;

        // In image order, so a hard drive reads steadily and each hash block is only checked once.
        foreach (var file in archive.Files.OrderBy(f => f.Offset))
        {
            Copy(image, file.Offset, file.Size, Target(folder, file.Path, seen), buffer, progress, done);
            done += file.Size;
        }
        progress.Done();
        return (archive.Files.Count, total);
    }

    /// <summary>Two names that differ only by case would silently overwrite each other on most Windows and Mac disks.</summary>
    private static string Target(string folder, string relative, HashSet<string> seen)
    {
        string path = LocalNames.Combine(folder, relative);
        if (!seen.Add(path))
            throw new ToolException($"'{relative}' would overwrite another file on this file system, whose names ignore case or can't hold every character. Extract it on a case-sensitive disk");
        return path;
    }

    private static void Copy(DataSource source, long offset, long size, string path, byte[] buffer, ProgressReporter? progress, long doneBefore)
    {
        using var output = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16, FileOptions.SequentialScan);
        for (long done = 0; done < size;)
        {
            int n = (int)Math.Min(buffer.Length, size - done);
            source.Read(offset + done, buffer, 0, n);
            output.Write(buffer, 0, n);
            done += n;
            progress?.Report(doneBefore + done, doneBefore + done);
        }
    }
}
