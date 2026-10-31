using System.Diagnostics;
using System.Security.Cryptography;

namespace HacBrewPackLz;

internal sealed record SizeEstimate(long InputBytes, long OutputBytes, long MarginBytes, long RomFsBytes, long RomFsStoredBytes)
{
    public long SavedBytes => InputBytes - OutputBytes;
    public double SavedFraction => InputBytes > 0 ? (double)SavedBytes / InputBytes : 0;
    public double RomFsFraction => RomFsBytes > 0 ? (double)RomFsStoredBytes / RomFsBytes : 1;
}

/// <summary>
/// Predicts a conversion without doing it. Everything but the compressed data is worked out exactly from the headers;
/// for the compressed data, a spread of regions from across the RomFS is really compressed, with the same encoder, level
/// and block size the conversion would use. Hashes aren't checked, so only the sampled regions are read.
/// </summary>
internal static class Analyzer
{
    private const int RegionSize = 0x10000;
    private const int BatchRegions = 128;
    private const int MinRegions = 512;
    private const int MaxRegions = 8192;
    private const double TimeBudgetSeconds = 4;
    private const double GoodEnoughMargin = 0.005;
    private const double GoldenRatioConjugate = 0.6180339887498949;
    private const double Confidence95 = 1.96;

    private sealed class Tally
    {
        public long RomFs;
        public long Stored;
        public double Variance;

        public SizeEstimate ToEstimate(long input, long output) =>
            new(input, output, (long)Math.Ceiling(Math.Sqrt(Variance)), RomFs, Stored);
    }

    public static SizeEstimate Estimate(TitleJob job, Options options)
    {
        var tally = new Tally();
        long output = NspWriter.HeaderSize(job.Contents.Count);
        try
        {
            foreach (var content in job.Contents)
            {
                long nca = NcaWriter.HeaderRegionSize;
                foreach (int i in content.SectionsInFileOrder())
                    nca += NcaWriter.AlignToSector(SectionSize(content, content.SectionAt(i)!.Value, options, tally));
                output += nca;
            }
        }
        finally
        {
            job.ReleaseMemory();
        }

        var meta = job.Main.Meta;
        output += MetaNcaSize(Cnmt.FileName(meta.TitleId, meta.Type), meta.RebuiltSize(job.Contents.Count));
        return tally.ToEstimate(job.InputBytes, output);
    }

    /// <summary>The same for building from folders. Nothing here depends on the keys.</summary>
    public static SizeEstimate EstimateBuild(Options options)
    {
        var npdm = Npdm.Load(Path.Combine(options.ExefsDir, "main.npdm"), options.TitleId, null, out ulong titleId);
        var nacp = Nacp.Load(Path.Combine(options.ControlDir, "control.nacp"), options.TitleId, options.TitleName,
            options.TitlePublisher, !options.NoPatchNacpLogo);
        Builder.CheckDirectories(options);

        var tally = new Tally();
        var replacedNpdm = new Dictionary<string, byte[]> { ["main.npdm"] = npdm };
        long program = NcaWriter.HeaderRegionSize
            + NcaWriter.AlignToSector(NcaSections.Pfs0SectionSize(Builder.BuildPfs0(options.ExefsDir, replacedNpdm).Length, NcaSections.ExefsHashBlockSize));
        if (!options.NoLogo)
            program += NcaWriter.AlignToSector(NcaSections.Pfs0SectionSize(Builder.BuildPfs0(options.LogoDir, null).Length, NcaSections.LogoHashBlockSize));
        if (!options.NoRomfs)
        {
            var image = RomFsBuilder.Build(options.RomfsDir);
            program += NcaWriter.AlignToSector(options.Compress ? CompressedRomFsSize(image, options, tally) : PlainRomFsSize(image.Length, tally));
        }

        var folders = new List<string>();
        if (!options.NoRomfs)
            folders.Add(options.RomfsDir);
        folders.Add(options.ExefsDir);
        if (!options.NoLogo)
            folders.Add(options.LogoDir);
        folders.Add(options.ControlDir);

        long output = program + RomFsNcaSize(RomFsBuilder.Build(options.ControlDir, new Dictionary<string, byte[]> { ["control.nacp"] = nacp }).Length);
        int contents = 2;
        foreach (string? folder in new[] { options.HtmlDocDir, options.LegalInfoDir })
        {
            if (folder is null)
                continue;
            output += RomFsNcaSize(RomFsBuilder.Build(folder).Length);
            folders.Add(folder);
            contents++;
        }

        output += NspWriter.HeaderSize(contents) + MetaNcaSize(Cnmt.FileName(titleId), Cnmt.BuiltSize(contents));
        long input = folders.Sum(f => new DirectoryInfo(f).EnumerateFiles("*", SearchOption.AllDirectories).Sum(file => file.Length));
        return tally.ToEstimate(input, output);
    }

