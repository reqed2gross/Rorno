using System.IO;
using Microsoft.EntityFrameworkCore;
using Rorno.Models;

namespace Rorno.Data;

public sealed class RornoDbContext : DbContext
{
    public RornoDbContext(DbContextOptions<RornoDbContext> options)
        : base(options)
    {
    }

    public DbSet<LibraryItem> LibraryItems => Set<LibraryItem>();

    public DbSet<DownloadTask> DownloadTasks => Set<DownloadTask>();

    public static string GetDatabasePath()
    {
        var appData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        var folder = Path.Combine(appData, "Rorno");
        Directory.CreateDirectory(folder);
        return Path.Combine(folder, "rorno.db");
    }

    protected override void OnModelCreating(ModelBuilder modelBuilder)
    {
        base.OnModelCreating(modelBuilder);

        modelBuilder.Entity<LibraryItem>(entity =>
        {
            entity.HasKey(e => e.Id);
            entity.HasIndex(e => e.FilePath);
            entity.HasIndex(e => e.AddedAt);
        });

        modelBuilder.Entity<DownloadTask>(entity =>
        {
            entity.HasKey(e => e.Id);
            entity.Ignore(e => e.CancellationTokenSource);
            entity.HasIndex(e => e.Status);
            entity.HasIndex(e => e.CreatedAt);
        });
    }
}