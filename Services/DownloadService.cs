using System.Collections.ObjectModel;
using System.IO;
using System.Net.Http;
using Microsoft.EntityFrameworkCore;
using Microsoft.Extensions.Logging;
using Rorno.Data;
using Rorno.Models;
using Rorno.Settings;

namespace Rorno.Services;

public sealed class DownloadService : IDownloadService, IDisposable
{
    private readonly HttpClient _httpClient;
    private readonly ISettingsService _settingsService;
    private readonly IDbContextFactory<RornoDbContext> _dbContextFactory;
    private readonly ILogger<DownloadService> _logger;

    private readonly ObservableCollection<DownloadTask> _tasks = [];
    private readonly SemaphoreSlim _queueSignal = new(0);
    private readonly CancellationTokenSource _disposeCts = new();
    private readonly Task _workerTask;

    private SemaphoreSlim _concurrencyLimiter;
    private int _currentMaxConcurrency;

    public DownloadService(
        HttpClient httpClient,
        ISettingsService settingsService,
        IDbContextFactory<RornoDbContext> dbContextFactory,
        ILogger<DownloadService> logger)
    {
        _httpClient = httpClient ?? throw new ArgumentNullException(nameof(httpClient));
        _settingsService = settingsService ?? throw new ArgumentNullException(nameof(settingsService));
        _dbContextFactory = dbContextFactory ?? throw new ArgumentNullException(nameof(dbContextFactory));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));

        _currentMaxConcurrency = 3;
        _concurrencyLimiter = new SemaphoreSlim(_currentMaxConcurrency, _currentMaxConcurrency);
        Tasks = new ReadOnlyObservableCollection<DownloadTask>(_tasks);

        _workerTask = Task.Run(() => ProcessQueueAsync(_disposeCts.Token));
    }

    public ReadOnlyObservableCollection<DownloadTask> Tasks { get; }

    public event EventHandler<DownloadTask>? TaskCompleted;

    public async Task<DownloadTask> EnqueueAsync(
        Post post,
        Media media,
        CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(post);
        ArgumentNullException.ThrowIfNull(media);

        var settings = await _settingsService.LoadAsync(cancellationToken).ConfigureAwait(false);
        EnsureConcurrencyLimit(settings.MaxConcurrentDownloads);

        var downloadsDir = string.IsNullOrWhiteSpace(settings.DownloadsFolder)
            ? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Downloads", "Rorno")
            : settings.DownloadsFolder;

        Directory.CreateDirectory(downloadsDir);

        var safeFileName = SanitizeFileName(
            string.IsNullOrWhiteSpace(media.FileName)
                ? $"{post.Id}_{media.Id}{GuessExtension(media)}"
                : media.FileName);

        var targetPath = GetUniqueFilePath(Path.Combine(downloadsDir, safeFileName));

        var task = new DownloadTask
        {
            PostId = post.Id,
            MediaId = media.Id,
            MediaKind = media.Kind,
            SourceUrl = media.Url,
            FileName = Path.GetFileName(targetPath),
            TargetFilePath = targetPath,
            Status = DownloadStatus.Queued,
            TotalBytes = media.FileSizeBytes,
            CancellationTokenSource = new CancellationTokenSource()
        };

        _tasks.Insert(0, task);
        await PersistTaskAsync(task, cancellationToken).ConfigureAwait(false);
        _queueSignal.Release();

        _logger.LogInformation(
            "Задача скачивания {TaskId} ({FileName}) добавлена в очередь.",
            task.Id,
            task.FileName);

        return task;
    }

    public async Task CancelTaskAsync(string taskId, CancellationToken cancellationToken = default)
    {
        if (string.IsNullOrWhiteSpace(taskId))
        {
            return;
        }

        var task = _tasks.FirstOrDefault(t => t.Id == taskId);
        if (task is null)
        {
            return;
        }

        if (task.Status is DownloadStatus.Completed or DownloadStatus.Canceled)
        {
            return;
        }

        try
        {
            task.CancellationTokenSource?.Cancel();
        }
        catch (ObjectDisposedException)
        {
            // Игнорируем, если источник отмены уже освобождён
        }

        task.Status = DownloadStatus.Canceled;
        task.BytesPerSecond = 0;
        task.ErrorMessage = "Скачивание отменено пользователем.";

        await PersistTaskAsync(task, cancellationToken).ConfigureAwait(false);
        _logger.LogInformation("Задача скачивания {TaskId} отменена.", task.Id);
    }

    public async Task RetryTaskAsync(string taskId, CancellationToken cancellationToken = default)
    {
        if (string.IsNullOrWhiteSpace(taskId))
        {
            return;
        }

        var task = _tasks.FirstOrDefault(t => t.Id == taskId);
        if (task is null || string.IsNullOrWhiteSpace(task.SourceUrl))
        {
            return;
        }

        task.CancellationTokenSource?.Dispose();
        task.CancellationTokenSource = new CancellationTokenSource();
        task.DownloadedBytes = 0;
        task.ProgressPercent = 0;
        task.BytesPerSecond = 0;
        task.ErrorMessage = null;
        task.CompletedAt = null;
        task.Status = DownloadStatus.Queued;

        await PersistTaskAsync(task, cancellationToken).ConfigureAwait(false);
        _queueSignal.Release();

        _logger.LogInformation("Задача скачивания {TaskId} поставлена в очередь повторно.", task.Id);
    }

    public async Task ClearCompletedAsync(CancellationToken cancellationToken = default)
    {
        var toRemove = _tasks
            .Where(t => t.Status is DownloadStatus.Completed or DownloadStatus.Canceled)
            .ToList();

        if (toRemove.Count == 0)
        {
            return;
        }

        foreach (var item in toRemove)
        {
            item.CancellationTokenSource?.Dispose();
            _tasks.Remove(item);
        }

        await using var db = await _dbContextFactory.CreateDbContextAsync(cancellationToken).ConfigureAwait(false);
        var ids = toRemove.Select(t => t.Id).ToList();
        await db.DownloadHistory
            .Where(d => ids.Contains(d.Id))
            .ExecuteDeleteAsync(cancellationToken)
            .ConfigureAwait(false);

        _logger.LogInformation("Удалено завершённых/отменённых задач: {Count}.", toRemove.Count);
    }

    public async Task LoadHistoryAsync(CancellationToken cancellationToken = default)
    {
        await using var db = await _dbContextFactory.CreateDbContextAsync(cancellationToken).ConfigureAwait(false);
        var history = await db.DownloadHistory
            .OrderByDescending(d => d.CreatedAt)
            .Take(200)
            .ToListAsync(cancellationToken)
            .ConfigureAwait(false);

        _tasks.Clear();
        foreach (var item in history)
        {
            // Незавершённые при прошлом закрытии задачи помечаем как отменённые
            if (item.Status == DownloadStatus.Downloading)
            {
                item.Status = DownloadStatus.Canceled;
                item.ErrorMessage = "Прервано при закрытии приложения.";
            }

            item.CancellationTokenSource = new CancellationTokenSource();
            _tasks.Add(item);
        }

        _logger.LogInformation("Загружено записей истории скачиваний: {Count}.", _tasks.Count);
    }

    private async Task ProcessQueueAsync(CancellationToken stoppingToken)
    {
        while (!stoppingToken.IsCancellationRequested)
        {
            try
            {
                await _queueSignal.WaitAsync(stoppingToken).ConfigureAwait(false);
            }
            catch (OperationCanceledException) when (stoppingToken.IsCancellationRequested)
            {
                break;
            }

            var nextTask = _tasks.FirstOrDefault(t => t.Status == DownloadStatus.Queued);
            if (nextTask is null)
            {
                continue;
            }

            var settings = await _settingsService.LoadAsync(stoppingToken).ConfigureAwait(false);
            EnsureConcurrencyLimit(settings.MaxConcurrentDownloads);

            _ = Task.Run(async () =>
            {
                await _concurrencyLimiter.WaitAsync(stoppingToken).ConfigureAwait(false);
                try
                {
                    await ExecuteDownloadAsync(nextTask, stoppingToken).ConfigureAwait(false);
                }
                finally
                {
                    _concurrencyLimiter.Release();
                }
            }, stoppingToken);
        }
    }

    private async Task ExecuteDownloadAsync(DownloadTask task, CancellationToken appStoppingToken)
    {
        using var linkedCts = CancellationTokenSource.CreateLinkedTokenSource(
            appStoppingToken,
            task.CancellationTokenSource?.Token ?? CancellationToken.None);

        var ct = linkedCts.Token;

        task.Status = DownloadStatus.Downloading;
        task.ErrorMessage = null;
        await PersistTaskAsync(task, CancellationToken.None).ConfigureAwait(false);

        try
        {
            using var request = new HttpRequestMessage(HttpMethod.Get, task.SourceUrl);
            using var response = await _httpClient
                .SendAsync(request, HttpCompletionOption.ResponseHeadersRead, ct)
                .ConfigureAwait(false);

            response.EnsureSuccessStatusCode();

            var contentLength = response.Content.Headers.ContentLength ?? task.TotalBytes;
            task.TotalBytes = contentLength;

            var tempFilePath = task.TargetFilePath + ".part";
            var directory = Path.GetDirectoryName(task.TargetFilePath);
            if (!string.IsNullOrWhiteSpace(directory))
            {
                Directory.CreateDirectory(directory);
            }

            await using var contentStream = await response.Content.ReadAsStreamAsync(ct).ConfigureAwait(false);
            await using var fileStream = new FileStream(
                tempFilePath,
                FileMode.Create,
                FileAccess.Write,
                FileShare.None,
                bufferSize: 81920,
                useAsync: true);

            var buffer = new byte[81920];
            long totalRead = 0;
            var lastSampleTime = DateTime.UtcNow;
            long lastSampleBytes = 0;

            int bytesRead;
            while ((bytesRead = await contentStream.ReadAsync(buffer.AsMemory(0, buffer.Length), ct).ConfigureAwait(false)) > 0)
            {
                await fileStream.WriteAsync(buffer.AsMemory(0, bytesRead), ct).ConfigureAwait(false);
                totalRead += bytesRead;
                task.DownloadedBytes = totalRead;

                if (contentLength.HasValue && contentLength.Value > 0)
                {
                    task.ProgressPercent = Math.Clamp((double)totalRead / contentLength.Value * 100.0, 0, 100);
                }

                var now = DateTime.UtcNow;
                var elapsed = (now - lastSampleTime).TotalSeconds;
                if (elapsed >= 0.35)
                {
                    task.BytesPerSecond = (totalRead - lastSampleBytes) / elapsed;
                    lastSampleTime = now;
                    lastSampleBytes = totalRead;
                }
            }

            await fileStream.FlushAsync(ct).ConfigureAwait(false);
            fileStream.Close();

            if (File.Exists(task.TargetFilePath))
            {
                File.Delete(task.TargetFilePath);
            }

            File.Move(tempFilePath, task.TargetFilePath);

            task.DownloadedBytes = totalRead;
            task.TotalBytes ??= totalRead;
            task.ProgressPercent = 100.0;
            task.BytesPerSecond = 0;
            task.CompletedAt = DateTimeOffset.UtcNow;
            task.Status = DownloadStatus.Completed;

            await PersistTaskAsync(task, CancellationToken.None).ConfigureAwait(false);
            TaskCompleted?.Invoke(this, task);

            _logger.LogInformation("Скачивание завершено: {FileName} ({TaskId}).", task.FileName, task.Id);
        }
        catch (OperationCanceledException) when (task.CancellationTokenSource?.IsCancellationRequested == true)
        {
            CleanupPartialFile(task.TargetFilePath + ".part");
            task.Status = DownloadStatus.Canceled;
            task.BytesPerSecond = 0;
            task.ErrorMessage = "Скачивание отменено.";
            await PersistTaskAsync(task, CancellationToken.None).ConfigureAwait(false);
        }
        catch (OperationCanceledException) when (appStoppingToken.IsCancellationRequested)
        {
            task.Status = DownloadStatus.Canceled;
            task.BytesPerSecond = 0;
            task.ErrorMessage = "Скачивание прервано при закрытии приложения.";
            await PersistTaskAsync(task, CancellationToken.None).ConfigureAwait(false);
        }
        catch (Exception ex)
        {
            CleanupPartialFile(task.TargetFilePath + ".part");
            task.Status = DownloadStatus.Failed;
            task.BytesPerSecond = 0;
            task.ErrorMessage = ex.Message;
            await PersistTaskAsync(task, CancellationToken.None).ConfigureAwait(false);

            _logger.LogError(ex, "Ошибка скачивания {FileName} ({TaskId}).", task.FileName, task.Id);
        }
    }

    private async Task PersistTaskAsync(DownloadTask task, CancellationToken cancellationToken)
    {
        try
        {
            await using var db = await _dbContextFactory.CreateDbContextAsync(cancellationToken).ConfigureAwait(false);
            var existing = await db.DownloadHistory.FindAsync([task.Id], cancellationToken).ConfigureAwait(false);

            if (existing is null)
            {
                db.DownloadHistory.Add(task);
            }
            else
            {
                db.Entry(existing).CurrentValues.SetValues(task);
            }

            await db.SaveChangesAsync(cancellationToken).ConfigureAwait(false);
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "Не удалось сохранить состояние задачи скачивания {TaskId} в БД.", task.Id);
        }
    }

    private void EnsureConcurrencyLimit(int desiredLimit)
    {
        var clamped = Math.Clamp(desiredLimit, 1, 16);
        if (clamped == _currentMaxConcurrency)
        {
            return;
        }

        var oldLimiter = _concurrencyLimiter;
        _currentMaxConcurrency = clamped;
        _concurrencyLimiter = new SemaphoreSlim(clamped, clamped);
        oldLimiter.Dispose();
    }

    private static void CleanupPartialFile(string partialPath)
    {
        try
        {
            if (File.Exists(partialPath))
            {
                File.Delete(partialPath);
            }
        }
        catch
        {
            // Игнорируем ошибки очистки временного файла
        }
    }

    private static string SanitizeFileName(string fileName)
    {
        var invalidChars = Path.GetInvalidFileNameChars();
        var cleaned = new string(fileName.Select(ch => invalidChars.Contains(ch) ? '_' : ch).ToArray()).Trim();
        return string.IsNullOrWhiteSpace(cleaned) ? "media_file" : cleaned;
    }

    private static string GuessExtension(Media media) => media.Kind switch
    {
        MediaKind.Gif => ".gif",
        MediaKind.Video => ".mp4",
        _ => ".jpg"
    };

    private static string GetUniqueFilePath(string fullPath)
    {
        if (!File.Exists(fullPath))
        {
            return fullPath;
        }

        var dir = Path.GetDirectoryName(fullPath) ?? string.Empty;
        var nameWithoutExt = Path.GetFileNameWithoutExtension(fullPath);
        var ext = Path.GetExtension(fullPath);

        int counter = 1;
        string candidate;
        do
        {
            candidate = Path.Combine(dir, $"{nameWithoutExt} ({counter}){ext}");
            counter++;
        } while (File.Exists(candidate));

        return candidate;
    }

    public void Dispose()
    {
        _disposeCts.Cancel();
        _queueSignal.Release();

        try
        {
            _workerTask.Wait(TimeSpan.FromSeconds(2));
        }
        catch
        {
            // Игнорируем таймаут при завершении работы
        }

        foreach (var task in _tasks)
        {
            task.CancellationTokenSource?.Dispose();
        }

        _concurrencyLimiter.Dispose();
        _queueSignal.Dispose();
        _disposeCts.Dispose();
    }
}