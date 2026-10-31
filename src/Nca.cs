using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;

namespace HacBrewPackLz;

internal enum NcaContentType : byte
{
    Program = 0,
    Meta = 1,
    Control = 2,
    Manual = 3,
    Data = 4,
    PublicData = 5,
}

internal sealed class NcaSection
{
    public required byte[] FsHeader { get; init; }
    public required DataSource Data { get; init; }
    public required bool Encrypted { get; init; }
    public ulong UpperIv { get; init; }
}

internal sealed record NcaInfo(byte[] Hash, long Size)
{
    public string Id => Convert.ToHexString(Hash, 0, 16).ToLowerInvariant();
}

/// <summary>Section contents and FS headers for the two filesystem layouts an NCA can hold.</summary>
internal static class NcaSections
{
    private const byte EncryptionNone = 1;
    private const byte EncryptionAesCtr = 3;

    public const int ExefsHashBlockSize = 0x10000;
    public const int LogoHashBlockSize = 0x1000;
    public const int MetaHashBlockSize = 0x1000;

    private const int Pfs0Alignment = 0x200;

    public static long Pfs0SectionSize(long pfs0Size, int hashBlockSize)
    {
        long table = (pfs0Size + hashBlockSize - 1) / hashBlockSize * 0x20;
        return Pfs0DataOffset(table) + pfs0Size;
    }

    public static long RomFsSectionSize(long imageSize)
    {
        long data = imageSize + IvfcBuilder.PadSize(imageSize);
        return IvfcBuilder.HashLevelsSize(data) + data;
    }

    /// <param name="storedSize">The compressed blocks and raw runs, before the table.</param>
    public static long CompressedRomFsSectionSize(long storedSize, int tableEntries)
    {
        long aligned = (storedSize + IvfcBuilder.BlockSize - 1) & ~(IvfcBuilder.BlockSize - 1L);
        long data = aligned + BucketTree.NodeStorageSize(tableEntries) + BucketTree.EntryStorageSize(tableEntries);
        return IvfcBuilder.HashLevelsSize(data) + data;
    }

    /// <summary>hacBrewPack always pads the table, by a whole 0x200 when it is already aligned.</summary>
    private static long Pfs0DataOffset(long tableSize) => tableSize + (Pfs0Alignment - tableSize % Pfs0Alignment);

    /// <summary>PFS0 section: a SHA-256 table over the partition, then the partition itself.</summary>
    public static NcaSection Pfs0(DataSource pfs0, int hashBlockSize, bool encrypted)
    {
        long blocks = (pfs0.Length + hashBlockSize - 1) / hashBlockSize;
        var table = new byte[blocks * 0x20];
        var buffer = new byte[hashBlockSize];
        for (long i = 0; i < blocks; i++)
        {
            int n = (int)Math.Min(hashBlockSize, pfs0.Length - i * hashBlockSize);
            pfs0.Read(i * hashBlockSize, buffer, 0, n);
            SHA256.HashData(buffer.AsSpan(0, n), table.AsSpan((int)(i * 0x20)));
        }
        pfs0.Release();

        long pfs0Offset = Pfs0DataOffset(table.Length);

        var header = NewFsHeader(fsType: 1, hashType: 2, encrypted);
        var h = header.AsSpan();
        SHA256.HashData(table, h[0x08..]);
        BinaryPrimitives.WriteInt32LittleEndian(h[0x28..], hashBlockSize);
        BinaryPrimitives.WriteInt32LittleEndian(h[0x2C..], 2);
        BinaryPrimitives.WriteInt64LittleEndian(h[0x38..], table.Length);
        BinaryPrimitives.WriteInt64LittleEndian(h[0x40..], pfs0Offset);
        BinaryPrimitives.WriteInt64LittleEndian(h[0x48..], pfs0.Length);

        var data = new ConcatSource()
            .Add(new BytesSource(table))
            .Add(new ZeroSource(pfs0Offset - table.Length))
            .Add(pfs0);
        return new NcaSection { FsHeader = header, Data = data, Encrypted = encrypted };
    }

