using System.Diagnostics;
using System.Security.Cryptography;
using System.Text;

namespace HacBrewPackLz;

internal enum SessionActivity
{
    Idle,
    Reading,
    Analyzing,
    Compressing,
    Extracting,
    Building,
    Verifying,
}

internal enum RowState
{
    Ready,
    Working,
    Done,
    Failed,
}

internal sealed record TitleRow(string Key, string Name, string Detail, long InputBytes, string[] Files)
{
    public SizeEstimate? Estimate { get; init; }
    public RowState State { get; init; }
    public BatchMode DoneAs { get; init; }
    public long OutputBytes { get; init; }
    public string? OutputPath { get; init; }
    public string? Failure { get; init; }

    /// <summary>The finished size if there is one, or else the estimate.</summary>
    public long? AfterBytes =>
        State == RowState.Done && DoneAs == BatchMode.Convert ? OutputBytes : Estimate?.OutputBytes;

    public bool IsDone(BatchMode mode) => State == RowState.Done && DoneAs == mode;

    public bool NeedsEstimate => Estimate is null && !IsDone(BatchMode.Convert);

    /// <summary>What kind of title this is and, once it's known, how far its game data compresses.</summary>
    public string DetailWithEstimate => Estimate is { RomFsBytes: > 0 } e && e.RomFsStoredBytes < e.RomFsBytes
        ? $"{Detail}, game data compresses to {e.RomFsFraction * 100:0}%"
        : Detail;
}

internal sealed record LogLine(UiLevel Level, string Text);

internal sealed record SessionSnapshot(
    SessionActivity Activity,
    TitleRow[] Rows,
    InputIssue[] Issues,
    string[] Notes,
    LogLine[] Log,
    ProgressSnapshot? Progress,
    string? KeyProblem,
    string? CurrentTitle,
    int CurrentIndex,
    int CurrentCount,
    string? Summary,
    UiLevel SummaryLevel,
    string? LastOutput)
{
    public bool IsBusy => Activity != SessionActivity.Idle;
}

/// <summary>
/// What the console screen and the GUI have in common: the list of inputs, and one job at a time running in the
/// background. Each of them only shows snapshots of this and calls the methods below.
/// </summary>
internal sealed class Session : IUiSink, IDisposable
{
    private const int MaxLogLines = 4000;

    private readonly object _gate = new();
    private readonly List<string> _files = [];
    private readonly List<string> _queued = [];
    private readonly List<InputIssue> _expansionIssues = [];
    private readonly List<string> _notes = [];
    private readonly List<LogLine> _log = [];
    private List<string> _titleNotes = [];
    private readonly Dictionary<string, TitleJob> _jobs = [];
    private List<TitleRow> _rows = [];
    private List<InputIssue> _issues = [];
    private TitleSet? _set;
    private Keyset? _keyset;
    private string? _keyProblem;
    private SessionActivity _activity;
    private ProgressSnapshot? _progress;
    private string? _currentTitle;
    private int _currentIndex;
    private int _currentCount;
    private string? _summary;
    private UiLevel _summaryLevel;
    private string? _lastOutput;
    private CancellationTokenSource? _stop;
    private Thread? _worker;
    private bool _reloadNeeded;

    public Settings Settings { get; } = Settings.Load();

    /// <summary>Raised on any thread. Keep it short: just note that the screen needs drawing again.</summary>
    public event Action? Changed;

    public TimeSpan ProgressInterval => TimeSpan.FromMilliseconds(100);

    public SessionSnapshot Snapshot()
    {
        lock (_gate)
        {
            return new SessionSnapshot(_activity, _rows.ToArray(), _issues.Concat(_expansionIssues).ToArray(), _notes.Concat(_titleNotes).ToArray(), _log.ToArray(),
                _progress, _keyProblem, _currentTitle, _currentIndex, _currentCount, _summary, _summaryLevel, _lastOutput);
        }
    }

    public void AddInputs(IEnumerable<string> paths)
    {
        lock (_gate)
        {
            foreach (string path in paths)
            {
                if (!Directory.Exists(path) && Keyset.LooksLikeKeyFile(path))
                {
                    Settings.Set("--keyset", Path.GetFullPath(path));
                    Settings.Save();
                    _keyset = null;
                    _reloadNeeded = true;
                }
                else
                {
                    _queued.Add(path);
                }
            }
        }
        StartReading();
    }

    public void Remove(TitleRow row)
    {
        lock (_gate)
        {
            if (_activity != SessionActivity.Idle)
                return;
            _files.RemoveAll(f => row.Files.Contains(f, LocalNames.PathComparer));
            _rows.RemoveAll(r => r.Key == row.Key);
            _reloadNeeded = true;
        }
        StartReading();
    }

