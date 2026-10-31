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

/// <summary>Where one section of a title comes from: an update's section may still read from its base game.</summary>
internal readonly record struct SectionSource(NcaFile Owner, NcaFsSection Section, NcaFile? Original);

internal sealed class TitleItem
{
    public required GameArchive Archive { get; init; }
    public required ContentMeta Meta { get; init; }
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
    public required TitleItem Main { get; init; }
    public TitleItem? Update { get; init; }
    public required List<ContentPair> Contents { get; init; }
    public required long InputBytes { get; init; }
    public string? TitleName { get; init; }

    public bool IsBaseGame => Main.Meta.Type == Cnmt.MetaApplication;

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

    public static TitleSet Load(IEnumerable<string> inputs, Keyset keyset)
    {
        var set = new TitleSet(keyset);
        foreach (string path in Expand(inputs, set.Notes, set.Problems))
            set.AddFile(path);
        set.Group();
        return set;
    }

    public void Dispose()
    {
        foreach (var archive in _archives)
            archive.Dispose();
    }

    /// <summary>Turns files and folders into a list of files, searching folders and subfolders for game files.</summary>
    public static List<string> Expand(IEnumerable<string> inputs, List<string> notes, List<InputIssue> problems)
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
                var everywhere = new EnumerationOptions { RecurseSubdirectories = true, IgnoreInaccessible = true, MatchCasing = MatchCasing.CaseInsensitive, AttributesToSkip = 0 };
                var found = Directory.EnumerateFiles(input, "*", everywhere).Where(GameArchive.IsGameFile).OrderBy(p => p, StringComparer.OrdinalIgnoreCase).ToList();
                // Output from an earlier run sits beside its source, and would otherwise count as a second copy of the title.
                int skipped = found.RemoveAll(p => Path.GetFileName(p).Contains(OwnOutputMarker, StringComparison.OrdinalIgnoreCase));
                if (skipped > 0)
                    notes.Add($"Skipped {skipped} file(s) in '{input}' that this tool already compressed");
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

    private void AddFile(string path)
    {
        try
        {
            var nsp = new GameArchive(path);
            _archives.Add(nsp);
            _tickets.AddFrom(nsp);

            var metas = nsp.Entries.Where(e => e.Name.EndsWith(".cnmt.nca", StringComparison.OrdinalIgnoreCase)).ToList();
            if (metas.Count == 0)
                Problems.Add(new InputIssue(path, $"'{Path.GetFileName(path)}' has no content meta, so it isn't an installable title"));
            foreach (var entry in metas)
            {
                var nca = new NcaFile(nsp.Open(entry), entry.Name, _keyset, _tickets);
                var section = nca.Sections.FirstOrDefault(s => s?.FsType == NcaFsSection.FsPartition)
                    ?? throw new ToolException($"{entry.Name} has no PFS0 section");
                var pfs = nca.OpenPfs0(section, null);
                var cnmt = pfs.Files.FirstOrDefault(f => f.Name.EndsWith(".cnmt", StringComparison.OrdinalIgnoreCase))
                    ?? throw new ToolException($"{entry.Name} holds no .cnmt file");
                _items.Add(new TitleItem { Archive = nsp, MetaNca = nca, Meta = ContentMeta.Parse(pfs.ReadAll(cnmt), entry.Name) });
            }
        }
        catch (Exception e) when (e is ToolException or IOException or UnauthorizedAccessException or CryptographicException)
        {
            Problems.Add(new InputIssue(path, $"'{Path.GetFileName(path)}': {e.Message}"));
        }
    }