    /// <summary>Plain RomFS section, the layout hacBrewPack writes.</summary>
    public static NcaSection RomFs(DataSource image, bool encrypted, ProgressReporter? progress)
    {
        var ivfc = new IvfcBuilder();
        var buffer = new byte[IvfcBuilder.BlockSize * 512];
        long padding = IvfcBuilder.PadSize(image.Length);
        long total = image.Length + padding;
        for (long position = 0; position < total;)
        {
            int n = (int)Math.Min(total - position, buffer.Length);
            int fromImage = (int)Math.Min(n, Math.Max(image.Length - position, 0));
            image.Read(position, buffer, 0, fromImage);
            Array.Clear(buffer, fromImage, n - fromImage);
            ivfc.Add(buffer, 0, n);
            position += n;
            progress?.Report(Math.Min(position, image.Length), position);
        }
        image.Release();

        var result = ivfc.Finish(image.Length);
        var data = new ConcatSource()
            .Add(new BytesSource(result.HashLevels))
            .Add(image)
            .Add(new ZeroSource(padding));
        return new NcaSection { FsHeader = IntegrityHeader(result, encrypted, null), Data = data, Encrypted = encrypted };
    }

    /// <summary>
    /// RomFS behind the compression layer. Layer order on read is AES-CTR, then IVFC, then decompression, so the
    /// hash tree covers the compressed bytes and the BKTR table, which sit together in the IVFC data level.
    /// </summary>
    public static NcaSection CompressedRomFs(CompressedData compressed, DataSource payload, bool encrypted)
    {
        var data = new ConcatSource()
            .Add(new BytesSource(compressed.Ivfc.HashLevels))
            .Add(payload);
        return new NcaSection
        {
            FsHeader = IntegrityHeader(compressed.Ivfc, encrypted, compressed),
            Data = data,
            Encrypted = encrypted,
        };
    }

    private static byte[] IntegrityHeader(IvfcResult ivfc, bool encrypted, CompressedData? compressed)
    {
        var header = NewFsHeader(fsType: 0, hashType: 3, encrypted);
        var h = header.AsSpan();
        "IVFC"u8.CopyTo(h[0x08..]);
        BinaryPrimitives.WriteUInt32LittleEndian(h[0x0C..], 0x20000);
        BinaryPrimitives.WriteUInt32LittleEndian(h[0x10..], 0x20);
        BinaryPrimitives.WriteUInt32LittleEndian(h[0x14..], 7);
        for (int i = 0; i < 6; i++)
        {
            var level = h[(0x18 + i * 0x18)..];
            BinaryPrimitives.WriteInt64LittleEndian(level, ivfc.LevelOffsets[i]);
            BinaryPrimitives.WriteInt64LittleEndian(level[8..], ivfc.LevelSizes[i]);
            BinaryPrimitives.WriteInt32LittleEndian(level[0x10..], IvfcBuilder.BlockOrder);
        }
        ivfc.MasterHash.CopyTo(h[0xC8..]);

        if (compressed is not null)
        {
            var info = h[0x178..];
            BinaryPrimitives.WriteInt64LittleEndian(info, compressed.TableOffset);
            BinaryPrimitives.WriteInt64LittleEndian(info[8..], compressed.TableSize);
            BucketTree.WriteHeader(info[0x10..], compressed.EntryCount);
        }
        return header;
    }

    private static byte[] NewFsHeader(byte fsType, byte hashType, bool encrypted)
    {
        var header = new byte[0x200];
        header[0] = 2;
        header[2] = fsType;
        header[3] = hashType;
        header[4] = encrypted ? EncryptionAesCtr : EncryptionNone;
        return header;
    }
}

internal static class Pfs0Builder
{
    public static ConcatSource Build(IEnumerable<(string name, DataSource data)> files)
    {
        var list = files.ToList();
        using var strings = new MemoryStream();
        var offsets = new int[list.Count];
        for (int i = 0; i < list.Count; i++)
        {
            offsets[i] = (int)strings.Position;
            strings.Write(Encoding.UTF8.GetBytes(list[i].name));
            strings.WriteByte(0);
        }
        int tableSize = (int)((strings.Length + 0x1F) & ~0x1FL);

        var header = new byte[0x10 + list.Count * 0x18 + tableSize];
        var h = header.AsSpan();
        "PFS0"u8.CopyTo(h);
        BinaryPrimitives.WriteInt32LittleEndian(h[4..], list.Count);
        BinaryPrimitives.WriteInt32LittleEndian(h[8..], tableSize);
        long offset = 0;
        for (int i = 0; i < list.Count; i++)
        {
            var e = h[(0x10 + i * 0x18)..];
            BinaryPrimitives.WriteInt64LittleEndian(e, offset);
            BinaryPrimitives.WriteInt64LittleEndian(e[8..], list[i].data.Length);
            BinaryPrimitives.WriteInt32LittleEndian(e[0x10..], offsets[i]);
            offset += list[i].data.Length;
        }
        strings.ToArray().CopyTo(h[(0x10 + list.Count * 0x18)..]);

        var result = new ConcatSource().Add(new BytesSource(header));
        foreach (var (_, data) in list)
            result.Add(data);
        return result;
    }
}

