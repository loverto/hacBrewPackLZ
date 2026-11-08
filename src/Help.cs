using System.Text;

namespace HacBrewPackLz;

/// <summary>
/// A few lines on what people most often need to know, each with where to read the rest, what to try next when something fails,
/// and a report of what happened that can be sent to someone without any keys in it. The Switch app has the same, in app_help.cpp.
/// </summary>
internal static class Help
{
    public const string Page = "https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/blob/main/docs/help.md";
    public const string NewIssue = "https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/issues/new";
    public const string ReportFileName = "hacBrewPackLZ report.txt";

    public sealed record Topic(string Title, string Text, string Anchor)
    {
        public string Url => $"{Page}#{Anchor}";
    }

    /// <summary>The same topics as docs/help.md, which says more.</summary>
    public static readonly Topic[] Topics =
    [
        new("A game won't start",
            "Compressed games need firmware 12.0.0 or newer on the Switch, and sigpatches. Without them, the console says the game is damaged or asks for a system update.\n\n" +
            "An official update installed over a compressed game stops it starting, as an update only fits the original game it was made for. The Switch app makes it part of the game, which is on Installed games there, to do. Or remove the update, and give it to this app along with the compressed game.\n\n" +
            "If it's neither, report the problem, with the game and the error code.",
            "a-game-wont-start"),
        new("Updating a compressed game",
            "An update has to be made part of a compressed game, which this app does. Add the compressed game and the new update here together and compress them, and they come out as one compressed game. On the Switch, the Switch app makes an update part of the installed game, whether it was installed the usual way or sent to it. The original game isn't needed, except for some games compressed before version 1.5, and for games their developer compressed, such as many newer ones. It says so when it is.\n\n" +
            "To stop the console updating games by itself, turn off Auto-Update Software in its System Settings, under System.",
            "updating-a-game"),
        new("A key is missing",
            "\"Not in the keyset\" means your keys are older than the game. Update the Switch's firmware, run Lockpick_RCM again, and use the new prod.keys.",
            "missing-keys"),
        new("A ticket is missing",
            "\"Needs a title key\" or \"personalized ticket\" means the game's ticket isn't in the file. Use a copy of the game that has its ticket, which most dumping tools can include.",
            "missing-tickets"),
        new("Why some games barely shrink",
            "Many newer games are already packed tightly, or keep most of their data where compression doesn't reach. Analyze works out each game's saving before anything's done, and games under the minimum saving, in the options, are left unticked.",
            "games-that-barely-shrink"),
        new("Sending games to the Switch",
            "Use Send to Switch, and open hacBrewPackLZ on the Switch, on the same Wi-Fi. The games come up on its Game files: tick them and press X. From Windows, a USB cable works too, with the WinUSB driver from Zadig.",
            "sending-games-to-the-switch"),
        new("Where things are",
            "Compressed games go beside the originals, ending in [LZ4].nsp, unless the options say somewhere else. A report goes on the desktop, or is shared on Android.",
            "where-things-are"),
    ];

    /// <summary>What's worth trying next, after a failure people can do something about. Just the failure, otherwise.</summary>
    public static string WithNextStep(string failure)
    {
        bool Has(string text) => failure.Contains(text, StringComparison.Ordinal);
        string? next =
            Has("isn't a readable NCA3") || Has("header_key") ? "Your keys may not be your console's, or may be damaged: dump them again with Lockpick_RCM."
            : Has("not in the keyset") || Has("not in your keys") ? "Update the Switch's firmware, then dump your keys again with Lockpick_RCM."
            : Has("needs a title key") || Has("personalized ticket") ? "Use a copy of the game that has its ticket."
            : Has("doesn't belong to this base game") ? "If the game was compressed with an earlier update in it, give that update's file too, or the original game."
            : Has("BKTR") || Has("damaged") || Has("doesn't match") || Has("lies outside the file") || Has("cut short")
                ? "Dump or download it again, and check that an update is for this game's version."
            : Has("enough free memory") ? "Close other programs and try again."
            : Has("Something unexpected went wrong") ? "Please report it, with Report a problem."
            : null;
        return next is null || Has(next) ? failure : $"{failure.TrimEnd('.', ' ')}. {next}";
    }

    /// <summary>Every key's value taken out, whatever the case it's in. Nothing here writes keys down, but a report goes to someone
    /// else, so it's made sure of. The user's own folder is shortened too, as it holds their name.</summary>
    public static string Clean(string text, Keyset? keyset)
    {
        if (keyset is not null)
        {
            var secrets = keyset.Secrets().ToHashSet(StringComparer.OrdinalIgnoreCase);
            var lengths = secrets.Select(s => s.Length).Distinct().OrderBy(l => l).ToArray();
            var output = new StringBuilder(text.Length);
            int i = 0;
            while (i < text.Length)
            {
                if (!Uri.IsHexDigit(text[i]))
                {
                    output.Append(text[i++]);
                    continue;
                }
                int end = i;
                while (end < text.Length && Uri.IsHexDigit(text[end]))
                    end++;
                string run = text[i..end];
                bool secret = lengths.Any(length => Enumerable.Range(0, Math.Max(run.Length - length + 1, 0)).Any(at => secrets.Contains(run.Substring(at, length))));
                output.Append(secret ? "[key left out]" : run);
                i = end;
            }
            text = output.ToString();
        }
        string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        return home.Length > 3 ? text.Replace(home, "~", StringComparison.OrdinalIgnoreCase) : text;
    }

    /// <summary>Somewhere else for reports to go, for testing, so that a test leaves the desktop alone.</summary>
    private const string FolderVariable = "HACBREWPACKLZ_REPORT_FOLDER";

    /// <summary>Saved where people will find it: on the desktop, or in their own folder when there isn't one.</summary>
    public static string SaveReport(string text)
    {
        string folder = Environment.GetEnvironmentVariable(FolderVariable) ?? Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
        if (folder.Length == 0 || !Directory.Exists(folder))
            folder = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        string path = Path.Combine(folder, ReportFileName);
        File.WriteAllText(path, text);
        return path;
    }

    /// <summary>Shown in the file manager, other than in a test, which would leave a window open on someone's screen.</summary>
    public static void ShowReport(string path)
    {
        if (Environment.GetEnvironmentVariable(FolderVariable) is null)
            Explorer.Show(path);
    }
}
