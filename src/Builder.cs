using System.Buffers.Binary;
using System.Security.Cryptography;

namespace HacBrewPackLz;

/// <summary>
/// Writes the NSP in one pass: a reserved PFS0 header, then each NCA straight into the file (hashing as it goes),
/// then the real header. Only the compressed RomFS needs a temporary file, because its hash levels depend on the
/// compressed size and have to be written in front of it.
/// </summary>
internal sealed class Builder
{
    private const int PfsEntrySize = 0x18;
    private const int NcaNameLength = 36;      // 32 hex digits + ".nca"
    private const int MetaNcaNameLength = 41;  // 32 hex digits + ".cnmt.nca"

    private readonly Options _options;
    private readonly NcaWriter _writer;
    private readonly List<(string name, long offset, long size)> _files = [];

    private FileStream _nsp = null!;
    private long _dataStart;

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
        string partPath = nspPath + ".part";

        int contentCount = 2 + (_options.HtmlDocDir is null ? 0 : 1) + (_options.LegalInfoDir is null ? 0 : 1);
        int nameTable = Align((contentCount * (NcaNameLength + 1)) + MetaNcaNameLength + 1, 0x20);
        _dataStart = 0x10 + (contentCount + 1) * PfsEntrySize + nameTable;

        Console.WriteLine($"Title ID: {titleId:x16}");
        CompressionSummary? summary = null;
        var records = new List<ContentRecord>();
        bool finished = false;
        ConsoleCancelEventHandler onCancel = (_, _) =>
        {
            _nsp?.Dispose();
            TryDelete(partPath);
        };
        Console.CancelKeyPress += onCancel;
        try
        {
            _nsp = new FileStream(partPath, FileMode.Create, FileAccess.ReadWrite, FileShare.None, 1 << 20);
            _nsp.SetLength(_dataStart);
            _nsp.Position = _dataStart;

            records.Add(new ContentRecord(WriteProgramNca(titleId, npdm, signer, tempDir, ref summary), Cnmt.ContentTypeProgram));
            records.Add(new ContentRecord(WriteRomFsNca("Control", NcaContentType.Control, _options.ControlDir, titleId,
                new Dictionary<string, byte[]> { ["control.nacp"] = nacp }), Cnmt.ContentTypeControl));
            if (_options.HtmlDocDir is { } html)
                records.Add(new ContentRecord(WriteRomFsNca("HtmlDoc", NcaContentType.Manual, html, titleId, null), Cnmt.ContentTypeHtmlDocument));
            if (_options.LegalInfoDir is { } legal)
                records.Add(new ContentRecord(WriteRomFsNca("LegalInfo", NcaContentType.Manual, legal, titleId, null), Cnmt.ContentTypeLegalInformation));

            uint requiredSystemVersion = _options.RequiredSystemVersion ?? (summary is null ? 0 : Options.CompressionMinSystemVersion);
            var cnmt = Cnmt.Build(titleId, _options.TitleVersion, requiredSystemVersion, records);
            WriteMetaNca(titleId, cnmt);

            WritePfsHeader();
            _nsp.Flush(true);
            _nsp.Dispose();
            File.Move(partPath, nspPath, overwrite: true);
            finished = true;
        }
        finally
        {
            Console.CancelKeyPress -= onCancel;
            _nsp?.Dispose();
            if (!finished)
                TryDelete(partPath);
        }

        if (_options.KeepNcaDir)
            ExportNcas(nspPath);

        PrintSummary(titleId, nspPath, summary, records.Count);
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
            return WriteNca("Program", NcaContentType.Program, titleId, sections, signer);

        var image = RomFsBuilder.Build(_options.RomfsDir);
        if (!_options.Compress)
        {
            var hashing = new ProgressReporter("Hashing RomFS", image.Length);
            sections[1] = NcaSections.RomFs(image, !_options.Plaintext, hashing);
            hashing.Done();
            return WriteNca("Program", NcaContentType.Program, titleId, sections, signer);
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
        return WriteNca("Program", NcaContentType.Program, titleId, sections, signer);
    }

