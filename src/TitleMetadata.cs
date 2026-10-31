using System.Buffers.Binary;
using System.Text;

namespace HacBrewPackLz;

/// <summary>main.npdm is patched in memory only: the file on disk stays as it was.</summary>
internal static class Npdm
{
    public const ulong MinTitleId = 0x0100000000000000;
    public const ulong MaxTitleId = 0x0FFFFFFFFFFFFFFF;

    public static byte[] Load(string path, ulong titleIdOverride, byte[]? acidModulus, out ulong titleId)
    {
        if (!File.Exists(path))
            throw new ToolException($"'{path}' not found, ExeFS needs a main.npdm");

        return Patch(File.ReadAllBytes(path), path, titleIdOverride, acidModulus, out titleId);
    }

    /// <summary>Patches a copy that is already in memory.</summary>
    public static byte[] Patch(byte[] npdm, string path, ulong titleIdOverride, byte[]? acidModulus, out ulong titleId)
    {
        if (npdm.Length < 0x80 || !npdm.AsSpan(0, 4).SequenceEqual("META"u8))
            throw new ToolException($"'{path}' is not a valid NPDM (bad META magic)");

        int aci0 = BinaryPrimitives.ReadInt32LittleEndian(npdm.AsSpan(0x70));
        int acid = BinaryPrimitives.ReadInt32LittleEndian(npdm.AsSpan(0x78));
        if (aci0 < 0 || aci0 + 0x18 > npdm.Length || !npdm.AsSpan(aci0, 4).SequenceEqual("ACI0"u8))
            throw new ToolException($"'{path}' is not a valid NPDM (bad ACI0 section)");
        if (acid < 0 || acid + 0x204 > npdm.Length || !npdm.AsSpan(acid + 0x200, 4).SequenceEqual("ACID"u8))
            throw new ToolException($"'{path}' is not a valid NPDM (bad ACID section)");

        titleId = titleIdOverride != 0 ? titleIdOverride : BinaryPrimitives.ReadUInt64LittleEndian(npdm.AsSpan(aci0 + 0x10));
        if (titleId < MinTitleId || titleId > MaxTitleId)
            throw new ToolException($"Invalid title id {titleId:x16}, the valid range is {MinTitleId:x16} - {MaxTitleId:x16}");
        if (titleId > 0x01FFFFFFFFFFFFFF)
            Ui.Warn($"Title id {titleId:x16} is outside the usual application range");

        if (titleIdOverride != 0)
            BinaryPrimitives.WriteUInt64LittleEndian(npdm.AsSpan(aci0 + 0x10), titleIdOverride);
        acidModulus?.CopyTo(npdm, acid + 0x100);
        return npdm;
    }

    public static ulong ReadTitleId(string path)
    {
        var npdm = File.ReadAllBytes(path);
        int aci0 = BinaryPrimitives.ReadInt32LittleEndian(npdm.AsSpan(0x70));
        return BinaryPrimitives.ReadUInt64LittleEndian(npdm.AsSpan(aci0 + 0x10));
    }
}

/// <summary>control.nacp is patched in memory only: the file on disk stays as it was.</summary>
internal static class Nacp
{
    private const int Size = 0x4000;
    private const int TitleCount = 16;
    private const int TitleEntrySize = 0x300;
    private const int NameSize = 0x200;
    private const int PublisherSize = 0x100;

    private const int PresenceGroupId = 0x3038;
    private const int AddOnContentBaseId = 0x3070;
    private const int SaveDataOwnerId = 0x3078;
    private const int LocalCommunicationId = 0x30B0;
    private const int LogoHandling = 0x30F1;