    /// <summary>Prints an estimate of every title and returns the exit code.</summary>
    public static int Report(TitleSet set, Options options)
    {
        long input = 0, output = 0;
        double variance = 0;
        int failures = 0;
        foreach (var job in set.Jobs)
        {
            Ui.Info("");
            Ui.Heading(job.Describe());
            try
            {
                var estimate = Estimate(job, options);
                Print(estimate, options);
                input += estimate.InputBytes;
                output += estimate.OutputBytes;
                variance += (double)estimate.MarginBytes * estimate.MarginBytes;
            }
            catch (Exception e) when (e is ToolException or IOException or UnauthorizedAccessException or CryptographicException)
            {
                failures++;
                Ui.Error($"FAILED: {e.Message}");
            }
        }

        if (set.Jobs.Count > 1 && failures < set.Jobs.Count)
        {
            Ui.Info("");
            Ui.Heading("All titles");
            Print(new SizeEstimate(input, output, (long)Math.Ceiling(Math.Sqrt(variance)), 0, 0), options);
        }
        PrintClosingNote();
        foreach (var problem in set.Problems)
            Ui.Warn($"Not processed: {problem.Message}");
        return failures > 0 || set.Problems.Count > 0 ? 1 : 0;
    }

    public static int ReportBuild(Options options)
    {
        Ui.Heading("Building from folders");
        Print(EstimateBuild(options), options);
        PrintClosingNote();
        return 0;
    }

    private static void PrintClosingNote()
    {
        Ui.Info("");
        Ui.Detail("This is an estimate from a sample of the game data. Nothing was written.");
    }

    private static void Print(SizeEstimate e, Options options)
    {
        string margin = e.MarginBytes > 0 ? $" (give or take {ProgressReporter.Format(e.MarginBytes)})" : "";
        string prefix = e.MarginBytes > 0 ? "about " : "";
        Ui.Info($"  Now:        {ProgressReporter.Format(e.InputBytes)}");
        Ui.Info($"  After:      {prefix}{ProgressReporter.Format(e.OutputBytes)}{margin}");
        Ui.Detail($"  In bytes:   {e.OutputBytes} +/- {e.MarginBytes}");
        Ui.Info(e.SavedBytes >= 0
            ? $"  Saved:      {ProgressReporter.Format(e.SavedBytes)} ({e.SavedFraction * 100:0}%)"
            : $"  Larger by:  {ProgressReporter.Format(-e.SavedBytes)} ({-e.SavedFraction * 100:0}%)");
        if (e.RomFsBytes > 0 && options.Compress)
            Ui.Info($"  Game data:  {ProgressReporter.Format(e.RomFsBytes)} compresses to {ProgressReporter.Format(e.RomFsStoredBytes)} ({e.RomFsFraction * 100:0}%)");
    }

