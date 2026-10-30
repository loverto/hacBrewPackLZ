using System.Security.Cryptography;

namespace HacBrewPackLz;

/// <summary>
/// Builds an NSP from folders. Only the compressed RomFS needs a temporary file, because its hash levels depend on the
/// compressed size and have to be written in front of it.
/// </summary>
internal sealed class Builder
{
    private readonly Options _options;
    private readonly NcaWriter _writer;

    private NspWriter _nsp = null!;

    public Builder(Options options, Keyset keyset)
    {
        _options = options;
        int generationIndex = options.KeyGeneration - 1;
        var keyAreaKey = keyset.TryKeyAreaKeyApplication(generationIndex)
            ?? throw new ToolException($"key_area_key_application_{generationIndex:x2} (for keygeneration {options.KeyGeneration}) is not present in the keyset file");
        _writer = new NcaWriter(keyset.HeaderKey, keyAreaKey, options.KeyAreaKey, options.KeyGeneration, options.SdkVersion);
    }

    public int Run()
    {
        using RSA? signer = _options.NoSignNcaSig2 ? null : RSA.Create(2048);
        byte[]? modulus = signer?.ExportParameters(false).Modulus;

        var npdm = Npdm.Load(Path.Combine(_options.ExefsDir, "main.npdm"), _options.TitleId, modulus, out ulong titleId);
        var nacp = Nacp.Load(Path.Combine(_options.ControlDir, "control.nacp"), _options.TitleId, _options.TitleName,
            _options.TitlePublisher, !_options.NoPatchNacpLogo);
        CheckDirectories();

        string nspPath = _options.OutputPath ?? Path.Combine(_options.NspDir, $"{titleId:x16}.nsp");
        string nspDir = Path.GetDirectoryName(Path.GetFullPath(nspPath))!;
        Directory.CreateDirectory(nspDir);
        string tempDir = _options.TempDir ?? nspDir;
        Directory.CreateDirectory(tempDir);

        int contentCount = 2 + (_options.HtmlDocDir is null ? 0 : 1) + (_options.LegalInfoDir is null ? 0 : 1);

        Console.WriteLine($"Title ID: {titleId:x16}");
        CompressionSummary? summary = null;
        var records = new List<ContentRecord>();
        using (_nsp = new NspWriter(nspPath, contentCount))
        {
            records.Add(new ContentRecord(WriteProgramNca(titleId, npdm, signer, tempDir, ref summary), Cnmt.ContentTypeProgram));
            records.Add(new ContentRecord(WriteRomFsNca("Control", NcaContentType.Control, _options.ControlDir, titleId,
                new Dictionary<string, byte[]> { ["control.nacp"] = nacp }), Cnmt.ContentTypeControl));
            if (_options.HtmlDocDir is { } html)
                records.Add(new ContentRecord(WriteRomFsNca("HtmlDoc", NcaContentType.Manual, html, titleId, null), Cnmt.ContentTypeHtmlDocument));
            if (_options.LegalInfoDir is { } legal)
                records.Add(new ContentRecord(WriteRomFsNca("LegalInfo", NcaContentType.Manual, legal, titleId, null), Cnmt.ContentTypeLegalInformation));

            uint requiredSystemVersion = _options.RequiredSystemVersion ?? (summary is null ? 0 : Options.CompressionMinSystemVersion);
            var cnmt = Cnmt.Build(titleId, _options.TitleVersion ?? 0, requiredSystemVersion, records);
            WriteMetaNca(titleId, cnmt);

            _nsp.Finish();
            if (_options.KeepNcaDir)
                _nsp.ExportNcas(_options.NcaDir);
        }

        PrintSummary(titleId, nspPath, summary);
        return 0;
    }

    private NcaInfo WriteProgramNca(ulong titleId, byte[] npdm, RSA? signer, string tempDir, ref CompressionSummary? summary)
    {
        var sections = new NcaSection?[3];

        Console.WriteLine("Hashing ExeFS");
        sections[0] = NcaSections.Pfs0(BuildPfs0(_options.ExefsDir, new Dictionary<string, byte[]> { ["main.npdm"] = npdm }),
            NcaSections.ExefsHashBlockSize, !_options.Plaintext);

        if (!_options.NoLogo)
            sections[2] = NcaSections.Pfs0(BuildPfs0(_options.LogoDir, null), NcaSections.LogoHashBlockSize, encrypted: false);

        if (_options.NoRomfs)
            return _nsp.WriteNca(_writer, "Program", NcaContentType.Program, titleId, sections, signer);

        var image = RomFsBuilder.Build(_options.RomfsDir);
        if (!_options.Compress)
        {
            var hashing = new ProgressReporter("Hashing RomFS", image.Length);
            sections[1] = NcaSections.RomFs(image, !_options.Plaintext, hashing);
            hashing.Done();
            return _nsp.WriteNca(_writer, "Program", NcaContentType.Program, titleId, sections, signer);
        }

        // DeleteOnClose: the temporary data disappears even if the process is killed part way through.
        string tempPath = Path.Combine(tempDir, $".hacbrewpacklz_{Environment.ProcessId}_{titleId:x16}.tmp");
        using var payload = new FileStream(tempPath, FileMode.Create, FileAccess.ReadWrite, FileShare.None, 1 << 20,
            FileOptions.DeleteOnClose | FileOptions.SequentialScan);

        var progress = new ProgressReporter("Compressing RomFS", image.Length, showOutputSize: true);
        var compressed = RomFsCompressor.Run(image, payload, _options.BlockSize, _options.Level, _options.Threads, progress);
        progress.Done();

        sections[1] = NcaSections.CompressedRomFs(compressed, new HandleSource(payload.SafeFileHandle, compressed.DataSize), !_options.Plaintext);
        summary = new CompressionSummary(compressed.VirtualSize, compressed.DataSize, compressed.Lz4Blocks, compressed.StoredBlocks, compressed.EntryCount);
        return _nsp.WriteNca(_writer, "Program", NcaContentType.Program, titleId, sections, signer);
    }

