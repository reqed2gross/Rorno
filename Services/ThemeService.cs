using System.Windows;
using Microsoft.Extensions.Logging;

namespace Rorno.Services;

public sealed class ThemeService : IThemeService
{
    private readonly ILogger<ThemeService> _logger;

    public ThemeService(ILogger<ThemeService> logger)
    {
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
    }

    public AppTheme CurrentTheme { get; private set; } = AppTheme.Dark;

    public void ApplyTheme(AppTheme theme)
    {
        CurrentTheme = theme;

        if (Application.Current is null)
        {
            return;
        }

        var uriPath = theme == AppTheme.Light
            ? "Themes/LightTheme.xaml"
            : "Themes/DarkTheme.xaml";

        try
        {
            var dict = new ResourceDictionary
            {
                Source = new Uri(uriPath, UriKind.Relative)
            };

            var merged = Application.Current.Resources.MergedDictionaries;
            for (int i = merged.Count - 1; i >= 0; i--)
            {
                var src = merged[i].Source?.OriginalString;
                if (src is not null &&
                    (src.Contains("DarkTheme.xaml", StringComparison.OrdinalIgnoreCase) ||
                     src.Contains("LightTheme.xaml", StringComparison.OrdinalIgnoreCase)))
                {
                    merged.RemoveAt(i);
                }
            }

            merged.Add(dict);
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "Не удалось применить словарь темы {ThemePath}", uriPath);
        }
    }
}