    public void Remove(InputIssue issue)
    {
        lock (_gate)
        {
            if (_activity != SessionActivity.Idle)
                return;
            _files.RemoveAll(f => LocalNames.PathComparer.Equals(f, issue.Path));
            _expansionIssues.Remove(issue);
            _issues.Remove(issue);
            _reloadNeeded = true;
        }
        StartReading();
    }

    public void RemoveAll()
    {
        lock (_gate)
        {
            if (_activity != SessionActivity.Idle)
                return;
            _files.Clear();
            _rows.Clear();
            _issues.Clear();
            _expansionIssues.Clear();
            _notes.Clear();
            _titleNotes.Clear();
            _jobs.Clear();
            _summary = null;
            _lastOutput = null;
            _set?.Dispose();
            _set = null;
        }
        Notify();
    }

    /// <summary>
    /// Call when an option changed. Finished titles can then be run again with the new option, and if it decides the
    /// size, the old estimates don't stay on show.
    /// </summary>
    public void OptionChanged(string flag)
    {
        bool decidesSize = flag is "--nocompress" or "--level" or "--blocksize";
        lock (_gate)
        {
            _rows = _rows.Select(r => r with
            {
                Estimate = decidesSize ? null : r.Estimate,
                State = r.State == RowState.Done ? RowState.Ready : r.State,
                OutputPath = r.State == RowState.Done ? null : r.OutputPath,
            }).ToList();
            _summary = null;
        }
        Notify();
    }

    /// <summary>Keys may have changed, so read everything again.</summary>
    public void ReloadKeys()
    {
        lock (_gate)
        {
            _keyset = null;
            _reloadNeeded = true;
        }
        StartReading();
    }

    /// <summary>False if nothing was started, because every title already has an answer or something else is running.</summary>
    public bool Analyze()
    {
        var rows = CurrentRows().Where(r => r.NeedsEstimate).ToList();
        if (rows.Count == 0)
            return false;
        return Begin(SessionActivity.Analyzing, () =>
        {
            var options = Settings.ToOptions(OptionUse.Convert);
            ForEachRow(rows, (job, row) =>
            {
                var estimate = Analyzer.Estimate(job, options);
                return r => r with { Estimate = estimate, State = row.State == RowState.Failed ? RowState.Ready : row.State };
            });
        });
    }

    public bool Compress()
    {
        var rows = CurrentRows().Where(r => !r.IsDone(BatchMode.Convert)).ToList();
        if (rows.Count == 0)
            return false;
        return Begin(SessionActivity.Compressing, () =>
        {
            var options = Settings.ToOptions(OptionUse.Convert);
            var converter = new TitleConverter(options, RequireKeyset());
            ForEachRow(rows, (job, row) =>
            {
                var (path, bytes) = converter.Run(job, _set!);
                lock (_gate)
                    _lastOutput = path;
                return r => r with { State = RowState.Done, DoneAs = BatchMode.Convert, OutputPath = path, OutputBytes = bytes };
            }, summarize: true);
        });
    }

    public bool Extract()
    {
        var rows = CurrentRows().Where(r => !r.IsDone(BatchMode.Extract)).ToList();
        if (rows.Count == 0)
            return false;
        return Begin(SessionActivity.Extracting, () =>
        {
            var extractor = new TitleExtractor(Settings.ToOptions(OptionUse.Extract));
            ForEachRow(rows, (job, row) =>
            {
                var (path, bytes) = extractor.Run(job, _set!);
                lock (_gate)
                    _lastOutput = path;
                return r => r with { State = RowState.Done, DoneAs = BatchMode.Extract, OutputPath = path, OutputBytes = bytes };
            }, summarize: true);
        });
    }

    public bool EstimateBuild() => Begin(SessionActivity.Analyzing, () =>
    {
        Analyzer.ReportBuild(Settings.ToOptions(OptionUse.Build));
    });

    public bool Build() => Begin(SessionActivity.Building, () =>
    {
        var options = Settings.ToOptions(OptionUse.Build);
        var keyset = RequireKeyset();
        var builder = new Builder(options, keyset);
        builder.Run();
        lock (_gate)
            _lastOutput = builder.OutputPath;
        if (options.VerifyAfterBuild && Verifier.RunAfterBuild(options, keyset) != 0)
            throw new ToolException("The finished NSP failed verification");
        Finish("The NSP is ready.", UiLevel.Success);
    });

