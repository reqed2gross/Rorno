using System.Globalization;

namespace Rorno.Helpers;

public static class FileSizeFormatter
{
    private static readonly string[] Suffixes = ["Б", "КБ", "МБ", "ГБ", "ТБ"];

    public static string Format(long bytes)
    {
        if (bytes <= 0)
        {
            return "0 Б";
        }

        double value = bytes;
        int order = 0;

        while (value >= 1024 && order < Suffixes.Length - 1)
        {
            order++;
            value /= 1024;
        }

        return order == 0
            ? $"{bytes} {Suffixes[0]}"
            : string.Format(CultureInfo.InvariantCulture, "{0:0.##} {1}", value, Suffixes[order]);
    }
}