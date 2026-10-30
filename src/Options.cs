using System.Globalization;

namespace HacBrewPackLz;

internal sealed class Options
{
    /// <summary>12.0.0 is the first firmware whose NCA format has a compression layer.</summary>
    public const uint CompressionMinSystemVersion = 12u << 26;

    public string? KeysetPath;
    public List<string> Inputs = [];
    public string NspDir = "hacbrewpack_nsp";
    public bool NspDirSet;
    public string NcaDir = "hacbrewpack_nca";
    public string? TempDir;
    public string? OutputPath;
    public string? OutDir;
    public string ExefsDir = "exefs";
    public string RomfsDir = "romfs";
    public string LogoDir = "logo";
    public string ControlDir = "control";
    public string? HtmlDocDir;
    public string? LegalInfoDir;
    public bool NoRomfs;
    public bool NoLogo;
    public bool Plaintext;
    public bool KeepNcaDir;
    public bool NoSignNcaSig2;
    public bool NoPatchNacpLogo;
    public int KeyGeneration = 1;
    public byte[] KeyAreaKey = Enumerable.Repeat((byte)0x04, 16).ToArray();
    public uint SdkVersion = 0x000C1100;
    public bool SdkVersionSet;
    public uint? TitleVersion;
    public uint? RequiredSystemVersion;
    public ulong TitleId;
    public string? TitleName;
    public string? TitlePublisher;

    public bool Compress = true;
    public int Level = 9;
    public int BlockSize = 0x10000;
    public int Threads = Environment.ProcessorCount;
    public bool VerifyAfterBuild;

    public static Options Parse(string[] args)
    {
        var o = new Options();
        for (int i = 0; i < args.Length; i++)
        {
            string arg = args[i];
            string? inline = null;
            int eq = arg.IndexOf('=');
            if (arg.StartsWith("--", StringComparison.Ordinal) && eq > 0)
            {
                inline = arg[(eq + 1)..];
                arg = arg[..eq];
            }

            string Value()
            {
                if (inline is not null)
                    return inline;
                if (i + 1 >= args.Length)
                    throw new ToolException($"{arg} needs a value");
                return args[++i];
            }

            if (!arg.StartsWith('-'))
            {
                o.Inputs.Add(args[i]);
                continue;
            }

            switch (arg)
            {
                case "-k" or "--keyset": o.KeysetPath = Value(); break;
                case "--nspdir": o.NspDir = Value(); o.NspDirSet = true; break;
                case "--outdir": o.OutDir = Value(); break;
                case "--ncadir": o.NcaDir = Value(); break;
                case "--tempdir": o.TempDir = Value(); break;
                case "--backupdir": Value(); break; // accepted for compatibility: source files are never modified, so nothing needs a backup
                case "-o" or "--output": o.OutputPath = Value(); break;
                case "--exefsdir": o.ExefsDir = Value(); break;
                case "--romfsdir": o.RomfsDir = Value(); break;
                case "--logodir": o.LogoDir = Value(); break;
                case "--controldir": o.ControlDir = Value(); break;
                case "--htmldocdir": o.HtmlDocDir = Value(); break;
                case "--legalinfodir": o.LegalInfoDir = Value(); break;
                case "--noromfs": o.NoRomfs = true; break;
                case "--nologo": o.NoLogo = true; break;
                case "--plaintext": o.Plaintext = true; break;
                case "--keepncadir": o.KeepNcaDir = true; break;
                case "--nosignncasig2": o.NoSignNcaSig2 = true; break;
                case "--nopatchnacplogo": o.NoPatchNacpLogo = true; break;
                case "--keygeneration": o.KeyGeneration = ParseInt(Value(), 1, 32, arg); break;
                case "--keyareakey": o.KeyAreaKey = NcaCrypto.ParseHex(Value(), 16, arg); break;
                case "--sdkversion": o.SdkVersion = (uint)NcaCrypto.ParseHexU64(Value(), arg); o.SdkVersionSet = true; break;
                case "--titleid": o.TitleId = NcaCrypto.ParseHexU64(Value(), arg); break;
                case "--titlename": o.TitleName = Value(); break;
                case "--titlepublisher": o.TitlePublisher = Value(); break;
                case "--titleversion": o.TitleVersion = (uint)NcaCrypto.ParseHexU64(Value(), arg); break;
                case "--requiredsystemversion": o.RequiredSystemVersion = (uint)NcaCrypto.ParseHexU64(Value(), arg); break;
                case "--nocompress": o.Compress = false; break;
                case "--level": o.Level = ParseInt(Value(), Lz4Encoder.MinLevel, Lz4Encoder.MaxLevel, arg); break;
                case "--blocksize": o.BlockSize = ParseBlockSize(Value()); break;
                case "--threads": o.Threads = ParseInt(Value(), 1, 1024, arg); break;
                case "--verify": o.VerifyAfterBuild = true; break;
                default: throw new ToolException($"Unknown option {arg} (use --help)");
            }
        }

        if (o.SdkVersion is < 0x000B0000 or > 0x00FFFFFF)
            throw new ToolException($"Invalid SDK version {o.SdkVersion:X8}, the valid range is 000B0000 - 00FFFFFF");
        return o;
    }

