#ifndef DATABASEMANAGER_H
#define DATABASEMANAGER_H

#include <QObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QList>
#include <QString>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>
#include <QDebug>
#include <QDateTime>

struct UserInfo {
    int id;
    QString username;
    QString account;
    int loginStatus;
};

// 分享信息结构体
struct ShareInfo {
    QString shareCode;
    QString ownerAccount;
    QString fileName;
    QString filePath;
    QDateTime createdTime;
};

struct FileInfo {
    QString fileName;
    QString filePath;
    QString fileType; // 根据扩展名判断：image, video, other
};

class DatabaseManager : public QObject
{
    Q_OBJECT

public:
    static DatabaseManager& instance();

    // 数据库初始化和管理
    bool initialize(const QString& dbPath = "D:/NetSharingServer/SharingDataBase.db");
    bool isOpen() const { return m_database.isOpen(); }
    void close();

    // 备份管理
    bool backupUserFile(const QString &account, const QString &filename);
    bool deleteBackupFile(const QString &account, const QString &filename);
    bool renameBackupFile(const QString &account, const QString &oldName, const QString &newName);

    // 回收站管理
    QString getRecycleBinPath(const QString &account) const;
    QString getRecycledFilePath(const QString &account, const QString &filename, const QString &timestamp = "") const;
    bool moveToRecycleBin(const QString &account, const QString &filename);
    bool restoreFromRecycleBin(const QString &account, const QString &filename);
    bool permanentlyDeleteFromRecycleBin(const QString &account, const QString &filename);
    QList<FileInfo> getRecycleBinFiles(const QString &account);
    bool emptyRecycleBin(const QString &account);
    bool cleanExpiredRecycleBinFiles(const QString &account, int daysToKeep = 30);  // 清理超过指定天数的回收站文件


    // 用户管理
    QList<UserInfo> getAllUsers();
    UserInfo getUserByAccount(const QString &account);
    bool updateUserStatus(const QString &account, int status);
    bool addUser(const QString &username, const QString &account, const QString &password);
    bool setUserOnline(const QString &account);
    bool setUserOffline(const QString &account);
    bool isAccountExist(const QString &account);
    bool validateUser(const QString &account, const QString &password);

    // 文件管理
    QString getServerBasePath() const { return "D:/NetSharingServer"; }
    QString getUserFolderPath(const QString &account) const;
    bool createUserFolder(const QString &account);
    QList<FileInfo> getUserFiles(const QString &account);

    // 安全查询
    QSqlQuery executeQuery(const QString& sql);
    bool executePreparedQuery(const QString& sql, const QVariantMap& params = QVariantMap());


    void emitUserFilesChanged(const QString &account);


    // 分享管理
    QString createShare(const QString& ownerAccount, const QString& fileName, const QString& filePath);
    ShareInfo getShareByCode(const QString& shareCode);
    QList<ShareInfo> getUserShares(const QString& ownerAccount);
    bool cancelShare(const QString& shareCode);
    bool cancelSharesByFile(const QString& ownerAccount, const QString& fileName);
    bool isShareCodeExist(const QString& code);

signals:  // 新增信号
    void userListChanged();  // 用户列表发生变化
    void userStatusChanged(); // 用户状态发生变化
    void userFilesChanged(const QString &account);  // 特定用户的文件发生变化


    void shareCreated(const QString& shareCode);
    void shareCancelled(const QString& shareCode);

private:
    explicit DatabaseManager(QObject *parent = nullptr);
    ~DatabaseManager();

    // 禁止拷贝
    DatabaseManager(const DatabaseManager&) = delete;
    DatabaseManager& operator=(const DatabaseManager&) = delete;

    // 内部方法
    bool openDatabase();
    bool createTables();
    QString generateSalt() const;
    QString hashPassword(const QString& password, const QString& salt) const;

    QSqlDatabase m_database;
    QString m_dbPath;
    mutable QMutex m_dbMutex;
    bool m_initialized;


    QString generateShareCode();
};

#endif // DATABASEMANAGER_H
