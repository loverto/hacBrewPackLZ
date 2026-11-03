using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace HacBrewPackLz;

/// <summary>Title keys from the tickets inside the given NSPs, and from title.keys beside the keyset.</summary>
internal sealed class TicketStore(Keyset keyset)
{
    private const int MaxTicketSize = 0x4000;

    private readonly Dictionary<string, byte[]> _encryptedKeys = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> _personalized = new(StringComparer.OrdinalIgnoreCase);

    /// <summary>Files get opened several at a time.</summary>
    private readonly object _gate = new();

    public void AddFrom(GameArchive nsp)
    {
        foreach (var entry in nsp.Entries)
        {
            if (!entry.Name.EndsWith(".tik", StringComparison.OrdinalIgnoreCase) || entry.Size > MaxTicketSize)
                continue;
            var ticket = new byte[entry.Size];
            nsp.Open(entry).Read(0, ticket, 0, ticket.Length);
            lock (_gate)
                AddTicket(ticket);
        }
    }

    public byte[] GetTitleKey(ReadOnlySpan<byte> rightsId, int generationIndex, string ncaName)
    {
        string id = Convert.ToHexString(rightsId);
        byte[]? encrypted;
        bool personalized;
        lock (_gate)
        {
            _encryptedKeys.TryGetValue(id, out encrypted);
            personalized = _personalized.Contains(id);
        }
        if (encrypted is not null)
        {
            var kek = keyset.TryTitleKek(generationIndex)
                ?? throw new ToolException($"titlekek_{generationIndex:x2} is not in the keyset, it is needed for {ncaName}. Your keys may be older than this game");
            return NcaCrypto.EcbDecrypt(kek, encrypted);
        }
        if (keyset.TryTitleKey(id) is { } plain)
            return plain;
        if (personalized)
            throw new ToolException($"{ncaName} uses a personalized ticket tied to one console, which isn't supported. Add its key to title.keys beside your keyset");
        throw new ToolException($"{ncaName} needs a title key, but the NSP has no ticket for rights ID {id}. Add its key to title.keys beside your keyset");
    }

    private void AddTicket(byte[] ticket)
    {
        if (ticket.Length < 4)
            return;
        int bodyOffset = BinaryPrimitives.ReadUInt32LittleEndian(ticket) switch
        {
            0x10000 or 0x10003 => 4 + 0x200 + 0x3C,
            0x10001 or 0x10004 => 4 + 0x100 + 0x3C,
            0x10002 or 0x10005 => 4 + 0x3C + 0x40,
            _ => -1,
        };
        if (bodyOffset < 0 || ticket.Length < bodyOffset + 0x170)
            return;

        var body = ticket.AsSpan(bodyOffset);
        string rightsId = Convert.ToHexString(body.Slice(0x160, 0x10));
        if (body[0x141] == 0)
            _encryptedKeys[rightsId] = body.Slice(0x40, 0x10).ToArray();
        else
            _personalized.Add(rightsId);
    }
}

internal sealed class NcaFsSection
{
    public const byte FsRomFs = 0;
    public const byte FsPartition = 1;
    public const byte HashSha256 = 2;
    public const byte HashIntegrity = 3;
    public const byte HashSha3 = 5;
    public const byte HashIntegritySha3 = 6;
    public const byte EncryptNone = 1;
    public const byte EncryptCtr = 3;
    public const byte EncryptCtrEx = 4;

    public required int Index { get; init; }
    public required long Offset { get; init; }
    public required long Size { get; init; }
    public required byte[] Header { get; init; }

    public byte FsType => Header[2];
    public byte HashType => Header[3];
    public byte Encryption => Header[4];
    public ulong UpperIv => BinaryPrimitives.ReadUInt64LittleEndian(Header.AsSpan(0x140));
    public uint SecureValue => BinaryPrimitives.ReadUInt32LittleEndian(Header.AsSpan(0x144));

    public long IndirectOffset => BinaryPrimitives.ReadInt64LittleEndian(Header.AsSpan(0x100));
    public long IndirectSize => BinaryPrimitives.ReadInt64LittleEndian(Header.AsSpan(0x108));
    public ReadOnlySpan<byte> IndirectHeader => Header.AsSpan(0x110, 0x10);
    public long CtrExOffset => BinaryPrimitives.ReadInt64LittleEndian(Header.AsSpan(0x120));
    public long CtrExSize => BinaryPrimitives.ReadInt64LittleEndian(Header.AsSpan(0x128));
    public ReadOnlySpan<byte> CtrExHeader => Header.AsSpan(0x130, 0x10);
    public bool HasIndirect => IndirectSize != 0;

    public long SparseTableOffset => BinaryPrimitives.ReadInt64LittleEndian(Header.AsSpan(0x148));
    public long SparseTableSize => BinaryPrimitives.ReadInt64LittleEndian(Header.AsSpan(0x150));
    public ReadOnlySpan<byte> SparseTableHeader => Header.AsSpan(0x158, 0x10);
    public long SparseDataOffset => BinaryPrimitives.ReadInt64LittleEndian(Header.AsSpan(0x168));
    public ushort SparseGeneration => BinaryPrimitives.ReadUInt16LittleEndian(Header.AsSpan(0x170));
    /// <summary>Most of it isn't in the file, as this base game was cut down to what its update still reads from it.</summary>
    public bool HasSparse => SparseGeneration != 0;

    public long CompressionOffset => BinaryPrimitives.ReadInt64LittleEndian(Header.AsSpan(0x178));
    public long CompressionSize => BinaryPrimitives.ReadInt64LittleEndian(Header.AsSpan(0x180));
    public ReadOnlySpan<byte> CompressionHeader => Header.AsSpan(0x188, 0x10);
    public bool HasCompression => CompressionOffset != 0 && CompressionSize != 0;
}