internal sealed class NcaWriter(byte[] headerKey, byte[] keyAreaEncryptionKey, byte[] sectionKey, int keyGeneration, uint sdkVersion)
{
    public const int HeaderRegionSize = 0xC00;

    private const int SectorSize = 0x200;
    private const int ChunkSize = 1 << 20;

    public static long AlignToSector(long size) => Align(size, SectorSize);

    /// <summary>Encrypts and streams one NCA to <paramref name="output"/> and returns its SHA-256 and size.</summary>
    public NcaInfo Write(Stream output, NcaContentType contentType, ulong titleId, NcaSection?[] sections, RSA? signer, ProgressReporter? progress,
        int contentIndex = 0, uint? sdkOverride = null)
    {
        var header = new byte[HeaderRegionSize];
        var h = header.AsSpan();
        "NCA3"u8.CopyTo(h[0x200..]);
        h[0x205] = (byte)contentType;
        if (keyGeneration >= 2)
            h[0x206] = 2;
        if (keyGeneration >= 3)
            h[0x220] = (byte)keyGeneration;
        BinaryPrimitives.WriteUInt64LittleEndian(h[0x210..], titleId);
        BinaryPrimitives.WriteInt32LittleEndian(h[0x218..], contentIndex);
        BinaryPrimitives.WriteUInt32LittleEndian(h[0x21C..], sdkOverride ?? sdkVersion);

        long position = HeaderRegionSize;
        var sizes = new long[sections.Length];
        for (int i = 0; i < sections.Length; i++)
        {
            if (sections[i] is not { } section)
                continue;
            sizes[i] = Align(section.Data.Length, SectorSize);
            var entry = h[(0x240 + i * 0x10)..];
            BinaryPrimitives.WriteUInt32LittleEndian(entry, checked((uint)(position / SectorSize)));
            BinaryPrimitives.WriteUInt32LittleEndian(entry[4..], checked((uint)((position + sizes[i]) / SectorSize)));
            BinaryPrimitives.WriteUInt32LittleEndian(entry[8..], 1);
            SHA256.HashData(section.FsHeader, h[(0x280 + i * 0x20)..]);
            section.FsHeader.CopyTo(h[(0x400 + i * SectorSize)..]);
            position += sizes[i];
        }
        BinaryPrimitives.WriteInt64LittleEndian(h[0x208..], position);

        var keyArea = new byte[0x40];
        sectionKey.CopyTo(keyArea, 0x20);
        NcaCrypto.EcbEncrypt(keyAreaEncryptionKey, keyArea).CopyTo(h[0x300..]);

        if (signer is not null)
        {
            var signature = signer.SignData(header, 0x200, 0x200, HashAlgorithmName.SHA256, RSASignaturePadding.Pss);
            signature.CopyTo(h[0x100..]);
        }

        NcaCrypto.XtsTransform(headerKey, header, HeaderRegionSize, encrypt: true);

        using var sha = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        output.Write(header);
        sha.AppendData(header);

        var buffer = new byte[ChunkSize];
        long fileOffset = HeaderRegionSize;
        long written = 0;
        for (int i = 0; i < sections.Length; i++)
        {
            if (sections[i] is not { } section)
                continue;
            using var ctr = section.Encrypted ? new AesCtrTransform(sectionKey, section.UpperIv) : null;
            for (long done = 0; done < sizes[i];)
            {
                int n = (int)Math.Min(ChunkSize, sizes[i] - done);
                int fromData = (int)Math.Min(n, Math.Max(section.Data.Length - done, 0));
                section.Data.Read(done, buffer, 0, fromData);
                Array.Clear(buffer, fromData, n - fromData);
                ctr?.Transform(buffer, 0, n, fileOffset);
                sha.AppendData(buffer, 0, n);
                output.Write(buffer, 0, n);
                done += n;
                fileOffset += n;
                written += n;
                progress?.Report(written, written);
            }
            section.Data.Release();
        }

        return new NcaInfo(sha.GetHashAndReset(), position);
    }

    private static long Align(long value, long alignment) => (value + alignment - 1) & ~(alignment - 1);
}