    private void Group()
    {
        var updates = _items.Where(i => i.Meta.Type == Cnmt.MetaPatch).ToList();
        var used = new HashSet<TitleItem>();

        foreach (var group in _items.Where(i => i.Meta.Type == Cnmt.MetaApplication).GroupBy(i => i.Meta.TitleId))
        {
            var main = NewestAndNoteOthers(group, "base game");
            var candidates = updates.Where(u => u.Meta.LinkedId == main.Meta.TitleId).ToList();
            used.UnionWith(candidates);
            TitleItem? update = null;
            if (candidates.Count > 0)
                update = NewestAndNoteOthers(candidates, "update");
            if (update is not null && update.Meta.Version <= main.Meta.Version)
            {
                Notes.Add($"Ignored update v{update.Meta.Version} for {main.Meta.TitleId:X16}: the base file is already v{main.Meta.Version}");
                update = null;
            }
            AddJob(main, update);
        }

        foreach (var group in _items.Where(i => i.Meta.Type == Cnmt.MetaAddOnContent).GroupBy(i => i.Meta.TitleId))
            AddJob(NewestAndNoteOthers(group, "DLC"), null);

        foreach (var update in updates.Where(u => !used.Contains(u)))
        {
            Problems.Add(new InputIssue(update.Archive.FilePath, $"'{Path.GetFileName(update.Archive.FilePath)}' is an update (v{update.Meta.Version}) without its base game {update.Meta.LinkedId:X16}. " +
                         "Updates can't be rebuilt alone: add the base game to the same run"));
        }

        foreach (var other in _items.Where(i => i.Meta.Type is not (Cnmt.MetaApplication or Cnmt.MetaPatch or Cnmt.MetaAddOnContent)))
            Problems.Add(new InputIssue(other.Archive.FilePath, $"'{Path.GetFileName(other.Archive.FilePath)}' holds content meta type 0x{other.Meta.Type:x2}, which isn't supported"));
    }

    private TitleItem NewestAndNoteOthers(IEnumerable<TitleItem> items, string kind)
    {
        var ordered = items.OrderByDescending(i => i.Meta.Version).ToList();
        foreach (var older in ordered.Skip(1))
            Notes.Add($"Using {kind} v{ordered[0].Meta.Version} of {ordered[0].Meta.TitleId:X16}, ignoring v{older.Meta.Version} in '{Path.GetFileName(older.Archive.FilePath)}'");
        return ordered[0];
    }

    private void AddJob(TitleItem main, TitleItem? update)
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

