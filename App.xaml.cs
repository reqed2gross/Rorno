
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Hosting;
using Rorno.ViewModels;
using System.Windows;

namespace Rorno;

public partial class App : Application
{
    private IHost? _host;

    protected override async void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);

        _host = Host.CreateDefaultBuilder()
            .ConfigureServices((context, services) =>
            {
                // Main window
                services.AddSingleton<MainWindow>();

                // Main ViewModel
                services.AddSingleton<MainViewModel>();

                // Page ViewModels
                services.AddTransient<HomeViewModel>();
                services.AddTransient<LibraryViewModel>();
                services.AddTransient<DownloadsViewModel>();
                services.AddTransient<ViewerViewModel>();
                services.AddTransient<SettingsViewModel>();
            })
            .Build();

        await _host.StartAsync();

        MainWindow = _host.Services.GetRequiredService<MainWindow>();
        MainWindow.Show();
    }

    protected override void OnExit(ExitEventArgs e)
    {
        _host?.Dispose();
        base.OnExit(e);
    }
}