    private NcaInfo WriteRomFsNca(string label, NcaContentType type, string directory, ulong titleId, IReadOnlyDictionary<string, byte[]>? replacements)
    {
        var sections = new NcaSection?[] { NcaSections.RomFs(RomFsBuilder.Build(directory, replacements), !_options.Plaintext, null) };
        return WriteNca(label, type, titleId, sections, null);
    }

    private void WriteMetaNca(ulong titleId, byte[] cnmt)
    {
        var pfs0 = Pfs0Builder.Build([(Cnmt.FileName(titleId), new BytesSource(cnmt))]);
        var sections = new NcaSection?[] { NcaSections.Pfs0(pfs0, NcaSections.MetaHashBlockSize, !_options.Plaintext) };
        WriteNca("Meta", NcaContentType.Meta, titleId, sections, null, ".cnmt.nca");
    }

    private NcaInfo WriteNca(string label, NcaContentType type, ulong titleId, NcaSection?[] sections, RSA? signer, string extension = ".nca")
    {
        long total = sections.Where(s => s is not null).Sum(s => (s!.Data.Length + 0x1FF) & ~0x1FFL);
        var progress = new ProgressReporter($"Writing {label} NCA", total);
        long start = _nsp.Position;
        var info = _writer.Write(_nsp, type, titleId, sections, signer, progress);
        progress.Done();
        _files.Add((info.Id + extension, start - _dataStart, info.Size));
        Console.WriteLine($"  {info.Id}{extension} ({ProgressReporter.Format(info.Size)})");
        return info;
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

    private void WritePfsHeader()
    {
        using var strings = new MemoryStream();
        var nameOffsets = new int[_files.Count];
        for (int i = 0; i < _files.Count; i++)
        {
            nameOffsets[i] = (int)strings.Position;
            strings.Write(System.Text.Encoding.ASCII.GetBytes(_files[i].name));
            strings.WriteByte(0);
        }

        int nameTable = (int)(_dataStart - 0x10 - _files.Count * PfsEntrySize);
        if (strings.Length > nameTable)
            throw new InvalidOperationException("PFS0 name table reservation is too small");

        var header = new byte[_dataStart];
        var h = header.AsSpan();
        "PFS0"u8.CopyTo(h);
        BinaryPrimitives.WriteInt32LittleEndian(h[4..], _files.Count);
        BinaryPrimitives.WriteInt32LittleEndian(h[8..], nameTable);
        for (int i = 0; i < _files.Count; i++)
        {
            var e = h[(0x10 + i * PfsEntrySize)..];
            BinaryPrimitives.WriteInt64LittleEndian(e, _files[i].offset);
            BinaryPrimitives.WriteInt64LittleEndian(e[8..], _files[i].size);
            BinaryPrimitives.WriteInt32LittleEndian(e[0x10..], nameOffsets[i]);
        }
        strings.ToArray().CopyTo(h[(0x10 + _files.Count * PfsEntrySize)..]);

        _nsp.Flush();
        _nsp.Position = 0;
        _nsp.Write(header);
    }

    private void ExportNcas(string nspPath)
    {
        Directory.CreateDirectory(_options.NcaDir);
        using var nsp = new FileStream(nspPath, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20);
        var buffer = new byte[1 << 20];
        foreach (var (name, offset, size) in _files)
        {
            using var output = new FileStream(Path.Combine(_options.NcaDir, name), FileMode.Create, FileAccess.Write, FileShare.None, 1 << 20);
            nsp.Position = _dataStart + offset;
            for (long left = size; left > 0;)
            {
                int n = nsp.Read(buffer, 0, (int)Math.Min(buffer.Length, left));
                if (n <= 0)
                    throw new ToolException($"Unexpected end of '{nspPath}'");
                output.Write(buffer, 0, n);
                left -= n;
            }
        }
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

    private void PrintSummary(ulong titleId, string nspPath, CompressionSummary? summary, int contentCount)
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

    private static void TryDelete(string path)
    {
        try
        {
            File.Delete(path);
        }
        catch (IOException)
        {
        }
        catch (UnauthorizedAccessException)
        {
        }
    }

    private static int Align(int value, int alignment) => (value + alignment - 1) & ~(alignment - 1);

    private sealed record CompressionSummary(long VirtualSize, long DataSize, long Lz4Blocks, long StoredBlocks, int EntryCount);
}
