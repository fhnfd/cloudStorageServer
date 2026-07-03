#include "FileBackupManager.h"
#include <QFile>
#include <QFileInfo>
#include <QDebug>
#include <QDateTime>
#include <QCoreApplication>

FileBackupManager::FileBackupManager(QObject *parent)
    : QObject(parent)
    , m_initialized(false)
{
}

FileBackupManager::~FileBackupManager()
{
}

FileBackupManager& FileBackupManager::instance()
{
    static FileBackupManager instance;
    return instance;
}

bool FileBackupManager::initialize(const QString& backupBasePath)
{
    QMutexLocker locker(&m_mutex);

    if (m_initialized) {
        qDebug() << "[Backup] Already initialized";
        return true;
    }

    if (!backupBasePath.isEmpty()) {
        m_backupBasePath = backupBasePath;
    }

    qDebug() << "[Backup] Initializing backup manager at:" << m_backupBasePath;

    if (!ensureBackupDirExists()) {
        qDebug() << "[Backup] Failed to create backup directory";
        return false;
    }

    m_initialized = true;
    qDebug() << "[Backup] Backup manager initialized successfully";
    return true;
}

bool FileBackupManager::ensureBackupDirExists()
{
    QDir backupDir(m_backupBasePath);
    if (!backupDir.exists()) {
        if (!backupDir.mkpath(".")) {
            qDebug() << "[Backup] Failed to create backup base directory:" << m_backupBasePath;
            return false;
        }
        qDebug() << "[Backup] Created backup base directory:" << m_backupBasePath;
    }
    return true;
}

QString FileBackupManager::getUserBackupPath(const QString& account) const
{
    return QString("%1/UserData/%2").arg(m_backupBasePath).arg(account);
}

QString FileBackupManager::getBackupFilePath(const QString& account, const QString& filename) const
{
    return getUserBackupPath(account) + "/" + filename;
}

bool FileBackupManager::createUserBackupFolder(const QString& account)
{
    QString backupPath = getUserBackupPath(account);
    QDir dir;

    if (!dir.exists(backupPath)) {
        bool success = dir.mkpath(backupPath);
        qDebug() << "[Backup] Created backup folder for" << account << ":" << (success ? "success" : "failed");
        return success;
    }
    return true;
}

bool FileBackupManager::backupFile(const QString& account, const QString& filename, const QString& sourcePath)
{
    QMutexLocker locker(&m_mutex);

    if (!m_initialized) {
        qDebug() << "[Backup] Backup manager not initialized";
        return false;
    }

    // 确保用户备份目录存在
    if (!createUserBackupFolder(account)) {
        emit backupError(account, filename, "Failed to create backup folder");
        return false;
    }

    QString backupPath = getBackupFilePath(account, filename);

    // 检查源文件是否存在
    if (!QFile::exists(sourcePath)) {
        qDebug() << "[Backup] Source file does not exist:" << sourcePath;
        return false;
    }

    // 检查源文件大小，确保是完整文件
    QFileInfo sourceInfo(sourcePath);
    if (sourceInfo.size() == 0) {
        qDebug() << "[Backup] Source file is empty, skipping backup:" << filename;
        return false;
    }

    // 如果备份文件已存在，先删除再复制（确保备份是最新版本）
    if (QFile::exists(backupPath)) {
        if (!QFile::remove(backupPath)) {
            qDebug() << "[Backup] Failed to remove existing backup:" << backupPath;
            emit backupError(account, filename, "Failed to remove existing backup");
            return false;
        }
        qDebug() << "[Backup] Removed existing backup for:" << filename;
    }

    // 复制文件
    if (QFile::copy(sourcePath, backupPath)) {
        qDebug() << "[Backup] Backed up file:" << filename << "for user" << account
                 << "size:" << sourceInfo.size() << "bytes";
        emit backupCreated(account, filename);
        return true;
    } else {
        QString error = QString("Failed to copy file from %1 to %2").arg(sourcePath).arg(backupPath);
        qDebug() << "[Backup]" << error;
        emit backupError(account, filename, error);
        return false;
    }
}