    private static long SectionSize(ContentPair content, SectionSource source, Options options, Tally tally)
    {
        var (owner, section, original) = source;
        switch (TitleConverter.Plan(content, source, options))
        {
            case SectionPlan.CompressRomFs:
                bool inOrder = owner.ReadsInOrder || original?.ReadsInOrder == true;
                return CompressedRomFsSize(owner.OpenRomFsImage(section, original, verify: false), options, tally, inOrder);
            case SectionPlan.RebuildRomFs:
                return PlainRomFsSize(owner.OpenRomFsImage(section, original, verify: false).Length, tally);
            case SectionPlan.RebuildPfs0:
                var archive = owner.OpenPfs0(section, original, verify: false);
                var files = archive.Files.Select(f => (f.Name, (DataSource)new ZeroSource(f.Size)));
                return NcaSections.Pfs0SectionSize(Pfs0Builder.Build(files).Length, archive.HashBlockSize);
            default:
                return section.Size;
        }
    }

    private static long MetaNcaSize(string cnmtName, long cnmtSize)
    {
        var pfs0 = Pfs0Builder.Build([(cnmtName, new ZeroSource(cnmtSize))]);
        return NcaWriter.HeaderRegionSize + NcaWriter.AlignToSector(NcaSections.Pfs0SectionSize(pfs0.Length, NcaSections.MetaHashBlockSize));
    }

    private static long RomFsNcaSize(long image) =>
        NcaWriter.HeaderRegionSize + NcaWriter.AlignToSector(NcaSections.RomFsSectionSize(image));

    private static long PlainRomFsSize(long image, Tally tally)
    {
        tally.RomFs += image;
        tally.Stored += image;
        return NcaSections.RomFsSectionSize(image);
    }

    private static long CompressedRomFsSize(DataSource image, Options options, Tally tally, bool inOrder = false)
    {
        var sample = Sample(image, options, inOrder);
        tally.RomFs += image.Length;
        tally.Stored += sample.Stored;
        tally.Variance += sample.Margin * sample.Margin;

        // Raw blocks in a row share one table entry, so there can't be more raw entries than gaps between compressed blocks.
        int entries = (int)Math.Min(sample.Lz4Blocks + Math.Min(sample.RawBlocks, sample.Lz4Blocks + 1), int.MaxValue);
        return NcaSections.CompressedRomFsSectionSize(sample.Stored, Math.Max(entries, 1));
    }

    private readonly record struct SampleResult(long Stored, double Margin, long Lz4Blocks, long RawBlocks);

    private readonly record struct RegionResult(long Region, int Length, int Stored, int Lz4Blocks, int RawBlocks);

    /// <summary>
    /// Walks the image with a golden ratio stride, which stays evenly spread however soon it stops and reaches every
    /// region exactly once. A slow disk gets the minimum sample, and a fast one a far larger sample in about the same time.
    /// A solid NCZ can only be read from front to back, so that takes a single sweep, of however long the whole file takes.
    /// </summary>
    private static SampleResult Sample(DataSource image, Options options, bool inOrder)
    {
        long regions = (image.Length + RegionSize - 1) / RegionSize;
        if (regions == 0)
            return default;

        long stride = (long)(regions * GoldenRatioConjugate);
        while (GreatestCommonDivisor(stride, regions) != 1)
            stride++;

        var progress = new ProgressReporter("Sampling RomFS", MinRegions * (long)RegionSize, showSizes: false);
        var clock = Stopwatch.StartNew();
        var samples = new List<RegionResult>();
        int batch = inOrder ? MinRegions : BatchRegions;
        var input = new byte[Math.Min(batch, regions) * RegionSize];
        long position = image.Length.GetHashCode() & int.MaxValue;
        SampleResult result;

        // Done is whichever is further off: reaching the minimum sample, or the end of the time allowed.
        void Report(int regionsRead)
        {
            double done = Math.Min(Math.Min((double)regionsRead / MinRegions, clock.Elapsed.TotalSeconds / TimeBudgetSeconds), 1);
            progress.Report((long)(done * MinRegions * RegionSize), 0);
        }

        Report(0);
        if (inOrder)
            NczSource.BeginSinglePass();
        try
        {
            do
            {
                ReadAndCompress(image, options, regions, batch, ref position, stride, input, samples, Report);
                result = Summarize(samples, image.Length, regions);
            }
            while (!inOrder && samples.Count < Math.Min(regions, MaxRegions)
                && (samples.Count < MinRegions || (clock.Elapsed.TotalSeconds < TimeBudgetSeconds && result.Margin > result.Stored * GoodEnoughMargin)));
        }
        finally
        {
            NczSource.EndSinglePass();
        }
        image.Release();
        progress.Done();
        return result;
    }