/// <summary>
/// Reads an existing NCA in the same layer order as the firmware: decryption (with AES-CTR-Ex and the update's
/// indirect table when there is one), then the hash tree, then decompression. Every block is checked against the
/// hash tree on the way through, so damaged input or an update that doesn't belong to its base stops the job.
/// </summary>
internal sealed class NcaFile
{
    private const int KeyIndexCtr = 2;

    private readonly DataSource _raw;
    private readonly NczSource? _ncz;
    private readonly Keyset _keyset;
    private readonly TicketStore _tickets;
    private byte[]? _contentKey;

    public string Name { get; }
    public byte[] Header { get; }
    public NcaFsSection?[] Sections { get; } = new NcaFsSection?[4];

    public NcaContentType ContentType => (NcaContentType)Header[0x205];
    public ulong ProgramId => BinaryPrimitives.ReadUInt64LittleEndian(Header.AsSpan(0x210));
    public int ContentIndex => BinaryPrimitives.ReadInt32LittleEndian(Header.AsSpan(0x218));
    public uint SdkVersion => BinaryPrimitives.ReadUInt32LittleEndian(Header.AsSpan(0x21C));
    public int GenerationIndex => Math.Max(Math.Max(Header[0x206], Header[0x220]) - 1, 0);
    public bool HasRightsId => Header.AsSpan(0x230, 0x10).IndexOfAnyExcept((byte)0) >= 0;
    /// <summary>Whether any of it is only there in part, and needs an update to be whole.</summary>
    public bool HoldsOnlyPart => Sections.Any(s => s is { HasSparse: true });

    /// <summary>Data that can only be read efficiently from front to back, which is the case for a solid NCZ.</summary>
    public bool ReadsInOrder => _ncz is { IsSolid: true };

    public NcaFile(DataSource raw, string name, Keyset keyset, TicketStore tickets)
    {
        _raw = raw;
        _ncz = raw as NczSource;
        _keyset = keyset;
        _tickets = tickets;
        Name = name;
        if (raw.Length < 0xC00)
            throw new ToolException($"{name} is only {raw.Length} bytes, where an NCA takes at least 3 KB");

        Header = new byte[0xC00];
        raw.Read(0, Header, 0, Header.Length);
        NcaCrypto.XtsTransform(keyset.HeaderKey, Header, Header.Length, encrypt: false);
        if (!Header.AsSpan(0x200, 4).SequenceEqual("NCA3"u8))
            throw new ToolException($"{name} isn't a readable NCA3. It may be damaged, or your header_key may be wrong");

        for (int i = 0; i < Sections.Length; i++)
        {
            long start = BinaryPrimitives.ReadUInt32LittleEndian(Header.AsSpan(0x240 + i * 0x10)) * 0x200L;
            long end = BinaryPrimitives.ReadUInt32LittleEndian(Header.AsSpan(0x244 + i * 0x10)) * 0x200L;
            if (start == 0 && end == 0)
                continue;

            var fsHeader = Header.AsSpan(0x400 + i * 0x200, 0x200).ToArray();
            if (!SHA256.HashData(fsHeader).AsSpan().SequenceEqual(Header.AsSpan(0x280 + i * 0x20, 0x20)))
                throw new ToolException($"{name} section {i} has a damaged FS header");
            var section = new NcaFsSection { Index = i, Offset = start, Size = end - start, Header = fsHeader };
            // A section that's been cut down still says where it used to be, which can be well past the end of the file.
            if (start < 0xC00 || end < start || (end > raw.Length && !section.HasSparse))
                throw new ToolException($"{name} section {i} lies outside the file");
            Sections[i] = section;
            _ncz?.KeepIfSmall(start, end - start);
        }
    }

    /// <summary>Lets go of what a compressed source holds on to. It's picked up again if the NCA is read again.</summary>
    public void ReleaseMemory() => _ncz?.ReleaseMemory();

    /// <summary>The section's bytes after decryption, with no other layers applied.</summary>
    public DataSource OpenPhysical(NcaFsSection section)
    {
        // An NCZ holds its sections decrypted, so neither keys nor tickets come into it.
        DataSource raw = section.HasSparse ? OpenSparse(section) : new SubSource(_raw, section.Offset, section.Size);
        if (_ncz is not null)
            return raw;

        switch (section.Encryption)
        {
            case NcaFsSection.EncryptNone:
                return raw;
            case NcaFsSection.EncryptCtr:
                return new AesCtrSource(raw, ContentKey, section.Offset, section.UpperIv);
            case NcaFsSection.EncryptCtrEx:
                // An update that changes nothing in this section has none of its own data in it, and so nothing for the table to say.
                if (section.CtrExSize == 0)
                    return new AesCtrSource(raw, ContentKey, section.Offset, section.UpperIv);
                var table = ReadMetaTable(section, section.CtrExOffset, section.CtrExSize);
                return new AesCtrExSource(raw, ContentKey, section.Offset, section.SecureValue, table, section.CtrExHeader, Name);
            default:
                throw new ToolException($"{Name} section {section.Index} uses encryption type {section.Encryption}, which isn't supported");
        }
    }

    private DataSource OpenSparse(NcaFsSection section)
    {
        if (_ncz is not null)
            throw new ToolException($"{Name} section {section.Index} is only there in part, which can't be read from an NCZ");
        // With nothing listed, none of it is here at all, and the update has all of it.
        if (BinaryPrimitives.ReadInt32LittleEndian(section.SparseTableHeader[8..]) == 0)
            return new ZeroSource(section.Size);

        long start = section.SparseDataOffset + section.SparseTableOffset, size = section.SparseTableSize;
        if (section.SparseDataOffset < 0 || section.SparseTableOffset < 0 || size <= 0 || start + size > _raw.Length || size > int.MaxValue)
            throw new ToolException($"{Name} section {section.Index} has a sparse table outside the file");

        // Its table is encrypted where it now is, with a counter that says which time this section was cut down.
        DataSource raw = new SubSource(_raw, start, size);
        if (section.Encryption != NcaFsSection.EncryptNone)
            raw = new AesCtrSource(raw, ContentKey, start, ((ulong)section.SecureValue << 32) | ((uint)section.SparseGeneration << 16));
        var table = new byte[size];
        raw.Read(0, table, 0, table.Length);
        return new SparseSource(_raw, section.SparseDataOffset, section.Size, table, section.SparseTableHeader, Name);
    }

