namespace HacBrewPackLz;

internal enum Tone
{
    Normal,
    Quiet,
    Good,
    Warn,
    Bad,
}

/// <summary>What the line along the bottom says, in the same words as the Windows GUI, and how far along the job is.</summary>
internal static class Status
{
    public static (string first, string second, double? fraction) Of(SessionSnapshot s, Settings settings)
    {
        var (first, _, second) = Describe(s, settings);
        return (first, second, Fraction(s));
    }

    public static double? Fraction(SessionSnapshot s)
    {
        if (s.Activity == SessionActivity.Sending)
        {
            if (s.Send is { Reading: { } file } send && send.Files.TryGetValue(file, out var sent) && sent.length > 0)
                return (double)sent.read / sent.length;
            return null;
        }
        if (s.Activity is SessionActivity.Compressing or SessionActivity.Extracting or SessionActivity.Verifying or SessionActivity.Analyzing
            && s.Progress is { Total: > 0 } progress)
            return (double)progress.Done / progress.Total;
        return null;
    }

    public static string Percent(long before, long after)
    {
        if (before <= 0)
            return "";
        double saved = (before - after) * 100.0 / before;
        return saved >= 0 ? $"{saved:0}%" : $"+{-saved:0}%";
    }

    public static (string first, Tone tone, string second) Describe(SessionSnapshot s, Settings settings)
    {
        bool repack = settings.Get("--nocompress") == "1";
        if (s.Activity == SessionActivity.Reading)
            return (s.ReadingText + "…", Tone.Quiet, "");

        if (s.Activity == SessionActivity.Sending)
            return Sending(s);

        if (s.IsBusy)
        {
            string name = s.Activity switch
            {
                SessionActivity.Analyzing => "Analyzing",
                SessionActivity.Compressing => repack ? "Repacking" : "Compressing",
                SessionActivity.Extracting => "Extracting",
                _ => "Checking",
            };
            string first = s.CurrentCount > 0 ? $"{name} {s.CurrentIndex} of {s.CurrentCount}: {s.CurrentTitle}" : name + "…";
            string second = "";
            if (s.Progress is { } progress)
            {
                var parts = new List<string> { progress.Label };
                if (progress.ShowSizes)
                    parts.Add($"{ProgressReporter.Format(progress.Done)} of {ProgressReporter.Format(progress.Total)}");
                if (progress.ShowSizes && progress.BytesPerSecond > 0)
                    parts.Add($"{progress.BytesPerSecond / 1048576:0} MB/s");
                if (Terminal.TimeLeft(progress) is { Length: > 0 } left)
                    parts.Add(left);
                second = string.Join("  ·  ", parts);
            }
            return (first, Tone.Normal, second);
        }

        // A newer version has a banner of its own, and how checking went is said in Options, so this is only about the games.
        // Where they're saved is a setting, said in Options, until a job has saved something.
        string output = settings.Get("--nspdir") is { Length: > 0 } folder ? $"Saves to {Storage.Friendly(folder)}" : "Saves beside the source files";
        if (s.Summary is not null)
        {
            var tone = s.SummaryLevel switch { UiLevel.Success => Tone.Good, UiLevel.Warning => Tone.Warn, _ => Tone.Bad };
            return (s.Summary, tone, s.LastOutput is { } last ? $"The new files are in {Storage.Friendly(Path.GetDirectoryName(last) ?? last)}" : output);
        }

        // Everything ticked is already compressed, so what's left is putting it on the Switch, which the big button then offers.
        if (!s.Rows.Any(r => r.LeftToCompress(!repack)) && s.Rows.Any(r => r.Selected && (r.IsDone(BatchMode.Convert) || r.IsCompressed)))
            return ("Ready for the Switch", Tone.Normal, "Send to Switch shares the games over Wi-Fi, for the Switch to install.");
        if (s.Rows.Length > 0 && !s.Rows.Any(r => r.Selected))
            return ("Nothing is ticked", Tone.Normal, "Tick the games you want to work on.");

        var known = s.Rows.Where(r => r.Selected && r.Estimate is not null).ToList();
        if (known.Count > 0)
        {
            long before = known.Sum(r => r.InputBytes);
            long after = known.Sum(r => r.Estimate!.OutputBytes);
            long margin = (long)Math.Sqrt(known.Sum(r => (double)r.Estimate!.MarginBytes * r.Estimate.MarginBytes));
            string scope = known.Count == s.Rows.Length ? "" : $" for {known.Count} of {s.Rows.Length} games";
            string change = after <= before ? $"{Percent(before, after)} smaller" : $"{Percent(before, after).TrimStart('+')} larger";
            string about = margin > 0 ? "about " : "";
            string estimate = margin > 0 ? $"Give or take {ProgressReporter.Format(margin)}. " : "";
            return ($"{ProgressReporter.Format(before)} to {about}{ProgressReporter.Format(after)}, {change}{scope}", Tone.Normal, $"{estimate}Nothing has been written yet.");
        }

        return s.Rows.Length > 0
            ? (s.Rows.Count(r => r.Selected) is var ticked && ticked < s.Rows.Length
                ? $"{ticked} of {s.Rows.Length} games ticked, {ProgressReporter.Format(s.Rows.Where(r => r.Selected).Sum(r => r.InputBytes))}"
                : $"{s.Rows.Length} game{(s.Rows.Length == 1 ? "" : "s")}, {ProgressReporter.Format(s.Rows.Sum(r => r.InputBytes))}", Tone.Normal,
                "Analyze shows how small they'd get, without writing anything.")
            : ("", Tone.Normal, output + ".");
    }

    /// <summary>Whether the Switch is there yet, how to get it there, and what it's reading. Phones share over Wi-Fi only.</summary>
    private static (string, Tone, string) Sending(SessionSnapshot s)
    {
        if (s.Send is not { } send)
            return ("Getting ready to send to the Switch…", Tone.Normal, "");
        int compressed = s.Rows.Count(r => r.IsCompressed);
        string sharing = $"Sharing {s.Rows.Length} {(s.Rows.Length == 1 ? "game" : "games")}{(compressed > 0 ? $", {compressed} already compressed" : "")}";
        if (send.Connected.Length == 0)
        {
            return ($"{sharing}. Waiting for the Switch", Tone.Normal,
                $"On the Switch, open hacBrewPackLZ: these games come up on Game files, as being on {send.Machine}. The Switch has to be on the same Wi-Fi as this phone.");
        }

        string connected = $"The Switch is connected {string.Join(" and ", send.Connected)}";
        if (send.Reading is not { } file || !send.Files.TryGetValue(file, out var sent))
        {
            long done = send.Files.Values.Sum(f => f.read);
            return ($"{sharing}. {connected}", Tone.Normal, done > 0
                ? $"It has read {ProgressReporter.Format(done)} so far. Choose a game on the Switch to install it."
                : "Choose a game on the Switch to install it. Leave this open until it's done.");
        }

        var parts = new List<string> { $"{ProgressReporter.Format(sent.read)} of {ProgressReporter.Format(sent.length)}" };
        if (send.BytesPerSecond > 0)
        {
            parts.Add($"{send.BytesPerSecond / 1048576.0:0.0} MB/s");
            long left = (sent.length - sent.read) / Math.Max(send.BytesPerSecond, 1);
            if (left > 0)
                parts.Add(left >= 60 ? $"about {(left + 30) / 60} min left" : $"about {left} s left");
        }
        parts.Add(connected.Replace("The Switch is connected", "connected"));
        return ($"Sending {Path.GetFileName(file)}", Tone.Normal, string.Join("  ·  ", parts));
    }
}
