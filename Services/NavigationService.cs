using System.Windows;
using Microsoft.Extensions.DependencyInjection;
using Rorno.Models;
using Rorno.ViewModels;

namespace Rorno.Services;

public sealed class NavigationService : INavigationService
{
    private readonly IServiceProvider _services;

    public NavigationService(IServiceProvider services)
    {
        _services = services ?? throw new ArgumentNullException(nameof(services));
    }

    private MainViewModel MainVm => _services.GetRequiredService<MainViewModel>();

    public void NavigateToHome()
    {
        NotifyNavigatedFrom(MainVm.CurrentViewModel);
        MainVm.NavigateHome();
        NotifyNavigatedTo(MainVm.CurrentViewModel);
    }

    public void NavigateToLibrary()
    {
        NotifyNavigatedFrom(MainVm.CurrentViewModel);
        MainVm.NavigateLibrary();
        NotifyNavigatedTo(MainVm.CurrentViewModel);
    }

    public void NavigateToDownloads()
    {
        NotifyNavigatedFrom(MainVm.CurrentViewModel);
        MainVm.NavigateDownloads();
        NotifyNavigatedTo(MainVm.CurrentViewModel);
    }

    public void NavigateToViewer(LibraryItem? item = null, IEnumerable<LibraryItem>? playlist = null)
    {
        NotifyNavigatedFrom(MainVm.CurrentViewModel);
        if (item is not null)
        {
            MainVm.OpenInViewer(item, playlist);
        }
        else
        {
            MainVm.NavigateViewer();
        }

        NotifyNavigatedTo(MainVm.CurrentViewModel, item);
    }

    public void NavigateToSettings()
    {
        NotifyNavigatedFrom(MainVm.CurrentViewModel);
        MainVm.NavigateSettings();
        NotifyNavigatedTo(MainVm.CurrentViewModel);
    }

    public async Task NavigateToAsync(
        NavigationSection section,
        object? parameter = null,
        CancellationToken cancellationToken = default)
    {
        cancellationToken.ThrowIfCancellationRequested();

        NotifyNavigatedFrom(MainVm.CurrentViewModel);

        switch (section)
        {
            case NavigationSection.Home:
                MainVm.NavigateHome();
                break;
            case NavigationSection.Library:
                MainVm.NavigateLibrary();
                break;
            case NavigationSection.Downloads:
                MainVm.NavigateDownloads();
                break;
            case NavigationSection.Viewer:
                if (parameter is LibraryItem item)
                {
                    MainVm.OpenInViewer(item);
                }
                else
                {
                    MainVm.NavigateViewer();
                }

                break;
            case NavigationSection.Settings:
                MainVm.NavigateSettings();
                break;
            default:
                MainVm.NavigateHome();
                break;
        }

        var aware = MainVm.CurrentViewModel as INavigationAware
            ?? (MainVm.CurrentViewModel as FrameworkElement)?.DataContext as INavigationAware;

        if (aware is not null)
        {
            aware.OnNavigatedTo(parameter);
            await aware.OnNavigatedToAsync(parameter, cancellationToken);
        }
    }

    private static void NotifyNavigatedTo(object? target, object? parameter = null)
    {
        var aware = target as INavigationAware
            ?? (target as FrameworkElement)?.DataContext as INavigationAware;

        if (aware is null)
        {
            return;
        }

        aware.OnNavigatedTo(parameter);
        _ = aware.OnNavigatedToAsync(parameter);
    }

    private static void NotifyNavigatedFrom(object? target)
    {
        var aware = target as INavigationAware
            ?? (target as FrameworkElement)?.DataContext as INavigationAware;

        aware?.OnNavigatedFrom();
    }
}