    /// <summary>The section as the hash tree sees it: an update's section is rebuilt from its base and its own data.</summary>
    public DataSource OpenLogical(NcaFsSection section, NcaFile? baseNca)
    {
        if (section.HasSparse)
            throw new ToolException($"{Name} only holds part of the game, and the rest of it is in its update");
        var physical = OpenPhysical(section);
        if (!section.HasIndirect)
            return physical;

        DataSource? original = baseNca?.Sections[section.Index] is { } baseSection ? baseNca.OpenPhysical(baseSection) : null;
        var table = ReadMetaTable(section, section.IndirectOffset, section.IndirectSize);
        return new IndirectSource(original, physical, table, section.IndirectHeader, Name);
    }

    /// <summary>The plain RomFS image of a section, with decompression and normally hash checking applied.</summary>
    /// <param name="verify">False only for estimates: hash blocks are large, so checking them defeats reading a small sample.</param>
    public DataSource OpenRomFsImage(NcaFsSection section, NcaFile? baseNca, bool verify = true)
    {
        if (section.FsType != NcaFsSection.FsRomFs)
            throw new ToolException($"{Name} section {section.Index} is not a RomFS");

        var logical = OpenLogical(section, baseNca);
        var hint = section.HasIndirect ? ", or this update doesn't belong to this base game" : "";
        var what = $"{Name} section {section.Index}";
        DataSource data = section.HashType switch
        {
            NcaFsSection.HashIntegrity or NcaFsSection.HashIntegritySha3 => OpenIntegrityData(section, logical, what, hint, verify),
            _ => throw new ToolException($"{what} has a RomFS with hash type {section.HashType}, which isn't supported"),
        };
        return section.HasCompression ? OpenCompressed(section, data) : data;
    }

    public Pfs0Archive OpenPfs0(NcaFsSection section, NcaFile? baseNca, bool verify = true) =>
        Pfs0Archive.Open(OpenLogical(section, baseNca), section, $"{Name} section {section.Index}", verify);

    private byte[] ContentKey => _contentKey ??= ResolveContentKey();

    private byte[] ResolveContentKey()
    {
        if (HasRightsId)
            return _tickets.GetTitleKey(Header.AsSpan(0x230, 0x10), GenerationIndex, Name);

        int keyAreaIndex = Header[0x207];
        var kaek = _keyset.TryKeyAreaKey(keyAreaIndex, GenerationIndex)
            ?? throw new ToolException($"The key area key for generation {GenerationIndex:x2} is not in the keyset, it is needed for {Name}. Your keys may be older than this game");
        var keyArea = NcaCrypto.EcbDecrypt(kaek, Header.AsSpan(0x300, 0x40).ToArray());
        return keyArea[(KeyIndexCtr * 0x10)..((KeyIndexCtr + 1) * 0x10)];
    }

    /// <summary>The update tables always use plain AES-CTR with the section's own counter value.</summary>
    private byte[] ReadMetaTable(NcaFsSection section, long offset, long size)
    {
        if (offset < 0 || size <= 0 || offset + size > section.Size || size > int.MaxValue)
            throw new ToolException($"{Name} section {section.Index} has an update table outside the section");

        DataSource raw = new SubSource(_raw, section.Offset, section.Size);
        if (section.Encryption != NcaFsSection.EncryptNone && _ncz is null)
            raw = new AesCtrSource(raw, ContentKey, section.Offset, section.UpperIv);
        var table = new byte[size];
        raw.Read(offset, table, 0, table.Length);
        return table;
    }

    private DataSource OpenIntegrityData(NcaFsSection section, DataSource logical, string what, string hint, bool wantVerify)
    {
        var h = section.Header.AsSpan();
        if (!h.Slice(0x08, 4).SequenceEqual("IVFC"u8))
            throw new ToolException($"{what} has no IVFC header");
        int layers = BinaryPrimitives.ReadInt32LittleEndian(h[0x14..]);
        if (layers < 2 || layers > 7)
            throw new ToolException($"{what} has {layers} IVFC layers");

        // SHA-3 trees exist in the format but SHA-3 isn't available on every OS this runs on: read them unchecked.
        bool verify = wantVerify && section.HashType == NcaFsSection.HashIntegrity;
        if (wantVerify && !verify)
            Ui.Warn($"{what} uses a SHA-3 hash tree, so its data can't be checked");

        byte[] hashes = h.Slice(0xC8, 0x20).ToArray();
        int levels = layers - 1;
        for (int level = 0; level < levels; level++)
        {
            var info = h[(0x18 + level * 0x18)..];
            long offset = BinaryPrimitives.ReadInt64LittleEndian(info);
            long size = BinaryPrimitives.ReadInt64LittleEndian(info[8..]);
            int order = BinaryPrimitives.ReadInt32LittleEndian(info[0x10..]);
            if (offset < 0 || size < 0 || offset + size > logical.Length || order < 9 || order > 24)
                throw new ToolException($"{what} has an invalid IVFC level {level}");

            if (level == levels - 1)
            {
                var data = new SubSource(logical, offset, size);
                return verify ? new VerifiedSource(data, hashes, 1 << order, what, hint) : data;
            }
            if (!verify)
                continue;

            var bytes = new byte[size];
            logical.Read(offset, bytes, 0, bytes.Length);
            VerifiedSource.CheckBlocks(new BytesSource(bytes), 0, size, hashes, 1 << order, what, hint);
            hashes = bytes;
        }
        throw new InvalidOperationException();
    }

