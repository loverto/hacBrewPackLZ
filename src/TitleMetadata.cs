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

        var npdm = File.ReadAllBytes(path);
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
            Console.WriteLine($"Warning: title id {titleId:x16} is outside the usual application range");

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

internal sealed record ContentRecord(NcaInfo Nca, byte Type);

internal static class Cnmt
{
    public const byte ContentTypeProgram = 1;
    public const byte ContentTypeControl = 3;
    public const byte ContentTypeHtmlDocument = 4;
    public const byte ContentTypeLegalInformation = 5;

    public static string FileName(ulong titleId) => $"Application_{titleId:x16}.cnmt";

    public static byte[] Build(ulong titleId, uint titleVersion, uint requiredSystemVersion, IReadOnlyList<ContentRecord> records)
    {
        var cnmt = new byte[0x20 + 0x10 + records.Count * 0x38 + 0x20];
        var c = cnmt.AsSpan();
        BinaryPrimitives.WriteUInt64LittleEndian(c, titleId);
        BinaryPrimitives.WriteUInt32LittleEndian(c[8..], titleVersion);
        c[0x0C] = 0x80;
        BinaryPrimitives.WriteUInt16LittleEndian(c[0x0E..], 0x10);
        BinaryPrimitives.WriteUInt16LittleEndian(c[0x10..], (ushort)records.Count);

        BinaryPrimitives.WriteUInt64LittleEndian(c[0x20..], titleId + 0x800);
        BinaryPrimitives.WriteUInt32LittleEndian(c[0x28..], requiredSystemVersion);

        for (int i = 0; i < records.Count; i++)
        {
            var r = c[(0x30 + i * 0x38)..];
            records[i].Nca.Hash.CopyTo(r);
            records[i].Nca.Hash.AsSpan(0, 16).CopyTo(r[0x20..]);
            long size = records[i].Nca.Size;
            for (int b = 0; b < 6; b++)
                r[0x30 + b] = (byte)(size >> (8 * b));
            r[0x36] = records[i].Type;
        }
        return cnmt;
    }
}