    public static byte[] Load(string path, ulong titleIdOverride, string? titleName, string? publisher, bool patchLogo)
    {
        if (!File.Exists(path))
            throw new ToolException($"'{path}' not found, the control directory needs a control.nacp");

        var nacp = File.ReadAllBytes(path);
        if (nacp.Length < Size)
            throw new ToolException($"'{path}' is too small to be a NACP ({nacp.Length} bytes)");

        bool hasName = false, hasPublisher = false;
        for (int i = 0; i < TitleCount; i++)
        {
            hasName |= nacp[i * TitleEntrySize] != 0;
            hasPublisher |= nacp[i * TitleEntrySize + NameSize] != 0;
        }
        if (titleName is null && !hasName)
            throw new ToolException("Invalid title name in control.nacp, use --titlename to set one");
        if (publisher is null && !hasPublisher)
            throw new ToolException("Invalid publisher in control.nacp, use --titlepublisher to set one");

        for (int i = 0; i < TitleCount; i++)
        {
            if (titleName is not null)
                WriteString(nacp.AsSpan(i * TitleEntrySize, NameSize), titleName);
            if (publisher is not null)
                WriteString(nacp.AsSpan(i * TitleEntrySize + NameSize, PublisherSize), publisher);
        }

        if (patchLogo)
            nacp[LogoHandling] = 0;

        if (titleIdOverride != 0)
        {
            BinaryPrimitives.WriteUInt64LittleEndian(nacp.AsSpan(PresenceGroupId), titleIdOverride);
            BinaryPrimitives.WriteUInt64LittleEndian(nacp.AsSpan(SaveDataOwnerId), titleIdOverride);
            BinaryPrimitives.WriteUInt64LittleEndian(nacp.AsSpan(AddOnContentBaseId), titleIdOverride + 0x1000);
            for (int i = 0; i < 8; i++)
                BinaryPrimitives.WriteUInt64LittleEndian(nacp.AsSpan(LocalCommunicationId + i * 8), titleIdOverride);
        }
        return nacp;
    }

    private static void WriteString(Span<byte> field, string value)
    {
        field.Clear();
        var bytes = Encoding.UTF8.GetBytes(value);
        if (bytes.Length >= field.Length)
            throw new ToolException($"'{value}' is longer than {field.Length - 1} bytes");
        bytes.CopyTo(field);
    }
}

internal sealed record ContentRecord(NcaInfo Nca, byte Type, byte IdOffset = 0);

internal sealed record ContentMetaRecord(string Id, long Size, byte Type, byte IdOffset);

/// <summary>A parsed content meta file from an existing NSP.</summary>
internal sealed class ContentMeta
{
    private const int HeaderSize = 0x20;
    private const int RecordSize = 0x38;

    public required byte[] Raw { get; init; }
    public required ulong TitleId { get; init; }
    public required uint Version { get; init; }
    public required byte Type { get; init; }
    public required int ExtendedHeaderSize { get; init; }
    public required List<ContentMetaRecord> Records { get; init; }

    /// <summary>For an update or a DLC, the title it belongs to. For a base game, its update's title ID.</summary>
    public ulong LinkedId => ExtendedHeaderSize >= 8 ? BinaryPrimitives.ReadUInt64LittleEndian(Raw.AsSpan(HeaderSize)) : 0;

    /// <summary>Only base games and updates have this field.</summary>
    public uint RequiredSystemVersion =>
        Type is Cnmt.MetaApplication or Cnmt.MetaPatch && ExtendedHeaderSize >= 0xC
            ? BinaryPrimitives.ReadUInt32LittleEndian(Raw.AsSpan(HeaderSize + 8))
            : 0;

    public static ContentMeta Parse(byte[] raw, string what)
    {
        if (raw.Length < HeaderSize)
            throw new ToolException($"{what} has a damaged content meta");
        var r = raw.AsSpan();
        int extended = BinaryPrimitives.ReadUInt16LittleEndian(r[0x0E..]);
        int count = BinaryPrimitives.ReadUInt16LittleEndian(r[0x10..]);
        if (HeaderSize + extended + count * (long)RecordSize > raw.Length)
            throw new ToolException($"{what} has a damaged content meta");

        var records = new List<ContentMetaRecord>(count);
        for (int i = 0; i < count; i++)
        {
            var e = r.Slice(HeaderSize + extended + i * RecordSize, RecordSize);
            long size = 0;
            for (int b = 4; b >= 0; b--)
                size = (size << 8) | e[0x30 + b];
            records.Add(new ContentMetaRecord(Convert.ToHexString(e.Slice(0x20, 0x10)).ToLowerInvariant(), size, e[0x36], e[0x37]));
        }

        return new ContentMeta
        {
            Raw = raw,
            TitleId = BinaryPrimitives.ReadUInt64LittleEndian(r),
            Version = BinaryPrimitives.ReadUInt32LittleEndian(r[8..]),
            Type = r[0x0C],
            ExtendedHeaderSize = extended,
            Records = records,
        };
    }