    private DataSource OpenCompressed(NcaFsSection section, DataSource data)
    {
        long offset = section.CompressionOffset, size = section.CompressionSize;
        if (offset < 0 || size <= 0 || offset + size > data.Length || size > int.MaxValue)
            throw new ToolException($"{Name} section {section.Index} has a compression table outside its data");

        var table = new byte[size];
        data.Read(offset, table, 0, table.Length);
        return new CompressedImageSource(new SubSource(data, 0, offset), table, section.CompressionHeader, Name);
    }
}

internal sealed class CtrDecryptor(DataSource raw, byte[] key, long sectionFileOffset)
{
    // One for each thread that reads, as they can't be shared.
    private readonly ThreadLocal<AesCtrTransform> _ctr = new(() => new AesCtrTransform(key, 0));
    [ThreadStatic] private static byte[]? t_scratch;

    public bool ReadsAtOnce => raw.ReadsAtOnce;

    public void Read(long offset, byte[] buffer, int bufferOffset, int count, ulong upperIv)
    {
        long aligned = offset & ~15L;
        int head = (int)(offset - aligned);
        int total = (head + count + 15) & ~15;
        if (head == 0 && total == count)
        {
            raw.Read(offset, buffer, bufferOffset, count);
            _ctr.Value!.Transform(buffer, bufferOffset, count, sectionFileOffset + offset, upperIv);
            return;
        }

        var scratch = t_scratch;
        if (scratch is null || scratch.Length < total)
            t_scratch = scratch = new byte[Math.Max(total, 0x10000)];
        raw.Read(aligned, scratch, 0, total);
        _ctr.Value!.Transform(scratch, 0, total, sectionFileOffset + aligned, upperIv);
        Buffer.BlockCopy(scratch, head, buffer, bufferOffset, count);
    }
}

internal sealed class AesCtrSource(DataSource raw, byte[] key, long sectionFileOffset, ulong upperIv) : DataSource
{
    private readonly CtrDecryptor _decryptor = new(raw, key, sectionFileOffset);

    public override long Length => raw.Length;
    public override bool ReadsAtOnce => _decryptor.ReadsAtOnce;

    public override void Read(long offset, byte[] buffer, int bufferOffset, int count) =>
        _decryptor.Read(offset, buffer, bufferOffset, count, upperIv);
}

/// <summary>An update's own data: each region has its own counter value, listed in the AES-CTR-Ex table.</summary>
internal sealed class AesCtrExSource : DataSource
{
    private const int EntrySize = 0x10;

    private readonly DataSource _raw;
    private readonly CtrDecryptor _decryptor;
    private readonly uint _secureValue;
    private readonly long[] _offsets;
    private readonly int[] _generations;
    private readonly bool[] _encrypted;
    private readonly long _end;
    private readonly string _name;
    private int _cursor;

    public AesCtrExSource(DataSource raw, byte[] key, long sectionFileOffset, uint secureValue, byte[] table, ReadOnlySpan<byte> treeHeader, string name)
    {
        _raw = raw;
        _decryptor = new CtrDecryptor(raw, key, sectionFileOffset);
        _secureValue = secureValue;
        _name = name;

        int count = BucketTree.ReadHeader(treeHeader, name);
        _offsets = new long[count];
        _generations = new int[count];
        _encrypted = new bool[count];
        var offsets = _offsets;
        var generations = _generations;
        var encrypted = _encrypted;
        _end = BucketTree.EnumerateEntries(table, EntrySize, count, name, (i, e) =>
        {
            offsets[i] = BinaryPrimitives.ReadInt64LittleEndian(e);
            encrypted[i] = e[8] == 0;
            generations[i] = BinaryPrimitives.ReadInt32LittleEndian(e[0xC..]);
        });
    }

    public override long Length => _raw.Length;
    public override bool ReadsAtOnce => _raw.ReadsAtOnce;

    public override void Read(long offset, byte[] buffer, int bufferOffset, int count)
    {
        while (count > 0)
        {
            int entry = Locate(offset);
            long entryEnd = entry + 1 < _offsets.Length ? _offsets[entry + 1] : _end;
            int n = (int)Math.Min(count, entryEnd - offset);
            if (_encrypted[entry])
                _decryptor.Read(offset, buffer, bufferOffset, n, ((ulong)_secureValue << 32) | (uint)_generations[entry]);
            else
                _raw.Read(offset, buffer, bufferOffset, n);
            offset += n;
            bufferOffset += n;
            count -= n;
        }
    }

    private int Locate(long offset)
    {
        int entry = SortedLookup.Find(_offsets, _end, offset, _cursor);
        if (entry < 0)
            throw new ToolException($"{_name}: offset 0x{offset:x} isn't covered by the AES-CTR-Ex table");
        _cursor = entry;
        return entry;
    }
}

/// <summary>An update's view of a section: every range comes either from the base game's section or from the update.</summary>
internal sealed class IndirectSource : DataSource
{
    private const int EntrySize = 0x14;

    private readonly DataSource? _original;
    private readonly DataSource _patch;
    private readonly long[] _virtual;
    private readonly long[] _physical;
    private readonly bool[] _fromPatch;
    private readonly long _end;
    private readonly string _name;
    private int _cursor;

