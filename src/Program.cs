using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

namespace HacBrewPackLz;

internal static class Program
{
    private static readonly string[] DefaultKeyNames = ["keys.dat", "keys.txt", "keys.ini", "prod.keys"];

    private static int Main(string[] args)
    {
        // Started by dropping files on it or double clicking: the window would vanish before anyone could read it.
        bool ownsWindow = OwnsConsoleWindow();
        if (!Console.IsOutputRedirected)
            Console.OutputEncoding = Encoding.UTF8;
        Console.WriteLine("hacBrewPackLZ v1.1.0");

        int result = 1;
        try
        {
            result = Run(args, ownsWindow);
        }
        catch (ToolException e)
        {
            Console.Error.WriteLine($"Error: {e.Message}");
        }
        catch (IOException e)
        {
            Console.Error.WriteLine($"Error: {e.Message}");
        }
        catch (UnauthorizedAccessException e)
        {
            Console.Error.WriteLine($"Error: {e.Message}");
        }
        catch (CryptographicException e)
        {
            Console.Error.WriteLine($"Error: {e.Message}");
        }

        if (ownsWindow && !Console.IsInputRedirected)
        {
            Console.WriteLine();
            Console.Write("Press Enter to close this window");
            Console.ReadLine();
        }
        return result;
    }

    private static int Run(string[] args, bool ownsWindow)
    {
        if (args.Length > 0 && args[0] == "verify")
            return Verifier.Run(args[1..]);
        if (args.Contains("-h") || args.Contains("--help") || (args.Length == 0 && ownsWindow))
        {
            Console.WriteLine(Options.Usage);
            return 0;
        }

        var mode = BatchMode.Ask;
        if (args.Length > 0 && args[0] == "convert")
        {
            mode = BatchMode.Convert;
            args = args[1..];
        }
        else if (args.Length > 0 && args[0] == "extract")
        {
            mode = BatchMode.Extract;
            args = args[1..];
        }
        bool isBatch = mode != BatchMode.Ask;

        var options = Options.Parse(args);
        var keyset = Keyset.Load(FindKeyset(options.KeysetPath));
        if (isBatch || options.Inputs.Count > 0)
            return Batch.Run(options, keyset, mode);

        int result = new Builder(options, keyset).Run();
        if (result == 0 && options.VerifyAfterBuild)
            result = Verifier.RunAfterBuild(options, keyset);
        return result;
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
        throw new ToolException("No keyset file found. Put prod.keys beside this program, or use -k to point at one");
    }

    private static bool OwnsConsoleWindow()
    {
        if (!OperatingSystem.IsWindows())
            return false;
        var processes = new uint[2];
        return GetConsoleProcessList(processes, (uint)processes.Length) == 1;
    }

    [DllImport("kernel32.dll")]
    private static extern uint GetConsoleProcessList([Out] uint[] processList, uint processCount);
}