    public int RebuiltSize(int recordCount) => HeaderSize + ExtendedHeaderSize + recordCount * RecordSize + 0x20;

    /// <summary>A copy of this content meta with a new version and new content records.</summary>
    public byte[] Rebuild(uint version, uint? requiredSystemVersion, IReadOnlyList<ContentRecord> records)
    {
        int prefix = HeaderSize + ExtendedHeaderSize;
        var cnmt = new byte[RebuiltSize(records.Count)];
        var c = cnmt.AsSpan();
        Raw.AsSpan(0, prefix).CopyTo(c);
        BinaryPrimitives.WriteUInt32LittleEndian(c[8..], version);
        BinaryPrimitives.WriteUInt16LittleEndian(c[0x10..], (ushort)records.Count);
        BinaryPrimitives.WriteUInt16LittleEndian(c[0x12..], 0);
        if (requiredSystemVersion is { } required && Type is Cnmt.MetaApplication or Cnmt.MetaPatch && ExtendedHeaderSize >= 0xC)
            BinaryPrimitives.WriteUInt32LittleEndian(c[(HeaderSize + 8)..], required);
        Cnmt.WriteRecords(c[prefix..], records);
        return cnmt;
    }
}

internal static class Cnmt
{
    public const byte ContentTypeMeta = 0;
    public const byte ContentTypeProgram = 1;
    public const byte ContentTypeData = 2;
    public const byte ContentTypeControl = 3;
    public const byte ContentTypeHtmlDocument = 4;
    public const byte ContentTypeLegalInformation = 5;
    public const byte ContentTypeDeltaFragment = 6;

    public const byte MetaApplication = 0x80;
    public const byte MetaPatch = 0x81;
    public const byte MetaAddOnContent = 0x82;

    public static string FileName(ulong titleId) => $"Application_{titleId:x16}.cnmt";

    public static string FileName(ulong titleId, byte metaType) => metaType switch
    {
        MetaAddOnContent => $"AddOnContent_{titleId:x16}.cnmt",
        MetaPatch => $"Patch_{titleId:x16}.cnmt",
        _ => FileName(titleId),
    };

    public static void WriteRecords(Span<byte> destination, IReadOnlyList<ContentRecord> records)
    {
        for (int i = 0; i < records.Count; i++)
        {
            var r = destination[(i * 0x38)..];
            records[i].Nca.Hash.CopyTo(r);
            records[i].Nca.Hash.AsSpan(0, 16).CopyTo(r[0x20..]);
            long size = records[i].Nca.Size;
            for (int b = 0; b < 6; b++)
                r[0x30 + b] = (byte)(size >> (8 * b));
            r[0x36] = records[i].Type;
            r[0x37] = records[i].IdOffset;
        }
    }

    public static int BuiltSize(int recordCount) => 0x20 + 0x10 + recordCount * 0x38 + 0x20;

    public static byte[] Build(ulong titleId, uint titleVersion, uint requiredSystemVersion, IReadOnlyList<ContentRecord> records)
    {
        var cnmt = new byte[BuiltSize(records.Count)];
        var c = cnmt.AsSpan();
        BinaryPrimitives.WriteUInt64LittleEndian(c, titleId);
        BinaryPrimitives.WriteUInt32LittleEndian(c[8..], titleVersion);
        c[0x0C] = 0x80;
        BinaryPrimitives.WriteUInt16LittleEndian(c[0x0E..], 0x10);
        BinaryPrimitives.WriteUInt16LittleEndian(c[0x10..], (ushort)records.Count);

        BinaryPrimitives.WriteUInt64LittleEndian(c[0x20..], titleId + 0x800);
        BinaryPrimitives.WriteUInt32LittleEndian(c[0x28..], requiredSystemVersion);

        WriteRecords(c[0x30..], records);
        return cnmt;
    }
}