    public IndirectSource(DataSource? original, DataSource patch, byte[] table, ReadOnlySpan<byte> treeHeader, string name)
    {
        _original = original;
        _patch = patch;
        _name = name;

        int count = BucketTree.ReadHeader(treeHeader, name);
        _virtual = new long[count];
        _physical = new long[count];
        _fromPatch = new bool[count];
        var virt = _virtual;
        var phys = _physical;
        var fromPatch = _fromPatch;
        _end = BucketTree.EnumerateEntries(table, EntrySize, count, name, (i, e) =>
        {
            virt[i] = BinaryPrimitives.ReadInt64LittleEndian(e);
            phys[i] = BinaryPrimitives.ReadInt64LittleEndian(e[8..]);
            fromPatch[i] = BinaryPrimitives.ReadInt32LittleEndian(e[0x10..]) != 0;
        });
    }

    public override long Length => _end;
    public override bool ReadsAtOnce => _patch.ReadsAtOnce && _original?.ReadsAtOnce != false;

    public override void Read(long offset, byte[] buffer, int bufferOffset, int count)
    {
        while (count > 0)
        {
            int entry = SortedLookup.Find(_virtual, _end, offset, _cursor);
            if (entry < 0)
                throw new ToolException($"{_name}: offset 0x{offset:x} isn't covered by the update's table");
            _cursor = entry;

            long entryEnd = entry + 1 < _virtual.Length ? _virtual[entry + 1] : _end;
            int n = (int)Math.Min(count, entryEnd - offset);
            long source = _physical[entry] + (offset - _virtual[entry]);
            if (_fromPatch[entry])
                _patch.Read(source, buffer, bufferOffset, n);
            else if (_original is not null)
                _original.Read(source, buffer, bufferOffset, n);
            else
                throw new ToolException($"{_name} needs its base game, which wasn't provided");

            offset += n;
            bufferOffset += n;
            count -= n;
        }
    }
}

/// <summary>
/// A section of a base game that's been cut down to what its update still reads from it. What's left is kept together, encrypted as it was where
/// it used to be, so to anything reading it this looks like the whole section, with nothing where the rest used to be.
/// </summary>
internal sealed class SparseSource : DataSource
{
    private const int EntrySize = 0x14;

    private readonly DataSource _raw;
    private readonly long _dataStart;
    private readonly long _length;
    private readonly long[] _virtual;
    private readonly long[] _physical;
    private readonly bool[] _present;
    private readonly long _end;
    private int _cursor;

    public SparseSource(DataSource raw, long dataStart, long length, byte[] table, ReadOnlySpan<byte> treeHeader, string name)
    {
        _raw = raw;
        _dataStart = dataStart;
        _length = length;

        int count = BucketTree.ReadHeader(treeHeader, name);
        _virtual = new long[count];
        _physical = new long[count];
        _present = new bool[count];
        var virt = _virtual;
        var phys = _physical;
        var present = _present;
        _end = BucketTree.EnumerateEntries(table, EntrySize, count, name, (i, e) =>
        {
            virt[i] = BinaryPrimitives.ReadInt64LittleEndian(e);
            phys[i] = BinaryPrimitives.ReadInt64LittleEndian(e[8..]);
            present[i] = BinaryPrimitives.ReadInt32LittleEndian(e[0x10..]) == 0;
        });
    }

    public override long Length => _length;
    public override bool ReadsAtOnce => _raw.ReadsAtOnce;

    public override void Read(long offset, byte[] buffer, int bufferOffset, int count)
    {
        while (count > 0)
        {
            int entry = SortedLookup.Find(_virtual, _end, offset, _cursor);
            if (entry < 0)
            {
                Array.Clear(buffer, bufferOffset, count);
                return;
            }
            _cursor = entry;

            long entryEnd = entry + 1 < _virtual.Length ? _virtual[entry + 1] : _end;
            int n = (int)Math.Min(count, entryEnd - offset);
            if (_present[entry])
                _raw.Read(_dataStart + _physical[entry] + (offset - _virtual[entry]), buffer, bufferOffset, n);
            else
                Array.Clear(buffer, bufferOffset, n);

            offset += n;
            bufferOffset += n;
            count -= n;
        }
    }
}

internal static class SortedLookup
{
    /// <summary>Finds the last start at or before value. Sequential reads usually hit the hint or the entry after it.</summary>
    public static int Find(long[] starts, long end, long value, int hint)
    {
        if (value < 0 || value >= end || starts.Length == 0 || value < starts[0])
            return -1;
        if (hint < starts.Length && starts[hint] <= value)
        {
            if (hint + 1 == starts.Length || value < starts[hint + 1])
                return hint;
            if (hint + 2 == starts.Length || value < starts[hint + 2])
                return hint + 1;
        }
        int index = Array.BinarySearch(starts, value);
        return index >= 0 ? index : ~index - 1;
    }
}

/// <summary>The last level of a hash tree, checking whole blocks against their hashes as they are read.</summary>
internal sealed class VerifiedSource(DataSource data, byte[] hashes, int blockSize, string what, string hint) : DataSource
{
    private const int WindowSize = 1 << 22;
    private const int HashSize = 0x20;
    private const int ParallelThreshold = 16;

    private readonly byte[] _window = new byte[Math.Max(WindowSize, blockSize)];
    private long _windowStart = -1;
    private int _windowLength;

    public override long Length => data.Length;

    public override void Read(long offset, byte[] buffer, int bufferOffset, int count)
    {
        if (offset < 0 || offset + count > data.Length)
            throw new ArgumentOutOfRangeException(nameof(offset));

        while (count > 0)
        {
            if (_windowStart < 0 || offset < _windowStart || offset >= _windowStart + _windowLength)
                LoadWindow(offset);
            int inWindow = (int)(offset - _windowStart);
            int n = Math.Min(count, _windowLength - inWindow);
            Buffer.BlockCopy(_window, inWindow, buffer, bufferOffset, n);
            offset += n;
            bufferOffset += n;
            count -= n;
        }
    }

