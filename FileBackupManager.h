#ifndef FILEBACKUPMANAGER_H
#define FILEBACKUPMANAGER_H

#include <QObject>
#include <QString>
#include <QDir>
#include <QFileSystemWatcher>
#include <QMap>
#include <QDateTime>
#include <QMutex>
#include "DatabaseManager.h"

class FileBackupManager : public QObject
{
    Q_OBJECT

public:
    static FileBackupManager& instance();

    // 初始化备份目录
    bool initialize(const QString& backupBasePath = "D:/NetSharingServer/Backup");

    // 为用户创建备份目录
    bool createUserBackupFolder(const QString& account);

    // 备份文件操作
    bool backupFile(const QString& account, const QString& filename, const QString& sourcePath);
    bool deleteBackupFile(const QString& account, const QString& filename);
    bool renameBackupFile(const QString& account, const QString& oldName, const QString& newName);

    // 恢复文件
    bool restoreFile(const QString& account, const QString& filename);

    // 获取备份路径
    QString getUserBackupPath(const QString& account) const;
    QString getBackupFilePath(const QString& account, const QString& filename) const;

    // 检查备份是否存在
    bool backupExists(const QString& account, const QString& filename) const;

    // 获取备份时间
    QDateTime getBackupTime(const QString& account, const QString& filename) const;

    // 同步整个用户目录
    bool syncUserFolder(const QString& account);

signals:
    void backupCreated(const QString& account, const QString& filename);
    void backupDeleted(const QString& account, const QString& filename);
    void backupError(const QString& account, const QString& filename, const QString& error);

private:
    explicit FileBackupManager(QObject *parent = nullptr);
    ~FileBackupManager();

    FileBackupManager(const FileBackupManager&) = delete;
    FileBackupManager& operator=(const FileBackupManager&) = delete;

    bool ensureBackupDirExists();
    QString getRelativePath(const QString& fullPath) const;
    void copyFile(const QString& source, const QString& dest);
    void removeDirectoryRecursively(const QString& path);

    QString m_backupBasePath;
    QMutex m_mutex;
    bool m_initialized;
};

#endif // FILEBACKUPMANAGER_H