    public bool Verify(string path, string? romfsDir, string? exefsDir) => Begin(SessionActivity.Verifying, () =>
    {
        bool passed = Verifier.Check(path, RequireKeyset(), romfsDir, exefsDir) == 0;
        Finish(passed ? "All checks passed." : "The NSP has problems: see the details.", passed ? UiLevel.Success : UiLevel.Error);
    });

    public void Stop()
    {
        lock (_gate)
        {
            _stop?.Cancel();
        }
    }

    /// <summary>Stops whatever is running and waits for it, so a partly written file gets cleaned up before the program ends.</summary>
    public void Dispose()
    {
        Stop();
        _worker?.Join();
        lock (_gate)
        {
            _set?.Dispose();
            _set = null;
        }
    }

    public void Message(UiLevel level, string text)
    {
        lock (_gate)
        {
            if (text.Length == 0)
                return;
            if (_log.Count >= MaxLogLines)
                _log.RemoveRange(0, MaxLogLines / 4);
            _log.Add(new LogLine(level, text));
        }
        Notify();
    }

    public void Progress(ProgressSnapshot snapshot)
    {
        lock (_gate)
        {
            _progress = snapshot;
        }
        Notify();
    }

    public void ProgressDone(string label, TimeSpan elapsed)
    {
        lock (_gate)
        {
            _progress = null;
            if (elapsed.TotalSeconds >= 1)
                _log.Add(new LogLine(UiLevel.Detail, $"{label}: done in {elapsed.TotalSeconds:0.0}s"));
        }
        Notify();
    }

    private void Notify() => Changed?.Invoke();

    private List<TitleRow> CurrentRows()
    {
        lock (_gate)
            return _rows.ToList();
    }

    private void StartReading()
    {
        bool needed;
        lock (_gate)
            needed = _queued.Count > 0 || _reloadNeeded;
        if (needed)
            Begin(SessionActivity.Reading, ReadInputs);
    }

    private bool Begin(SessionActivity activity, Action work)
    {
        lock (_gate)
        {
            if (_activity != SessionActivity.Idle)
                return false;
            _activity = activity;
            _progress = null;
            _currentTitle = null;
            _currentIndex = _currentCount = 0;
            if (activity != SessionActivity.Reading)
            {
                _summary = null;
                _lastOutput = null;
                _log.Clear();
            }
            _stop = new CancellationTokenSource();
            Ui.Token = _stop.Token;
        }
        Notify();

        _worker = new Thread(() => RunWorker(work)) { IsBackground = true, Name = "Job" };
        _worker.Start();
        return true;
    }

    private void RunWorker(Action work)
    {
        try
        {
            work();
        }
        catch (OperationCanceledException)
        {
            Finish(StoppedMessage(), UiLevel.Warning);
        }
        catch (AggregateException e) when (e.Flatten().InnerExceptions.All(i => i is OperationCanceledException))
        {
            Finish(StoppedMessage(), UiLevel.Warning);
        }
        catch (Exception e)
        {
            // Whatever went wrong, the window stays open and says so.
            Finish(e.Message, UiLevel.Error);
        }

        lock (_gate)
        {
            _activity = SessionActivity.Idle;
            _progress = null;
            _currentTitle = null;
            _rows = _rows.Select(r => r.State == RowState.Working ? r with { State = RowState.Ready } : r).ToList();
        }
        Notify();
        StartReading();
    }

    private string StoppedMessage()
    {
        lock (_gate)
        {
            return _activity switch
            {
                SessionActivity.Extracting => "Stopped. Files extracted so far were kept.",
                SessionActivity.Compressing or SessionActivity.Building => "Stopped. Nothing was left half written.",
                _ => "Stopped.",
            };
        }
    }

    private void Finish(string summary, UiLevel level)
    {
        lock (_gate)
        {
            _summary = summary;
            _summaryLevel = level;
        }
    }

    private delegate Func<TitleRow, TitleRow> RowWork(TitleJob job, TitleRow row);