    private void LoadWindow(long offset)
    {
        long start = offset / blockSize * blockSize;
        int length = (int)Math.Min(_window.Length / blockSize * blockSize, data.Length - start);
        data.Read(start, _window, 0, length);
        Check(_window, length, start, hashes, blockSize, what, hint);
        _windowStart = start;
        _windowLength = length;
    }

    public static void CheckBlocks(DataSource source, long start, long size, byte[] hashes, int blockSize, string what, string hint)
    {
        var buffer = new byte[Math.Max(WindowSize / blockSize, 1) * blockSize];
        for (long done = 0; done < size;)
        {
            int n = (int)Math.Min(buffer.Length, size - done);
            source.Read(start + done, buffer, 0, n);
            Check(buffer, n, done, hashes, blockSize, what, hint);
            done += n;
        }
    }

    /// <summary>A short last block is hashed with zeros up to the block size, as the firmware does.</summary>
    private static void Check(byte[] buffer, int length, long position, byte[] hashes, int blockSize, string what, string hint)
    {
        int blocks = (length + blockSize - 1) / blockSize;
        long firstBlock = position / blockSize;
        if ((firstBlock + blocks) * HashSize > hashes.Length)
            throw new ToolException($"{what}: the hash table is too short for its data, the file is damaged{hint}");

        if (length % blockSize != 0)
        {
            if (length + (blockSize - length % blockSize) > buffer.Length)
                throw new InvalidOperationException("Hash buffer too small");
            Array.Clear(buffer, length, blockSize - length % blockSize);
        }

        long failed = -1;
        void CheckOne(int i)
        {
            Span<byte> hash = stackalloc byte[HashSize];
            SHA256.HashData(buffer.AsSpan(i * blockSize, blockSize), hash);
            if (!hash.SequenceEqual(hashes.AsSpan((int)((firstBlock + i) * HashSize), HashSize)))
                Volatile.Write(ref failed, firstBlock + i);
        }

        if (blocks >= ParallelThreshold)
            Parallel.For(0, blocks, CheckOne);
        else
            for (int i = 0; i < blocks; i++)
                CheckOne(i);

        long bad = Volatile.Read(ref failed);
        if (bad >= 0)
            throw new ToolException($"{what}: hash check failed at offset 0x{bad * blockSize:x}. The file is damaged{hint}");
    }
}

/// <summary>A compressed RomFS seen as its plain image. Accepts everything the firmware's reader does, not only this tool's output.</summary>
internal sealed class CompressedImageSource : DataSource
{
    private const int EntrySize = 0x18;
    private const byte TypeNone = 0;
    private const byte TypeZeros = 1;
    private const byte TypeLz4 = 3;

    private readonly DataSource _data;
    private readonly long[] _virtual;
    private readonly long[] _physical;
    private readonly int[] _physicalSize;
    private readonly byte[] _types;
    private readonly long _end;
    private readonly string _name;
    private byte[] _compressed = new byte[0x10000];
    private byte[] _block = new byte[0x10000];
    private int _blockEntry = -1;
    private int _cursor;

    public CompressedImageSource(DataSource data, byte[] table, ReadOnlySpan<byte> treeHeader, string name)
    {
        _data = data;
        _name = name;
        int count = BucketTree.ReadHeader(treeHeader, name);
        _virtual = new long[count];
        _physical = new long[count];
        _physicalSize = new int[count];
        _types = new byte[count];
        var virt = _virtual;
        var phys = _physical;
        var sizes = _physicalSize;
        var types = _types;
        _end = BucketTree.EnumerateEntries(table, EntrySize, count, name, (i, e) =>
        {
            virt[i] = BinaryPrimitives.ReadInt64LittleEndian(e);
            phys[i] = BinaryPrimitives.ReadInt64LittleEndian(e[8..]);
            types[i] = e[0x10];
            sizes[i] = BinaryPrimitives.ReadInt32LittleEndian(e[0x14..]);
        });
    }

    public override long Length => _end;

    public override void Read(long offset, byte[] buffer, int bufferOffset, int count)
    {
        while (count > 0)
        {
            _cursor = SortedLookup.Find(_virtual, _end, offset, _cursor);
            if (_cursor < 0)
                throw new ToolException($"{_name}: offset 0x{offset:x} isn't covered by the compression table");

            long entryEnd = _cursor + 1 < _virtual.Length ? _virtual[_cursor + 1] : _end;
            long inEntry = offset - _virtual[_cursor];
            int n = (int)Math.Min(count, entryEnd - offset);
            switch (_types[_cursor])
            {
                case TypeNone:
                    _data.Read(_physical[_cursor] + inEntry, buffer, bufferOffset, n);
                    break;
                case TypeZeros:
                    Array.Clear(buffer, bufferOffset, n);
                    break;
                case TypeLz4:
                    LoadBlock(_cursor, checked((int)(entryEnd - _virtual[_cursor])));
                    Buffer.BlockCopy(_block, (int)inEntry, buffer, bufferOffset, n);
                    break;
                default:
                    throw new ToolException($"{_name} uses compression type {_types[_cursor]}, which isn't supported");
            }
            offset += n;
            bufferOffset += n;
            count -= n;
        }
    }

    private void LoadBlock(int entry, int virtualSize)
    {
        if (_blockEntry == entry)
            return;
        int physicalSize = _physicalSize[entry];
        if (physicalSize <= 0)
            throw new ToolException($"{_name}: compressed block at 0x{_virtual[entry]:x} has an invalid size");
        if (_compressed.Length < physicalSize)
            _compressed = new byte[physicalSize];
        if (_block.Length < virtualSize)
            _block = new byte[virtualSize];

        _blockEntry = -1;
        _data.Read(_physical[entry], _compressed, 0, physicalSize);
        if (Lz4Decoder.Decode(_compressed, 0, physicalSize, _block, 0, virtualSize) != virtualSize)
            throw new ToolException($"{_name}: compressed block at 0x{_virtual[entry]:x} failed to decode");
        _blockEntry = entry;
    }
}

