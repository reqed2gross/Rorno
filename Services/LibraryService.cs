using System.IO;
using Microsoft.EntityFrameworkCore;
using Microsoft.Extensions.Logging;
using Rorno.Data;
using Rorno.Helpers;
using Rorno.Models;

namespace Rorno.Services;

public sealed class LibraryService
{
    private readonly RornoDbContext _dbContext;
    private readonly ILogger<LibraryService> _logger;

    public LibraryService(RornoDbContext dbContext, ILogger<LibraryService> logger)
    {
        _dbContext = dbContext ?? throw new ArgumentNullException(nameof(dbContext));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
    }

    public async Task<List<LibraryItem>> GetItemsAsync(
        MediaKind? kindFilter = null,
        string? searchQuery = null,
        CancellationToken cancellationToken = default)
    {
        var query = _dbContext.LibraryItems.AsQueryable();

        if (kindFilter.HasValue)
        {
            query = query.Where(i => i.Kind == kindFilter.Value);
        }

        if (!string.IsNullOrWhiteSpace(searchQuery))
        {
            var term = searchQuery.Trim().ToLowerInvariant();
            query = query.Where(i =>
                i.Title.ToLower().Contains(term) ||
                i.FileName.ToLower().Contains(term) ||
                i.SourceName.ToLower().Contains(term));
        }

        return await query
            .OrderByDescending(i => i.AddedAt)
            .ToListAsync(cancellationToken);
    }

    public async Task<LibraryItem> AddFromDownloadAsync(
        DownloadTask task,
        string? postTitle = null,
        string? sourceName = null,
        CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(task);

        var filePath = task.TargetFilePath;
        var fileSize = File.Exists(filePath)
            ? new FileInfo(filePath).Length
            : task.DownloadedBytes;

        var resolvedKind = task.MediaKind != default
            ? task.MediaKind
            : MediaTypeHelper.DetectFromPathOrUrl(filePath);

        var existing = await _dbContext.LibraryItems
            .FirstOrDefaultAsync(i => i.FilePath == filePath, cancellationToken);

        if (existing is not null)
        {
            existing.FileSizeBytes = fileSize;
            existing.AddedAt = DateTimeOffset.UtcNow;
            await _dbContext.SaveChangesAsync(cancellationToken);
            return existing;
        }

        var item = new LibraryItem
        {
            PostId = task.PostId,
            MediaId = task.MediaId,
            Title = string.IsNullOrWhiteSpace(postTitle)
                ? Path.GetFileNameWithoutExtension(filePath)
                : postTitle,
            PostTitle = string.IsNullOrWhiteSpace(postTitle)
                ? Path.GetFileNameWithoutExtension(filePath)
                : postTitle,
            FileName = Path.GetFileName(filePath),
            FilePath = filePath,
            LocalPath = filePath,
            PreviewPath = resolvedKind == MediaKind.Image ? filePath : task.TargetFilePath,
            Kind = resolvedKind,
            MediaKind = resolvedKind,
            FileSizeBytes = fileSize,
            AddedAt = DateTimeOffset.UtcNow,
            SourceName = sourceName ?? "Rorno"
        };

        await _dbContext.LibraryItems.AddAsync(item, cancellationToken);
        await _dbContext.SaveChangesAsync(cancellationToken);

        return item;
    }

    public async Task DeleteItemAsync(
        string itemId,
        bool deleteFileFromDisk = false,
        CancellationToken cancellationToken = default)
    {
        if (string.IsNullOrWhiteSpace(itemId))
        {
            return;
        }

        var parsedId = int.TryParse(itemId, out var numericId) ? numericId : -1;

        var item = await _dbContext.LibraryItems
            .FirstOrDefaultAsync(
                i => (parsedId >= 0 && i.Id == parsedId) || i.MediaId == itemId,
                cancellationToken);

        if (item is null)
        {
            return;
        }

        if (deleteFileFromDisk && !string.IsNullOrWhiteSpace(item.FilePath) && File.Exists(item.FilePath))
        {
            try
            {
                File.Delete(item.FilePath);
            }
            catch (Exception ex)
            {
                _logger.LogWarning(ex, "Не удалось удалить файл с диска: {FilePath}", item.FilePath);
            }
        }

        _dbContext.LibraryItems.Remove(item);
        await _dbContext.SaveChangesAsync(cancellationToken);
    }

    public async Task DeleteItemByIdAsync(
        int id,
        bool deleteFileFromDisk = false,
        CancellationToken cancellationToken = default)
    {
        await DeleteItemAsync(id.ToString(), deleteFileFromDisk, cancellationToken);
    }
}