    private static void ReadAndCompress(DataSource image, Options options, long regions, int batch, ref long position, long stride, byte[] input, List<RegionResult> samples, Action<int> report)
    {
        int count = (int)Math.Min(batch, regions - samples.Count);
        var chosen = new long[count];
        for (int i = 0; i < count; i++)
        {
            chosen[i] = position % regions;
            position = chosen[i] + stride;
        }

        // In order, so a hard drive sweeps across rather than jumping back and forth.
        Array.Sort(chosen);
        var lengths = new int[count];
        for (int i = 0; i < count; i++)
        {
            long offset = chosen[i] * RegionSize;
            int length = (int)Math.Min(RegionSize, image.Length - offset);

            // An update can jump back to earlier data in its base game. That region is left out rather than reading it all again.
            try
            {
                image.Read(offset, input, i * RegionSize, length);
                lengths[i] = length;
            }
            catch (NczRewindException)
            {
            }
            report(samples.Count + i + 1);
        }

        var results = new RegionResult[count];
        var parallel = new ParallelOptions { MaxDegreeOfParallelism = options.Threads, CancellationToken = Ui.Token };
        Parallel.For(0, count, parallel, i =>
        {
            int stored = 0, lz4 = 0, raw = 0;
            for (int done = 0; done < lengths[i]; done += options.BlockSize)
            {
                int length = Math.Min(options.BlockSize, lengths[i] - done);
                int size = RomFsCompressor.CompressedBlockSize(input, i * RegionSize + done, length, options.Level);
                stored += size > 0 ? size : length;
                if (size > 0)
                    lz4++;
                else
                    raw++;
            }
            results[i] = new RegionResult(chosen[i], lengths[i], stored, lz4, raw);
        });
        samples.AddRange(results.Where(r => r.Length > 0));
    }

    private static SampleResult Summarize(List<RegionResult> samples, long imageSize, long regions)
    {
        double sampled = samples.Sum(s => (double)s.Length);
        if (sampled == 0)
            throw new ToolException("Couldn't read any of the game data to take a sample of it");
        double ratio = samples.Sum(s => (double)s.Stored) / sampled;
        double scale = imageSize / sampled;

        // Neighbouring regions tend to hold similar data, so differences between neighbours give the honest spread for
        // an evenly spread sample. An image small enough to read completely has none.
        var ordered = samples.OrderBy(s => s.Region).ToList();
        double squares = 0;
        for (int i = 1; i < ordered.Count; i++)
        {
            double difference = ordered[i].Stored / (double)ordered[i].Length - ordered[i - 1].Stored / (double)ordered[i - 1].Length;
            squares += difference * difference;
        }
        int count = ordered.Count;
        double unsampled = 1 - (double)count / regions;
        double variance = count > 1 ? unsampled / count * squares / (2.0 * (count - 1)) : 0;

        return new SampleResult(
            (long)(ratio * imageSize),
            Confidence95 * Math.Sqrt(variance) * imageSize,
            (long)(samples.Sum(s => (long)s.Lz4Blocks) * scale),
            (long)(samples.Sum(s => (long)s.RawBlocks) * scale));
    }

    private static long GreatestCommonDivisor(long a, long b)
    {
        while (b != 0)
            (a, b) = (b, a % b);
        return a;
    }
}