    private void ForEachRow(IReadOnlyList<TitleRow> rows, RowWork work, bool summarize = false)
    {
        var clock = Stopwatch.StartNew();
        int failures = 0;
        for (int i = 0; i < rows.Count; i++)
        {
            Ui.Token.ThrowIfCancellationRequested();
            var row = rows[i];
            TitleJob job;
            lock (_gate)
            {
                _currentIndex = i + 1;
                _currentCount = rows.Count;
                _currentTitle = row.Name;
                job = _jobs[row.Key];
            }
            Update(row.Key, r => r with { State = RowState.Working, Failure = null });
            Ui.Heading(job.Describe());
            try
            {
                Update(row.Key, work(job, row));
            }
            catch (Exception e) when (e is ToolException or IOException or UnauthorizedAccessException or CryptographicException)
            {
                failures++;
                Ui.Error($"FAILED: {e.Message}");
                string message = e.Message;
                Update(row.Key, r => r with { State = RowState.Failed, Failure = message });
            }
        }

        if (summarize)
        {
            int done = rows.Count - failures;
            Finish($"Finished in {ProgressReporter.FormatElapsed(clock.Elapsed)}: {done} of {rows.Count} succeeded.", failures == 0 ? UiLevel.Success : UiLevel.Error);
        }
    }

    private void Update(string key, Func<TitleRow, TitleRow> change)
    {
        lock (_gate)
        {
            int index = _rows.FindIndex(r => r.Key == key);
            if (index >= 0)
                _rows[index] = change(_rows[index]);
        }
        Notify();
    }

    private Keyset RequireKeyset()
    {
        lock (_gate)
        {
            if (_keyset is not null)
                return _keyset;
        }

        var keyset = Keyset.Load(Keyset.Find(Settings.ToOptions(OptionUse.Convert).KeysetPath));
        _ = keyset.HeaderKey;
        lock (_gate)
            _keyset = keyset;
        return keyset;
    }

    private void ReadInputs()
    {
        List<string> queued;
        var notes = new List<string>();
        var issues = new List<InputIssue>();
        lock (_gate)
        {
            queued = _queued.ToList();
            _queued.Clear();
            _reloadNeeded = false;
        }

        var found = TitleSet.Expand(queued, notes, issues);
        List<string> files;
        lock (_gate)
        {
            _notes.AddRange(notes);
            _expansionIssues.AddRange(issues.Where(i => !_expansionIssues.Any(known => known.Path == i.Path)));
            foreach (string file in found)
            {
                if (!_files.Contains(file, LocalNames.PathComparer))
                    _files.Add(file);
            }
            files = _files.ToList();
        }

        Keyset keyset;
        try
        {
            keyset = RequireKeyset();
            lock (_gate)
                _keyProblem = null;
        }
        catch (Exception e) when (e is ToolException or IOException or UnauthorizedAccessException)
        {
            lock (_gate)
            {
                _keyProblem = e.Message;
                _rows.Clear();
                _issues.Clear();
            }
            return;
        }

        var set = TitleSet.Load(files, keyset);
        lock (_gate)
        {
            var previous = _rows.ToDictionary(r => r.Key);
            _set?.Dispose();
            _set = set;
            _jobs.Clear();
            _rows = [];
            foreach (var job in set.Jobs)
            {
                string key = $"{job.Main.Archive.FilePath}|{job.Update?.Archive.FilePath}|{job.Main.Meta.TitleId:X16}";
                var paths = job.Update is { } update ? new[] { job.Main.Archive.FilePath, update.Archive.FilePath } : [job.Main.Archive.FilePath];
                var row = new TitleRow(key, job.DisplayName, job.Detail, job.InputBytes, paths);
                if (previous.TryGetValue(key, out var known))
                    row = known with { Name = row.Name, Detail = row.Detail, InputBytes = row.InputBytes, Files = paths };
                _rows.Add(row);
                _jobs[key] = job;
            }
            _issues = set.Problems.ToList();
            _titleNotes = set.Notes.ToList();
        }
    }
}

/// <summary>The paths in text pasted into a console, which is what dropping files on one comes down to.</summary>
internal static class PathList
{
    public static List<string> Parse(string text)
    {
        text = text.Trim();
        if (text.Length == 0)
            return [];
        if (File.Exists(text) || Directory.Exists(text))
            return [text];

        var paths = new List<string>();
        var current = new StringBuilder();
        char quote = '\0';
        for (int i = 0; i < text.Length; i++)
        {
            char c = text[i];
            if (quote != '\0')
            {
                if (c == quote)
                    quote = '\0';
                else
                    current.Append(c);
            }
            else if (c is '"' or '\'')
            {
                quote = c;
            }
            else if (c == '\\' && !OperatingSystem.IsWindows() && i + 1 < text.Length)
            {
                current.Append(text[++i]);
            }
            else if (char.IsWhiteSpace(c))
            {
                if (current.Length > 0)
                    paths.Add(current.ToString());
                current.Clear();
            }
            else
            {
                current.Append(c);
            }
        }
        if (current.Length > 0)
            paths.Add(current.ToString());
        return paths;
    }
}
