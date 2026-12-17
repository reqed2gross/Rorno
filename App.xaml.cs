using Microsoft.EntityFrameworkCore;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Hosting;
using Microsoft.Extensions.Logging;
using Rorno.Api;
using Rorno.Data;
using Rorno.Models;
using Rorno.Services;
using Rorno.Settings;
using Rorno.ViewModels;
using System.IO;
using System.Windows;

namespace Rorno;

public partial class App : Application
{
    private readonly IHost _host;

    public App()
    {
        _host = Host.CreateDefaultBuilder()
            .ConfigureLogging(logging =>
            {
                logging.ClearProviders();
                logging.AddDebug();
            })
            .ConfigureServices((context, services) =>
            {
                // Настройки и шифрование (DPAPI)
                services.AddSingleton<ISettingsService, JsonSettingsService>();

                // База данных SQLite через DbContextFactory для безопасной работы из фоновых задач
                services.AddDbContextFactory<RornoDbContext>(options =>
                {
                    var dbPath = DatabaseInitializer.GetDatabaseFilePath();
                    var directory = Path.GetDirectoryName(dbPath);
                    if (!string.IsNullOrWhiteSpace(directory))
                    {
                        Directory.CreateDirectory(directory);
                    }

                    options.UseSqlite($"Data Source={dbPath}");
                });

                services.AddTransient<DatabaseInitializer>();

                // HTTP-клиент и API-слой
                services.AddHttpClient<IApiClient, MockApiClient>((sp, client) =>
                {
                    client.Timeout = TimeSpan.FromSeconds(30);
                });

                services.AddHttpClient<IDownloadService, DownloadService>((sp, client) =>
                {
                    client.Timeout = TimeSpan.FromMinutes(10);
                });

                // Основные сервисы приложения
                services.AddSingleton<INavigationService, NavigationService>();
                services.AddSingleton<ILibraryService, LibraryService>();

                // ViewModels
                services.AddSingleton<MainViewModel>();
                services.AddSingleton<HomeViewModel>();
                services.AddSingleton<DownloadsViewModel>();
                services.AddSingleton<LibraryViewModel>();
                services.AddTransient<ViewerViewModel>();
                services.AddTransient<SettingsViewModel>();
            })
            .Build();
    }

    public static T GetService<T>() where T : class
    {
        if (Current is App app)
        {
            return app._host.Services.GetRequiredService<T>();
        }

        throw new InvalidOperationException("Экземпляр приложения Rorno ещё не инициализирован.");
    }

    protected override async void OnStartup(StartupEventArgs e)
    {
        await _host.StartAsync();

        try
        {
            var dbInitializer = GetService<DatabaseInitializer>();
            await dbInitializer.InitializeAsync();

            var settingsService = GetService<ISettingsService>();
            var settings = await settingsService.LoadAsync();
            if (!File.Exists(settingsService.SettingsFilePath))
            {
                await settingsService.SaveAsync(settings);
            }

            var downloadService = GetService<IDownloadService>();
            await downloadService.LoadHistoryAsync();

            var libraryService = GetService<ILibraryService>();
            await libraryService.LoadAsync();

            var navigationService = GetService<INavigationService>();
            await navigationService.NavigateToAsync(NavigationSection.Home);
        }
        catch (Exception ex)
        {
            MessageBox.Show(
                $"Ошибка запуска сервисов Rorno:\n{ex.Message}",
                "Rorno — Ошибка инициализации",
                MessageBoxButton.OK,
                MessageBoxImage.Error);
        }

        base.OnStartup(e);
    }

    protected override async void OnExit(ExitEventArgs e)
    {
        try
        {
            if (_host.Services.GetService<DownloadsViewModel>() is IDisposable disposableDownloadsVm)
            {
                disposableDownloadsVm.Dispose();
            }

            if (_host.Services.GetService<IDownloadService>() is IDisposable disposableDownloads)
            {
                disposableDownloads.Dispose();
            }

            await _host.StopAsync(TimeSpan.FromSeconds(5));
            _host.Dispose();
        }
        finally
        {
            base.OnExit(e);
        }
    }
}