internal sealed class Pfs0Archive
{
    public sealed record Entry(string Name, long Offset, long Size);

    public DataSource Data { get; }
    public int HashBlockSize { get; }
    public List<Entry> Files { get; } = [];

    private Pfs0Archive(DataSource data, int hashBlockSize)
    {
        Data = data;
        HashBlockSize = hashBlockSize;
    }

    public DataSource Open(Entry entry) => new SubSource(Data, entry.Offset, entry.Size);

    public byte[] ReadAll(Entry entry)
    {
        var bytes = new byte[entry.Size];
        Data.Read(entry.Offset, bytes, 0, bytes.Length);
        return bytes;
    }

    public static Pfs0Archive Open(DataSource logical, NcaFsSection section, string what, bool verify = true)
    {
        if (section.FsType != NcaFsSection.FsPartition)
            throw new ToolException($"{what} is not a PFS0");
        if (section.HashType is not (NcaFsSection.HashSha256 or NcaFsSection.HashSha3))
            throw new ToolException($"{what} has a PFS0 with hash type {section.HashType}, which isn't supported");

        var h = section.Header.AsSpan();
        int blockSize = BinaryPrimitives.ReadInt32LittleEndian(h[0x28..]);
        long tableOffset = BinaryPrimitives.ReadInt64LittleEndian(h[0x30..]);
        long tableSize = BinaryPrimitives.ReadInt64LittleEndian(h[0x38..]);
        long dataOffset = BinaryPrimitives.ReadInt64LittleEndian(h[0x40..]);
        long dataSize = BinaryPrimitives.ReadInt64LittleEndian(h[0x48..]);
        if (blockSize <= 0 || tableOffset < 0 || tableSize < 0 || tableOffset + tableSize > logical.Length || dataOffset < 0 || dataSize < 0x10 || dataOffset + dataSize > logical.Length)
            throw new ToolException($"{what} has an invalid PFS0 layout");

        var data = new SubSource(logical, dataOffset, dataSize);
        if (verify && section.HashType == NcaFsSection.HashSha256)
        {
            var table = new byte[tableSize];
            logical.Read(tableOffset, table, 0, table.Length);
            if (!SHA256.HashData(table).AsSpan().SequenceEqual(h.Slice(0x08, 0x20)))
                throw new ToolException($"{what}: PFS0 master hash check failed, the file is damaged");
            CheckPartialBlocks(data, table, blockSize, what);
        }

        var archive = new Pfs0Archive(data, blockSize);
        archive.ReadEntries(what);
        return archive;
    }

    /// <summary>Unlike IVFC, a short last block in a PFS0 hash table is hashed at its real length.</summary>
    private static void CheckPartialBlocks(DataSource data, byte[] table, int blockSize, string what)
    {
        var buffer = new byte[blockSize];
        long blocks = (data.Length + blockSize - 1) / blockSize;
        if (blocks * 0x20 > table.Length)
            throw new ToolException($"{what}: the PFS0 hash table is too short, the file is damaged");
        Span<byte> hash = stackalloc byte[0x20];
        for (long i = 0; i < blocks; i++)
        {
            int n = (int)Math.Min(blockSize, data.Length - i * blockSize);
            data.Read(i * blockSize, buffer, 0, n);
            SHA256.HashData(buffer.AsSpan(0, n), hash);
            if (!hash.SequenceEqual(table.AsSpan((int)(i * 0x20), 0x20)))
                throw new ToolException($"{what}: PFS0 hash check failed at offset 0x{i * blockSize:x}, the file is damaged");
        }
    }

    private void ReadEntries(string what)
    {
        var head = new byte[0x10];
        Data.Read(0, head, 0, head.Length);
        if (!head.AsSpan(0, 4).SequenceEqual("PFS0"u8))
            throw new ToolException($"{what} doesn't start with a PFS0 header");
        int count = BinaryPrimitives.ReadInt32LittleEndian(head.AsSpan(4));
        int nameTable = BinaryPrimitives.ReadInt32LittleEndian(head.AsSpan(8));
        long tableSize = count * 0x18L + nameTable;
        if (count < 0 || nameTable < 0 || 0x10 + tableSize > Data.Length)
            throw new ToolException($"{what} has a damaged PFS0 header");

        var table = new byte[tableSize];
        Data.Read(0x10, table, 0, table.Length);
        long dataStart = 0x10 + tableSize;
        var names = table.AsSpan(count * 0x18);
        for (int i = 0; i < count; i++)
        {
            var e = table.AsSpan(i * 0x18);
            long offset = BinaryPrimitives.ReadInt64LittleEndian(e);
            long size = BinaryPrimitives.ReadInt64LittleEndian(e[8..]);
            int nameOffset = BinaryPrimitives.ReadInt32LittleEndian(e[0x10..]);
            if (offset < 0 || size < 0 || dataStart + offset + size > Data.Length || nameOffset < 0 || nameOffset >= nameTable)
                throw new ToolException($"{what} has a damaged PFS0 entry");
            var name = names[nameOffset..];
            int end = name.IndexOf((byte)0);
            Files.Add(new Entry(LocalNames.CheckEntryName(Encoding.UTF8.GetString(end >= 0 ? name[..end] : name), what), dataStart + offset, size));
        }
    }
}

internal sealed class RomFsArchive
{
    private const uint Empty = 0xFFFFFFFF;
    private const long MaxTableSize = 1L << 30;

    public sealed record Entry(string Path, long Offset, long Size);

    public DataSource Image { get; }
    public List<string> Directories { get; } = [];
    public List<Entry> Files { get; } = [];

