using System.Collections.ObjectModel;
using System.IO;
using Microsoft.EntityFrameworkCore;
using Microsoft.Extensions.Logging;
using Rorno.Data;
using Rorno.Models;

namespace Rorno.Services;

public sealed class LibraryService : ILibraryService
{
    private readonly IDbContextFactory<RornoDbContext> _dbContextFactory;
    private readonly ILogger<LibraryService> _logger;
    private readonly ObservableCollection<LibraryItem> _items = [];

    public LibraryService(
        IDbContextFactory<RornoDbContext> dbContextFactory,
        ILogger<LibraryService> logger)
    {
        _dbContextFactory = dbContextFactory ?? throw new ArgumentNullException(nameof(dbContextFactory));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
        Items = new ReadOnlyObservableCollection<LibraryItem>(_items);
    }

    public ReadOnlyObservableCollection<LibraryItem> Items { get; }

    public async Task LoadAsync(CancellationToken cancellationToken = default)
    {
        await using var db = await _dbContextFactory.CreateDbContextAsync(cancellationToken).ConfigureAwait(false);
        var items = await db.LibraryItems
            .OrderByDescending(x => x.AddedAt)
            .ToListAsync(cancellationToken)
            .ConfigureAwait(false);

        _items.Clear();
        foreach (var item in items)
        {
            _items.Add(item);
        }

        _logger.LogInformation("Загружено элементов библиотеки: {Count}.", _items.Count);
    }

    public async Task<LibraryItem> AddOrUpdateAsync(
        DownloadTask completedTask,
        Post? post = null,
        CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(completedTask);

        await using var db = await _dbContextFactory.CreateDbContextAsync(cancellationToken).ConfigureAwait(false);

        var existing = await db.LibraryItems
            .FirstOrDefaultAsync(x => x.FilePath == completedTask.TargetFilePath, cancellationToken)
            .ConfigureAwait(false);

        long actualSize = completedTask.DownloadedBytes > 0
            ? completedTask.DownloadedBytes
            : (File.Exists(completedTask.TargetFilePath) ? new FileInfo(completedTask.TargetFilePath).Length : 0);

        if (existing is not null)
        {
            existing.PostId = !string.IsNullOrWhiteSpace(post?.Id) ? post.Id : existing.PostId;
            existing.PostTitle = !string.IsNullOrWhiteSpace(post?.Title) ? post.Title : existing.PostTitle;
            existing.FileName = completedTask.FileName;
            existing.MediaKind = completedTask.MediaKind;
            existing.FileSizeBytes = actualSize;
            existing.AddedAt = DateTimeOffset.UtcNow;
            existing.SourceName = !string.IsNullOrWhiteSpace(post?.SourceName) ? post.SourceName : existing.SourceName;

            if (string.IsNullOrWhiteSpace(existing.PreviewPath) && completedTask.MediaKind != MediaKind.Video)
            {
                existing.PreviewPath = completedTask.TargetFilePath;
            }

            await db.SaveChangesAsync(cancellationToken).ConfigureAwait(false);

            var currentIndex = _items.IndexOf(_items.FirstOrDefault(x => x.Id == existing.Id)!);
            if (currentIndex >= 0)
            {
                _items.RemoveAt(currentIndex);
            }

            _items.Insert(0, existing);
            _logger.LogInformation("Обновлён элемент библиотеки: {FileName} ({Id}).", existing.FileName, existing.Id);
            return existing;
        }

        var previewPath = completedTask.MediaKind == MediaKind.Video
            ? (post?.MediaItems.FirstOrDefault(m => m.Id == completedTask.MediaId)?.PreviewUrl ?? string.Empty)
            : completedTask.TargetFilePath;

        var newItem = new LibraryItem
        {
            PostId = completedTask.PostId,
            PostTitle = post?.Title ?? string.Empty,
            FileName = completedTask.FileName,
            FilePath = completedTask.TargetFilePath,
            PreviewPath = previewPath,
            MediaKind = completedTask.MediaKind,
            FileSizeBytes = actualSize,
            AddedAt = DateTimeOffset.UtcNow,
            SourceName = post?.SourceName ?? string.Empty
        };

        db.LibraryItems.Add(newItem);
        await db.SaveChangesAsync(cancellationToken).ConfigureAwait(false);

        _items.Insert(0, newItem);
        _logger.LogInformation("Добавлен новый элемент в библиотеку: {FileName} ({Id}).", newItem.FileName, newItem.Id);
        return newItem;
    }

    public async Task RemoveAsync(string itemId, bool deletePhysicalFile = false, CancellationToken cancellationToken = default)
    {
        if (string.IsNullOrWhiteSpace(itemId))
        {
            return;
        }

        await using var db = await _dbContextFactory.CreateDbContextAsync(cancellationToken).ConfigureAwait(false);
        var entity = await db.LibraryItems.FindAsync([itemId], cancellationToken).ConfigureAwait(false);
        if (entity is null)
        {
            return;
        }

        if (deletePhysicalFile && !string.IsNullOrWhiteSpace(entity.FilePath) && File.Exists(entity.FilePath))
        {
            try
            {
                File.Delete(entity.FilePath);
                _logger.LogInformation("Удалён файл с диска: {FilePath}.", entity.FilePath);
            }
            catch (Exception ex)
            {
                _logger.LogWarning(ex, "Не удалось удалить файл с диска: {FilePath}.", entity.FilePath);
            }
        }

        db.LibraryItems.Remove(entity);
        await db.SaveChangesAsync(cancellationToken).ConfigureAwait(false);

        var uiItem = _items.FirstOrDefault(x => x.Id == itemId);
        if (uiItem is not null)
        {
            _items.Remove(uiItem);
        }

        _logger.LogInformation("Удалён элемент библиотеки: {ItemId}.", itemId);
    }
}