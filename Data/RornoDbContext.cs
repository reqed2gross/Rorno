using Microsoft.EntityFrameworkCore;
using Rorno.Models;
using System.Reflection.Emit;

namespace Rorno.Data;

public sealed class RornoDbContext : DbContext
{
    public RornoDbContext(DbContextOptions<RornoDbContext> options)
        : base(options)
    {
    }

    public DbSet<LibraryItem> LibraryItems => Set<LibraryItem>();

    public DbSet<DownloadTask> DownloadHistory => Set<DownloadTask>();

    protected override void OnModelCreating(ModelBuilder modelBuilder)
    {
        base.OnModelCreating(modelBuilder);

        modelBuilder.Entity<LibraryItem>(entity =>
        {
            entity.ToTable("LibraryItems");
            entity.HasKey(e => e.Id);
            entity.Property(e => e.PostId).HasMaxLength(128);
            entity.Property(e => e.PostTitle).HasMaxLength(512);
            entity.Property(e => e.FileName).HasMaxLength(512).IsRequired();
            entity.Property(e => e.FilePath).HasMaxLength(1024).IsRequired();
            entity.Property(e => e.PreviewPath).HasMaxLength(1024);
            entity.Property(e => e.SourceName).HasMaxLength(128);
            entity.HasIndex(e => e.FilePath).IsUnique();
            entity.HasIndex(e => e.AddedAt);
        });

        modelBuilder.Entity<DownloadTask>(entity =>
        {
            entity.ToTable("DownloadHistory");
            entity.HasKey(e => e.Id);
            entity.Property(e => e.PostId).HasMaxLength(128);
            entity.Property(e => e.MediaId).HasMaxLength(128);
            entity.Property(e => e.SourceUrl).HasMaxLength(2048).IsRequired();
            entity.Property(e => e.FileName).HasMaxLength(512).IsRequired();
            entity.Property(e => e.TargetFilePath).HasMaxLength(1024).IsRequired();
            entity.Property(e => e.ErrorMessage).HasMaxLength(2048);

            // Служебный токен отмены в памяти не должен храниться в таблице БД
            entity.Ignore(e => e.CancellationTokenSource);

            entity.HasIndex(e => e.CreatedAt);
            entity.HasIndex(e => e.Status);
        });
    }
}