bool FileBackupManager::deleteBackupFile(const QString& account, const QString& filename)
{
    QMutexLocker locker(&m_mutex);

    if (!m_initialized) {
        return false;
    }

    QString backupPath = getBackupFilePath(account, filename);

    if (QFile::exists(backupPath)) {
        if (QFile::remove(backupPath)) {
            qDebug() << "[Backup] Deleted backup file:" << filename << "for user" << account;
            emit backupDeleted(account, filename);
            return true;
        } else {
            qDebug() << "[Backup] Failed to delete backup file:" << backupPath;
            return false;
        }
    }

    return true; // 文件不存在，视为成功
}

bool FileBackupManager::renameBackupFile(const QString& account, const QString& oldName, const QString& newName)
{
    QMutexLocker locker(&m_mutex);

    if (!m_initialized) {
        return false;
    }

    QString oldBackupPath = getBackupFilePath(account, oldName);
    QString newBackupPath = getBackupFilePath(account, newName);

    if (!QFile::exists(oldBackupPath)) {
        qDebug() << "[Backup] Backup file does not exist, skipping rename:" << oldName;
        return true; // 没有备份文件，不需要重命名
    }

    if (QFile::rename(oldBackupPath, newBackupPath)) {
        qDebug() << "[Backup] Renamed backup file:" << oldName << "->" << newName << "for user" << account;
        return true;
    } else {
        qDebug() << "[Backup] Failed to rename backup file:" << oldName << "->" << newName;
        return false;
    }
}

bool FileBackupManager::restoreFile(const QString& account, const QString& filename)
{
    QMutexLocker locker(&m_mutex);

    if (!m_initialized) {
        return false;
    }

    QString backupPath = getBackupFilePath(account, filename);

    if (!QFile::exists(backupPath)) {
        qDebug() << "[Backup] Backup file does not exist:" << filename;
        return false;
    }

    // 这里需要知道原始文件路径，由调用者提供或从配置获取
    qDebug() << "[Backup] Restore requested for file:" << filename;
    // 实际恢复操作由调用者完成
    return true;
}

bool FileBackupManager::backupExists(const QString& account, const QString& filename) const
{
    if (!m_initialized) {
        return false;
    }

    QString backupPath = getBackupFilePath(account, filename);
    return QFile::exists(backupPath);
}

QDateTime FileBackupManager::getBackupTime(const QString& account, const QString& filename) const
{
    if (!m_initialized) {
        return QDateTime();
    }

    QString backupPath = getBackupFilePath(account, filename);
    QFileInfo fileInfo(backupPath);

    if (fileInfo.exists()) {
        return fileInfo.lastModified();
    }

    return QDateTime();
}

bool FileBackupManager::syncUserFolder(const QString& account)
{
    QMutexLocker locker(&m_mutex);

    if (!m_initialized) {
        return false;
    }

    // 获取原始用户目录和备份目录
    DatabaseManager& db = DatabaseManager::instance();
    QString userFolderPath = db.getUserFolderPath(account);
    QString backupFolderPath = getUserBackupPath(account);

    QDir userDir(userFolderPath);
    QDir backupDir(backupFolderPath);

    if (!userDir.exists()) {
        qDebug() << "[Backup] User folder does not exist:" << userFolderPath;
        return false;
    }

    // 确保备份目录存在
    if (!backupDir.exists()) {
        backupDir.mkpath(".");
    }

    // 获取用户目录中的所有文件
    QStringList files = userDir.entryList(QDir::Files | QDir::NoDotAndDotDot);

    // 同步每个文件
    for (const QString& filename : files) {
        QString sourcePath = userDir.filePath(filename);
        QString backupPath = backupDir.filePath(filename);

        // 如果备份文件不存在或源文件更新，则复制
        if (!QFile::exists(backupPath)) {
            QFile::copy(sourcePath, backupPath);
            qDebug() << "[Backup] Synced new file:" << filename;
        } else {
            QFileInfo sourceInfo(sourcePath);
            QFileInfo backupInfo(backupPath);

            if (sourceInfo.lastModified() > backupInfo.lastModified()) {
                QFile::remove(backupPath);
                QFile::copy(sourcePath, backupPath);
                qDebug() << "[Backup] Updated backup for:" << filename;
            }
        }
    }

    // 检查备份目录中是否有需要删除的文件
    QStringList backupFiles = backupDir.entryList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QString& filename : backupFiles) {
        if (!files.contains(filename)) {
            QFile::remove(backupDir.filePath(filename));
            qDebug() << "[Backup] Removed orphan backup:" << filename;
        }
    }

    qDebug() << "[Backup] Synced user folder for" << account << "-" << files.size() << "files";
    return true;
}