    private RomFsArchive(DataSource image) => Image = image;

    public static RomFsArchive Open(DataSource image, string what)
    {
        var head = new byte[0x50];
        if (image.Length < head.Length)
            throw new ToolException($"{what} is too small to hold a RomFS");
        image.Read(0, head, 0, head.Length);
        long Field(int i) => BinaryPrimitives.ReadInt64LittleEndian(head.AsSpan(i * 8));
        if (Field(0) != 0x50)
            throw new ToolException($"{what} doesn't start with a RomFS header");

        var dirs = ReadTable(image, Field(3), Field(4), what);
        var files = ReadTable(image, Field(7), Field(8), what);
        long partition = Field(9);

        var archive = new RomFsArchive(image);
        var seenDirs = new HashSet<uint>();
        var seenFiles = new HashSet<uint>();
        var pending = new Stack<(uint offset, string path)>();
        pending.Push((0, ""));
        while (pending.Count > 0)
        {
            var (dir, path) = pending.Pop();
            if (!seenDirs.Add(dir))
                throw new ToolException($"{what} has a loop in its directory table");

            for (uint file = Field32(dirs, dir, 0x0C, what); file != Empty; file = Field32(files, file, 0x04, what))
            {
                if (!seenFiles.Add(file))
                    throw new ToolException($"{what} has a loop in its file table");
                string name = Name(files, file, 0x1C, 0x20, what);
                long offset = BinaryPrimitives.ReadInt64LittleEndian(Slice(files, file + 0x08L, 8, what));
                long size = BinaryPrimitives.ReadInt64LittleEndian(Slice(files, file + 0x10L, 8, what));
                if (offset < 0 || size < 0 || partition + offset + size > image.Length)
                    throw new ToolException($"{what}: file {path}{name} lies outside the RomFS");
                archive.Files.Add(new Entry(path + name, partition + offset, size));
            }

            for (uint child = Field32(dirs, dir, 0x08, what); child != Empty; child = Field32(dirs, child, 0x04, what))
            {
                string childPath = path + Name(dirs, child, 0x14, 0x18, what) + "/";
                archive.Directories.Add(childPath.TrimEnd('/'));
                pending.Push((child, childPath));
            }
        }
        return archive;
    }

    private static byte[] ReadTable(DataSource image, long offset, long size, string what)
    {
        if (offset < 0 || size < 0 || size > MaxTableSize || offset + size > image.Length)
            throw new ToolException($"{what} has a damaged RomFS header");
        var table = new byte[size];
        image.Read(offset, table, 0, table.Length);
        return table;
    }

    private static uint Field32(byte[] table, uint entry, int field, string what) =>
        BinaryPrimitives.ReadUInt32LittleEndian(Slice(table, (long)entry + field, 4, what));

    private static string Name(byte[] table, uint entry, int sizeField, int nameField, string what)
    {
        uint size = Field32(table, entry, sizeField, what);
        return LocalNames.CheckEntryName(Encoding.UTF8.GetString(Slice(table, (long)entry + nameField, size, what)), what);
    }

    private static ReadOnlySpan<byte> Slice(byte[] table, long offset, long size, string what)
    {
        if (offset < 0 || size < 0 || offset + size > table.Length)
            throw new ToolException($"{what} has a damaged RomFS table");
        return table.AsSpan((int)offset, (int)size);
    }
}

/// <summary>Names inside an NSP are untrusted: they must never be able to write outside the chosen folder.</summary>
internal static class LocalNames
{
    private static readonly HashSet<string> Reserved = new(StringComparer.OrdinalIgnoreCase)
    {
        "CON", "PRN", "AUX", "NUL",
        "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
    };

    public static StringComparer PathComparer =>
        OperatingSystem.IsLinux() ? StringComparer.Ordinal : StringComparer.OrdinalIgnoreCase;

    public static string CheckEntryName(string name, string what)
    {
        if (name.Length == 0 || name is "." or ".." || name.IndexOfAny(['/', '\\', '\0']) >= 0)
            throw new ToolException($"{what} contains an unsafe entry name: \"{name}\"");
        return name;
    }

    /// <summary>Makes one name usable as a file name here. Returns the same string when it needs no change.</summary>
    public static string ForFileSystem(string name)
    {
        if (!OperatingSystem.IsWindows())
            return name;

        var clean = new StringBuilder(name.Length);
        foreach (char c in name)
            clean.Append(c < 32 || c is '<' or '>' or ':' or '"' or '|' or '?' or '*' ? '_' : c);
        while (clean.Length > 0 && clean[^1] is '.' or ' ')
            clean[^1] = '_';

        string result = clean.ToString();
        int dot = result.IndexOf('.');
        return Reserved.Contains(dot >= 0 ? result[..dot] : result) ? "_" + result : result;
    }

    /// <summary>Turns a title name or file stem into something safe to use as a single file name.</summary>
    public static string ForOutputName(string text)
    {
        var clean = new StringBuilder(text.Length);
        foreach (char c in text)
            clean.Append(c < 32 || c is '<' or '>' or ':' or '"' or '|' or '?' or '*' or '/' or '\\' ? '_' : c);
        return clean.ToString().Trim().TrimEnd('.');
    }

    public static string Combine(string root, string relative)
    {
        string fullRoot = Path.GetFullPath(root);
        string combined = fullRoot;
        foreach (string part in relative.Split('/'))
            combined = Path.Combine(combined, ForFileSystem(part));
        string full = Path.GetFullPath(combined);
        string prefix = fullRoot.EndsWith(Path.DirectorySeparatorChar) ? fullRoot : fullRoot + Path.DirectorySeparatorChar;
        if (!full.StartsWith(prefix, StringComparison.Ordinal))
            throw new ToolException($"Refusing to write outside the output folder: {relative}");
        return full;
    }
}
