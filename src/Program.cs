namespace HacBrewPackLz;

internal static class Program
{
    private static readonly string[] DefaultKeyNames = ["keys.dat", "keys.txt", "keys.ini", "prod.keys"];

    private static int Main(string[] args)
    {
        Console.WriteLine("hacBrewPackLZ v1.0.0");
        try
        {
            if (args.Length > 0 && args[0] == "verify")
                return Verifier.Run(args[1..]);
            if (args.Contains("-h") || args.Contains("--help"))
            {
                Console.WriteLine(Options.Usage);
                return 0;
            }

            var options = Options.Parse(args);
            var keyset = Keyset.Load(FindKeyset(options.KeysetPath));
            int result = new Builder(options, keyset).Run();
            if (result == 0 && options.VerifyAfterBuild)
                result = Verifier.RunAfterBuild(options, keyset);
            return result;
        }
        catch (ToolException e)
        {
            Console.Error.WriteLine($"Error: {e.Message}");
            return 1;
        }
        catch (IOException e)
        {
            Console.Error.WriteLine($"Error: {e.Message}");
            return 1;
        }
        catch (UnauthorizedAccessException e)
        {
            Console.Error.WriteLine($"Error: {e.Message}");
            return 1;
        }
    }

    public static string FindKeyset(string? path)
    {
        if (path is not null)
        {
            if (!File.Exists(path))
                throw new ToolException($"Keyset file '{path}' not found");
            return path;
        }

        string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        var candidates = DefaultKeyNames.Select(name => Path.GetFullPath(name))
            .Concat(DefaultKeyNames.Select(name => Path.Combine(AppContext.BaseDirectory, name)))
            .Append(Path.Combine(home, ".switch", "prod.keys"));
        foreach (var candidate in candidates)
        {
            if (File.Exists(candidate))
                return candidate;
        }
        throw new ToolException("No keyset file found, use -k or --keyset to specify one");
    }
}