    private static int ParseInt(string text, int min, int max, string what)
    {
        if (!int.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out int value) || value < min || value > max)
            throw new ToolException($"{what} must be a number from {min} to {max}");
        return value;
    }

    private static int ParseBlockSize(string text)
    {
        long multiplier = 1;
        if (text.EndsWith("k", StringComparison.OrdinalIgnoreCase))
        {
            multiplier = 1024;
            text = text[..^1];
        }
        long value = text.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
            ? (long)NcaCrypto.ParseHexU64(text, "--blocksize")
            : long.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out long parsed) ? parsed : -1;
        value *= multiplier;

        // A compressed entry may never exceed 64 KiB on disk, and stored blocks are the same size as their input.
        if (value is < 0x1000 or > RomFsCompressor.MaxPhysicalBlockSize || (value & (value - 1)) != 0)
            throw new ToolException("--blocksize must be a power of two from 4K to 64K");
        return (int)value;
    }

    public const string Usage = """
        Usage: hacbrewpacklz [options...]                                build an NSP from folders
               hacbrewpacklz convert [options...] <nsp or folder>...     rebuild NSPs as compressed NSPs
               hacbrewpacklz extract [options...] <nsp or folder>...     extract NSPs to folders
               hacbrewpacklz verify -k <keyset> <file.nsp> [--romfsdir <dir>] [--exefsdir <dir>]

        Builds an installable NSP like hacBrewPack, with the RomFS section of the Program NCA stored LZ4 compressed
        through the NCA compression layer. Input files and folders are never modified.

        Dropping NSP files or folders onto the program asks whether to compress or extract them. Put prod.keys beside
        the program, or use -k.

        Converting and extracting:
        Folders are searched for .nsp files, including subfolders. An update given with its base game is applied to it,
        so the result is one title: the newest update wins and a repacked title holds no ticket. DLC stays separate. An
        update without its base game can't be processed. Output goes beside the input unless you choose otherwise.

        --nspdir                 convert: set output nsp directory
        -o, --output             convert: set output nsp filepath, for a single title
        --outdir                 extract: set output directory
        --verify                 convert: check each finished NSP

        Options:
        -k, --keyset             Set keyset filepath, default looks for keys.dat, keys.txt, keys.ini and prod.keys
        -h, --help               Display usage
        -o, --output             Set output nsp filepath, overrides --nspdir
        --nspdir                 Set output nsp directory path, default path is .\hacbrewpack_nsp\
        --ncadir                 Set output nca directory path used by --keepncadir, default path is .\hacbrewpack_nca\
        --tempdir                Set directory for temporary compressed data, default is the output nsp directory
        --exefsdir               Set program exefs directory path, default path is .\exefs\
        --romfsdir               Set program romfs directory path, default path is .\romfs\
        --logodir                Set program logo directory path, default path is .\logo\
        --controldir             Set control romfs directory path, default path is .\control\
        --htmldocdir             Set HtmlDocument romfs directory path
        --legalinfodir           Set LegalInformation romfs directory path
        --noromfs                Skip creating program romfs section
        --nologo                 Skip creating program logo section
        --keygeneration          Set keygeneration for encrypting key area, default keygeneration is 1
        --keyareakey             Set key area key 2 in hex with 16 bytes length
        --sdkversion             Set SDK version in hex, default SDK version is 000C1100
        --plaintext              Skip encrypting sections and set section header block crypto type to plaintext
        --keepncadir             Also write the NCAs to the nca directory
        --nosignncasig2          Skip patching acid public key in npdm and signing nca header with acid public key
        --backupdir              Accepted for compatibility and ignored, source files are never modified

        Compression options:
        --nocompress             Store the RomFS uncompressed, like hacBrewPack
        --level                  LZ4 level from 1 (fastest) to 12 (smallest), default 9
        --blocksize              Compression block size, power of two from 4K to 64K, default 64K
        --threads                Number of compression threads, default all logical processors
        --verify                 Check the finished NSP against the source directories

        Overriding options:
        --titleid                Use specified titleid for creating ncas and patch titleid in npdm and nacp
        --titlename              Change title name in nacp for all languages, max size is 512 bytes
        --titlepublisher         Change title publisher in nacp for all languages, max size is 256 bytes
        --titleversion           Set title version in the content meta in hex,
                                 default 0, or the source's version when converting
        --requiredsystemversion  Set required system version in the content meta in hex,
                                 default 30000000 (12.0.0) when compressing, otherwise 0,
                                 or the source's if higher when converting
        --nopatchnacplogo        Skip changing logo handling to auto in NACP
        """;
}