            Jobs.Add(new TitleJob { Main = main, Update = update, Contents = contents, InputBytes = InputBytesOf(main, update), TitleName = ReadTitleName(contents) });
        }
        catch (Exception e) when (e is ToolException or IOException or UnauthorizedAccessException or CryptographicException)
        {
            Problems.Add(new InputIssue(main.Archive.FilePath, $"'{Path.GetFileName(main.Archive.FilePath)}': {e.Message}"));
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
            total += items.Where(i => i.Archive == archive).Sum(i => archive.Find(i.MetaNca.Name)?.Size ?? 0);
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

    private static string? ReadTitleName(List<ContentPair> contents)
    {
        const int TitleCount = 16;
        const int TitleEntrySize = 0x300;
        const int NameSize = 0x200;

        try
        {
            var control = contents.FirstOrDefault(c => c.Type == Cnmt.ContentTypeControl);
            if (control is null)
                return null;
            var nca = control.Primary;
            var section = nca.Sections.FirstOrDefault(s => s?.FsType == NcaFsSection.FsRomFs);
            if (section is null)
                return null;

            var image = nca.OpenRomFsImage(section, control.Patch is not null ? control.Base : null);
            var nacp = RomFsArchive.Open(image, nca.Name).Files.FirstOrDefault(f => f.Path == "control.nacp");
            if (nacp is null || nacp.Size < TitleCount * TitleEntrySize)
                return null;

            var titles = new byte[TitleCount * TitleEntrySize];
            image.Read(nacp.Offset, titles, 0, titles.Length);
            for (int i = 0; i < TitleCount; i++)
            {
                var name = titles.AsSpan(i * TitleEntrySize, NameSize);
                int end = name.IndexOf((byte)0);
                if (end > 0)
                    return Encoding.UTF8.GetString(name[..end]);
            }
        }
        catch (ToolException)
        {
            // A name is only a nicety. Any real damage gets reported when the title itself is processed.
        }
        return null;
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
            var chosen = AskMode();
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
        var clock = Stopwatch.StartNew();
        for (int i = 0; i < set.Jobs.Count; i++)
        {
            var job = set.Jobs[i];
            Ui.Info("");
            Ui.Heading($"[{i + 1}/{set.Jobs.Count}] {job.Describe()}");
            try
            {
                if (converter is not null)
                    converter.Run(job, set);
                else
                    extractor!.Run(job, set);
            }
            catch (Exception e) when (e is ToolException or IOException or UnauthorizedAccessException or CryptographicException or AggregateException)
            {
                failures++;
                Ui.Error($"FAILED: {e.Message}");
            }
        }

        Ui.Info("");
        string summary = $"Finished in {ProgressReporter.FormatElapsed(clock.Elapsed)}: {set.Jobs.Count - failures} of {set.Jobs.Count} succeeded.";
        if (failures == 0)
            Ui.Success(summary);
        else
            Ui.Error(summary);
        foreach (var problem in set.Problems)
            Ui.Warn($"Not processed: {problem.Message}");
        return failures > 0 || set.Problems.Count > 0 ? 1 : 0;
    }

    private static void PrintPlan(TitleSet set)
    {
        Ui.Info($"Found {set.Jobs.Count} title(s):");
        foreach (var job in set.Jobs)
            Ui.Info($"  {job.Describe()}");
        foreach (string note in set.Notes)
            Ui.Detail($"  Note: {note}");
        foreach (var problem in set.Problems)
            Ui.Warn($"  {problem.Message}");
    }

    /// <summary>Null means quit.</summary>
    private static BatchMode? AskMode()
    {
        if (Console.IsInputRedirected)
            return BatchMode.Convert;

        Ui.Info("");
        while (true)
        {
            Console.Write("[C]ompress to NSP, [A]nalyze the size, [E]xtract the files, or [Q]uit? (default C): ");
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
        string tempDir = _options.TempDir ?? directory;
        Directory.CreateDirectory(tempDir);
        NczSource.SpoolFolder = tempDir;

        bool compressed = false;
        var records = new List<ContentRecord>();
        try
        {
            using var nsp = new NspWriter(path, job.Contents.Count);
            foreach (var content in job.Contents)
                records.Add(new ContentRecord(WriteContent(nsp, content, tempDir, ref compressed), content.Type, content.IdOffset));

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

    private NcaInfo WriteContent(NspWriter nsp, ContentPair content, string tempDir, ref bool compressed)
    {
        var primary = content.Primary;
        var sections = new NcaSection?[primary.Sections.Length];
        var temporary = new List<FileStream>();
        bool signed = false;
        try
        {
            foreach (int i in content.SectionsInFileOrder())
                sections[i] = BuildSection(content, content.SectionAt(i)!.Value, tempDir, temporary, ref compressed, ref signed);

            return nsp.WriteNca(_writer, Label(content), primary.ContentType, primary.ProgramId, sections, signed ? _signer : null,
                ".nca", primary.ContentIndex, Sdk(primary));
        }
        finally
        {
            foreach (var stream in temporary)
                stream.Dispose();
        }
    }

    private NcaSection BuildSection(ContentPair content, SectionSource source, string tempDir, List<FileStream> temporary, ref bool compressed, ref bool signed)
    {
        var (owner, section, original) = source;
        bool encrypted = !_options.Plaintext;
        switch (Plan(content, source, _options))
        {
            case SectionPlan.CompressRomFs:
                compressed = true;
                return Compress(owner, section, original, tempDir, temporary, encrypted);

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

    private NcaSection Compress(NcaFile owner, NcaFsSection section, NcaFile? original, string tempDir, List<FileStream> temporary, bool encrypted)
    {
        var image = owner.OpenRomFsImage(section, original);

        // DeleteOnClose: the temporary data disappears even if the process is killed part way through.
        string tempPath = Path.Combine(tempDir, $".hacbrewpacklz_{Environment.ProcessId}_{owner.ProgramId:x16}_{temporary.Count}.tmp");
        var payload = new FileStream(tempPath, FileMode.Create, FileAccess.ReadWrite, FileShare.None, 1 << 20,
            FileOptions.DeleteOnClose | FileOptions.SequentialScan);
        temporary.Add(payload);

        var progress = new ProgressReporter("Compressing RomFS", image.Length, showOutputSize: true);
        var data = RomFsCompressor.Run(image, payload, _options.BlockSize, _options.Level, _options.Threads, progress);
        progress.Done();
        Ui.Detail($"  RomFS {ProgressReporter.Format(data.VirtualSize)} stored as {ProgressReporter.Format(data.DataSize)} ({data.DataSize * 100.0 / data.VirtualSize:0.0}%)");
        return NcaSections.CompressedRomFs(data, new HandleSource(payload.SafeFileHandle, data.DataSize), encrypted);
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
