using System.Diagnostics;

namespace HacBrewPackLz;

internal sealed class ProgressReporter(string label, long total, bool showOutputSize = false)
{
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private readonly bool _interactive = !Console.IsOutputRedirected;
    private long _lastPrint = -1;

    public void Report(long done, long output)
    {
        long now = _clock.ElapsedMilliseconds;
        long interval = _interactive ? 500 : 10000;
        if (_lastPrint >= 0 && now - _lastPrint < interval)
            return;
        _lastPrint = now;

        double percent = total > 0 ? done * 100.0 / total : 100;
        double speed = now > 0 ? done / 1048576.0 / (now / 1000.0) : 0;
        string line = $"{label}: {percent,5:0.0}%  {Format(done)} / {Format(total)}  {speed:0} MiB/s";
        if (showOutputSize && done > 0)
            line += $"  output {Format(output)} ({output * 100.0 / done:0.0}%)";

        if (_interactive)
            Console.Write("\r" + line.PadRight(Math.Max(Console.BufferWidth - 1, 1)));
        else
            Console.WriteLine(line);
    }

    public void Done()
    {
        if (_interactive && _lastPrint >= 0)
            Console.Write("\r" + new string(' ', Math.Max(Console.BufferWidth - 1, 1)) + "\r");
        Console.WriteLine($"{label}: done in {_clock.Elapsed.TotalSeconds:0.0}s");
    }

    public static string Format(long bytes)
    {
        const double Ki = 1024;
        return bytes switch
        {
            >= 1L << 30 => $"{bytes / (Ki * Ki * Ki):0.00} GiB",
            >= 1L << 20 => $"{bytes / (Ki * Ki):0.00} MiB",
            >= 1L << 10 => $"{bytes / Ki:0.00} KiB",
            _ => $"{bytes} B",
        };
    }
}