    private NcaInfo WriteRomFsNca(string label, NcaContentType type, string directory, ulong titleId, IReadOnlyDictionary<string, byte[]>? replacements)
    {
        var sections = new NcaSection?[] { NcaSections.RomFs(RomFsBuilder.Build(directory, replacements), !_options.Plaintext, null) };
        return _nsp.WriteNca(_writer, label, type, titleId, sections, null);
    }

    private void WriteMetaNca(ulong titleId, byte[] cnmt)
    {
        var pfs0 = Pfs0Builder.Build([(Cnmt.FileName(titleId), new BytesSource(cnmt))]);
        var sections = new NcaSection?[] { NcaSections.Pfs0(pfs0, NcaSections.MetaHashBlockSize, !_options.Plaintext) };
        _nsp.WriteNca(_writer, "Meta", NcaContentType.Meta, titleId, sections, null, ".cnmt.nca");
    }

    private static ConcatSource BuildPfs0(string directory, IReadOnlyDictionary<string, byte[]>? replacements)
    {
        var files = new DirectoryInfo(directory).EnumerateFiles()
            .OrderBy(f => f.Name, StringComparer.OrdinalIgnoreCase)
            .Select(f => (f.Name, replacements is not null && replacements.TryGetValue(f.Name, out var data)
                ? (DataSource)new BytesSource(data)
                : new FileSource(f.FullName, f.Length)));
        return Pfs0Builder.Build(files);
    }

    private void CheckDirectories()
    {
        if (!_options.NoRomfs && !Directory.Exists(_options.RomfsDir))
            throw new ToolException($"RomFS directory '{_options.RomfsDir}' not found (use --romfsdir or --noromfs)");
        if (!_options.NoLogo && !Directory.Exists(_options.LogoDir))
            throw new ToolException($"Logo directory '{_options.LogoDir}' not found (use --logodir or --nologo)");
        foreach (var dir in new[] { _options.HtmlDocDir, _options.LegalInfoDir })
        {
            if (dir is not null && !Directory.Exists(dir))
                throw new ToolException($"Directory '{dir}' not found");
        }
    }

    private void PrintSummary(ulong titleId, string nspPath, CompressionSummary? summary)
    {
        Console.WriteLine();
        Console.WriteLine("Summary:");
        Console.WriteLine();
        Console.WriteLine($"Title ID: {titleId:x16}");
        uint sdk = _options.SdkVersion;
        Console.WriteLine($"SDK Version: {(sdk >> 24) & 0xFF}.{(sdk >> 16) & 0xFF}.{(sdk >> 8) & 0xFF}.{sdk & 0xFF}");
        Console.WriteLine($"Section Crypto Type: {(_options.Plaintext ? "Plaintext" : "Regular Crypto")}");
        Console.WriteLine($"Keygeneration: {_options.KeyGeneration}");
        Console.WriteLine($"Key area key 2: {Convert.ToHexString(_options.KeyAreaKey)}");
        Console.WriteLine($"Program NCA RomFS Section: {(_options.NoRomfs ? "No" : summary is null ? "Yes (not compressed)" : "Yes (LZ4 compressed)")}");
        Console.WriteLine($"Program NCA Logo Section: {(_options.NoLogo ? "No" : "Yes")}");
        Console.WriteLine($"HtmlDoc NCA: {(_options.HtmlDocDir is null ? "No" : "Yes")}");
        Console.WriteLine($"LegalInfo NCA: {(_options.LegalInfoDir is null ? "No" : "Yes")}");
        if (summary is { } s)
        {
            Console.WriteLine($"RomFS size: {ProgressReporter.Format(s.VirtualSize)}");
            Console.WriteLine($"RomFS stored as: {ProgressReporter.Format(s.DataSize)} ({s.DataSize * 100.0 / s.VirtualSize:0.0}%, saved {ProgressReporter.Format(Math.Max(s.VirtualSize - s.DataSize, 0))})");
            Console.WriteLine($"RomFS blocks: {s.Lz4Blocks} LZ4, {s.StoredBlocks} stored raw ({s.EntryCount} table entries, {ProgressReporter.Format(_options.BlockSize)} block size, level {_options.Level})");
        }
        Console.WriteLine($"Created NSP: {nspPath} ({ProgressReporter.Format(new FileInfo(nspPath).Length)})");
    }

    private sealed record CompressionSummary(long VirtualSize, long DataSize, long Lz4Blocks, long StoredBlocks, int EntryCount);
}
