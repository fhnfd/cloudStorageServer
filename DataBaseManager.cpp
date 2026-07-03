#include "DatabaseManager.h"
#include <QDir>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QRandomGenerator>
#include <QDateTime>
#include "FileBackupManager.h"
#include <QRandomGenerator>

DatabaseManager::DatabaseManager(QObject *parent)
    : QObject(parent)
    , m_initialized(false)
{
    m_dbPath = "D:/NetSharingServer/SharingDataBase.db";
}

DatabaseManager::~DatabaseManager()
{
    close();
}

DatabaseManager& DatabaseManager::instance()
{
    static DatabaseManager instance;
    return instance;
}

bool DatabaseManager::initialize(const QString& dbPath)
{
    QMutexLocker locker(&m_dbMutex);

    if (m_initialized) {
        qDebug() << "[DB] Database already initialized";
        return true;
    }

    if (!dbPath.isEmpty()) {
        m_dbPath = dbPath;
    }

    qDebug() << "[DB] Initializing database at:" << m_dbPath;

    // 创建目录
    QDir dbDir = QFileInfo(m_dbPath).absoluteDir();
    if (!dbDir.exists()) {
        if (!dbDir.mkpath(".")) {
            qDebug() << "[DB ERROR] Failed to create database directory:" << dbDir.path();
            return false;
        }
        qDebug() << "[DB] Created database directory:" << dbDir.path();
    }

    return openDatabase();
}

bool DatabaseManager::openDatabase()
{
    if (m_database.isOpen()) {
        return true;
    }

    // 使用唯一的连接名
    QString connectionName = "NetSharingDB_Main";

    // 检查是否已经存在连接，如果存在则移除
    if (QSqlDatabase::contains(connectionName)) {
        QSqlDatabase::removeDatabase(connectionName);
    }

    m_database = QSqlDatabase::addDatabase("QSQLITE", connectionName);
    m_database.setDatabaseName(m_dbPath);

    if (!m_database.open()) {
        qDebug() << "[DB ERROR] Failed to open database:" << m_database.lastError().text();
        return false;
    }

    qDebug() << "[DB] Database opened successfully";

    // 设置SQLite参数
    QSqlQuery query(m_database);
    if (!query.exec("PRAGMA journal_mode = WAL")) {
        qDebug() << "[DB WARNING] Failed to set WAL mode:" << query.lastError().text();
    }
    query.exec("PRAGMA synchronous = NORMAL");
    query.exec("PRAGMA foreign_keys = ON");
    query.exec("PRAGMA busy_timeout = 5000");
    query.exec("PRAGMA cache_size = 10000");

    // 创建表
    if (!createTables()) {
        m_database.close();
        return false;
    }

    m_initialized = true;
    qDebug() << "[DB] Database initialized successfully";
    return true;
}

bool DatabaseManager::createTables()
{
    QSqlQuery query(m_database);

    //users 表
    bool success = query.exec(
        "CREATE TABLE IF NOT EXISTS users ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "username TEXT NOT NULL,"
        "account TEXT UNIQUE NOT NULL,"
        "password TEXT NOT NULL,"
        "login_status INTEGER DEFAULT 0,"
        "created_time TIMESTAMP DEFAULT CURRENT_TIMESTAMP"
        ")"
        );

    if (!success) {
        qDebug() << "[DB ERROR] Failed to create users table:" << query.lastError().text();
        return false;
    }

    //shares 表
    success = query.exec(
        "CREATE TABLE IF NOT EXISTS shares ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "share_code TEXT UNIQUE NOT NULL,"
        "owner_account TEXT NOT NULL,"
        "file_name TEXT NOT NULL,"
        "file_path TEXT NOT NULL,"
        "created_time TIMESTAMP DEFAULT CURRENT_TIMESTAMP,"
        "FOREIGN KEY (owner_account) REFERENCES users(account) ON DELETE CASCADE"
        ")"
        );

    if (!success) {
        qDebug() << "[DB ERROR] Failed to create shares table:" << query.lastError().text();
        return false;
    }

    // 创建索引
    query.exec("CREATE INDEX IF NOT EXISTS idx_share_code ON shares(share_code)");
    query.exec("CREATE INDEX IF NOT EXISTS idx_owner ON shares(owner_account)");

    qDebug() << "[DB] Database tables created/verified successfully";
    return true;
}

void DatabaseManager::close()
{
    QMutexLocker locker(&m_dbMutex);
    if (m_database.isOpen()) {
        m_database.close();
        m_initialized = false;
        qDebug() << "[DB] Database closed";
    }
}

QSqlQuery DatabaseManager::executeQuery(const QString& sql)
{
    QMutexLocker locker(&m_dbMutex);

    if (!m_database.isOpen() && !openDatabase()) {
        qDebug() << "[DB ERROR] Database is not open";
        return QSqlQuery();
    }

    QSqlQuery query(m_database);
    if (!query.exec(sql)) {
        qDebug() << "[DB ERROR] Query failed:" << query.lastError().text();
        qDebug() << "[DB ERROR] SQL:" << sql;
    }

    return query;
}

bool DatabaseManager::executePreparedQuery(const QString& sql, const QVariantMap& params)
{
    QMutexLocker locker(&m_dbMutex);

    if (!m_database.isOpen() && !openDatabase()) {
        qDebug() << "[DB ERROR] Database is not open";
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare(sql);

    for (auto it = params.begin(); it != params.end(); ++it) {
        query.bindValue(it.key(), it.value());
    }

    if (!query.exec()) {
        qDebug() << "[DB ERROR] Prepared query failed:" << query.lastError().text();
        qDebug() << "[DB ERROR] SQL:" << sql;
        return false;
    }

    return true;
}

QString DatabaseManager::generateSalt() const
{
    const QString possibleChars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    const int saltLength = 16;
    QString salt;

    // 使用 Qt 的随机数生成器替代 qrand
    QRandomGenerator generator(QDateTime::currentMSecsSinceEpoch());

    for (int i = 0; i < saltLength; ++i) {
        int index = generator.bounded(possibleChars.length());
        salt.append(possibleChars.at(index));
    }

    return salt;
}

QString DatabaseManager::hashPassword(const QString& password, const QString& salt) const
{
    QString data = password + salt;
    QByteArray hash = QCryptographicHash::hash(data.toUtf8(), QCryptographicHash::Sha256);
    return QString(hash.toHex());
}

// ============ 用户管理方法 ============

QList<UserInfo> DatabaseManager::getAllUsers()
{
    QList<UserInfo> users;

    QMutexLocker locker(&m_dbMutex);
    if (!m_database.isOpen() && !openDatabase()) {
        return users;
    }

    QSqlQuery query(m_database);
    if (!query.exec("SELECT id, username, account, login_status FROM users ORDER BY username")) {
        qDebug() << "[DB ERROR] Failed to get all users:" << query.lastError().text();
        return users;
    }

    while (query.next()) {
        UserInfo user;
        user.id = query.value(0).toInt();
        user.username = query.value(1).toString();
        user.account = query.value(2).toString();
        user.loginStatus = query.value(3).toInt();
        users.append(user);
    }

    qDebug() << "[DB] Retrieved" << users.size() << "users from database";
    return users;
}

UserInfo DatabaseManager::getUserByAccount(const QString &account)
{
    UserInfo user;

    QMutexLocker locker(&m_dbMutex);
    if (!m_database.isOpen() && !openDatabase()) {
        return user;
    }

    QSqlQuery query(m_database);
    query.prepare("SELECT id, username, account, login_status FROM users WHERE account = :account");
    query.bindValue(":account", account);

    if (query.exec() && query.next()) {
        user.id = query.value(0).toInt();
        user.username = query.value(1).toString();
        user.account = query.value(2).toString();
        user.loginStatus = query.value(3).toInt();
    }

    return user;
}

bool DatabaseManager::updateUserStatus(const QString &account, int status)
{
    QVariantMap params;
    params[":status"] = status;
    params[":account"] = account;

    bool success = executePreparedQuery(
        "UPDATE users SET login_status = :status WHERE account = :account",
        params
        );

    if (success) {
        qDebug() << "[DB] Updated user" << account << "status to" << status;
        emit userStatusChanged();
    }

    return success;
}

bool DatabaseManager::addUser(const QString &username, const QString &account, const QString &password)
{
    if (username.isEmpty() || account.isEmpty() || password.isEmpty()) {
        qDebug() << "[DB ERROR] Invalid user data: empty fields";
        return false;
    }

    // 检查账号是否已存在
    if (isAccountExist(account)) {
        qDebug() << "[DB ERROR] Account already exists:" << account;
        return false;
    }

    // 生成盐值和哈希密码（在实际应用中）
    // QString salt = generateSalt();
    // QString hashedPassword = hashPassword(password, salt);


    QVariantMap params;
    params[":username"] = username;
    params[":account"] = account;
    params[":password"] = password;
    // params[":password"] = hashedPassword;
    // params[":salt"] = salt;

    bool success = executePreparedQuery(
        "INSERT INTO users (username, account, password, login_status) "
        "VALUES (:username, :account, :password, 0)",
        params
        );

    if (success) {
        qDebug() << "[DB] Added new user:" << account << "(" << username << ")";

        emit userListChanged();
    }

    return success;
}

bool DatabaseManager::setUserOnline(const QString &account)
{
    return updateUserStatus(account, 1);
}

bool DatabaseManager::setUserOffline(const QString &account)
{
    return updateUserStatus(account, 0);
}

bool DatabaseManager::isAccountExist(const QString &account)
{
    QMutexLocker locker(&m_dbMutex);
    if (!m_database.isOpen() && !openDatabase()) {
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare("SELECT COUNT(*) FROM users WHERE account = :account");
    query.bindValue(":account", account);

    if (query.exec() && query.next()) {
        return query.value(0).toInt() > 0;
    }

    return false;
}

bool DatabaseManager::validateUser(const QString &account, const QString &password)
{
    QMutexLocker locker(&m_dbMutex);
    if (!m_database.isOpen() && !openDatabase()) {
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare("SELECT COUNT(*) FROM users WHERE account = :account AND password = :password");
    query.bindValue(":account", account);
    query.bindValue(":password", password);

    if (query.exec() && query.next()) {
        bool valid = query.value(0).toInt() > 0;
        qDebug() << "[DB] User validation for" << account << ":" << (valid ? "valid" : "invalid");
        return valid;
    }

    return false;
}

// ============ 文件管理方法 ============

QString DatabaseManager::getUserFolderPath(const QString &account) const
{
    return QString("%1/UserData/%2").arg(getServerBasePath()).arg(account);
}

bool DatabaseManager::createUserFolder(const QString &account)
{
    QString userFolderPath = getUserFolderPath(account);
    QDir dir;

    if (!dir.exists(userFolderPath)) {
        bool success = dir.mkpath(userFolderPath);
        qDebug() << "[DB] Created user folder for" << account << ":" << (success ? "success" : "failed");

        if (success) {
            // 同时创建备份目录
            FileBackupManager::instance().createUserBackupFolder(account);
            emitUserFilesChanged(account);
        }
        return success;
    }
    return true;
}

QList<FileInfo> DatabaseManager::getUserFiles(const QString &account)
{
    QList<FileInfo> files;
    QString userFolderPath = getUserFolderPath(account);
    QDir userDir(userFolderPath);

    // 确保用户文件夹存在
    if (!userDir.exists()) {
        createUserFolder(account);
    }

    QStringList filters;
    filters << "*.*";

    QStringList fileList = userDir.entryList(filters, QDir::Files | QDir::NoDotAndDotDot);

    foreach (const QString &fileName, fileList) {
        FileInfo fileInfo;
        fileInfo.fileName = fileName;
        fileInfo.filePath = userDir.filePath(fileName);

        QString suffix = QFileInfo(fileName).suffix().toLower();
        if (QStringList{"jpg", "jpeg", "png", "gif", "bmp", "webp"}.contains(suffix)) {
            fileInfo.fileType = "image";
        } else if (QStringList{"mp4", "avi", "mkv", "mov", "wmv", "flv", "webm"}.contains(suffix)) {
            fileInfo.fileType = "video";
        } else {
            fileInfo.fileType = "other";
        }

        files.append(fileInfo);
    }

    std::sort(files.begin(), files.end(), [](const FileInfo &a, const FileInfo &b) {
        return a.fileName < b.fileName;
    });

    qDebug() << "[DB] Retrieved" << files.size() << "files for user" << account;
    return files;
}




// ============ 发射文件变化信号的函数 ============
void DatabaseManager::emitUserFilesChanged(const QString &account)
{
    if (!account.isEmpty()) {
        qDebug() << "[DB] Emitting userFilesChanged signal for account:" << account;
        emit userFilesChanged(account);
    }
}


bool DatabaseManager::backupUserFile(const QString &account, const QString &filename)
{
    QString filePath = getUserFolderPath(account) + "/" + filename;
    return FileBackupManager::instance().backupFile(account, filename, filePath);
}

bool DatabaseManager::deleteBackupFile(const QString &account, const QString &filename)
{
    return FileBackupManager::instance().deleteBackupFile(account, filename);
}

bool DatabaseManager::renameBackupFile(const QString &account, const QString &oldName, const QString &newName)
{
    return FileBackupManager::instance().renameBackupFile(account, oldName, newName);
}

// ============ 回收站管理方法 ============

QString DatabaseManager::getRecycleBinPath(const QString &account) const
{
    return QString("%1/RecycleBin/%2").arg(getServerBasePath()).arg(account);
}

QString DatabaseManager::getRecycledFilePath(const QString &account, const QString &filename, const QString &timestamp) const
{
    QString recyclePath = getRecycleBinPath(account);
    if (timestamp.isEmpty()) {
        // 返回带时间戳的路径，用于新删除的文件
        QString timeStr = QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz");
        return QString("%1/%2_%3").arg(recyclePath).arg(timeStr).arg(filename);
    }
    return QString("%1/%2_%3").arg(recyclePath).arg(timestamp).arg(filename);
}

bool DatabaseManager::moveToRecycleBin(const QString &account, const QString &filename)
{
    QString userFolderPath = getUserFolderPath(account);
    QString sourcePath = userFolderPath + "/" + filename;

    if (!QFile::exists(sourcePath)) {
        qDebug() << "[DB] File not found for recycle bin:" << sourcePath;
        return false;
    }

    // 确保回收站目录存在
    QString recyclePath = getRecycleBinPath(account);
    QDir recycleDir;
    if (!recycleDir.exists(recyclePath)) {
        recycleDir.mkpath(recyclePath);
        qDebug() << "[DB] Created recycle bin folder for" << account;
    }

    // 生成带时间戳的目标文件名
    QString timestamp = QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz");
    QString recycledFilePath = getRecycledFilePath(account, filename, timestamp);

    // 移动文件到回收站
    if (QFile::rename(sourcePath, recycledFilePath)) {
        qDebug() << "[DB] Moved file to recycle bin:" << filename << "->" << QFileInfo(recycledFilePath).fileName();

        // 同时删除备份文件（因为文件被移到了回收站，备份也应该移动或删除）
        // 这里选择删除备份，因为回收站已经有副本了
        FileBackupManager::instance().deleteBackupFile(account, filename);

        emit userFilesChanged(account);
        return true;
    }

    qDebug() << "[DB] Failed to move file to recycle bin:" << filename;
    return false;
}

bool DatabaseManager::restoreFromRecycleBin(const QString &account, const QString &recycledFileName)
{
    QString recyclePath = getRecycleBinPath(account);
    QString recycledFilePath = recyclePath + "/" + recycledFileName;

    if (!QFile::exists(recycledFilePath)) {
        qDebug() << "[DB] Recycled file not found:" << recycledFilePath;
        return false;
    }

    // 提取原始文件名（去掉时间戳前缀）
    // 文件名格式: yyyyMMdd_HHmmss_zzz_原始文件名
    QString originalFilename = recycledFileName;
    int underscoreIndex = recycledFileName.indexOf('_');
    if (underscoreIndex != -1) {
        // 找到第二个下划线（时间戳和文件名之间）
        int secondUnderscore = recycledFileName.indexOf('_', underscoreIndex + 1);
        if (secondUnderscore != -1) {
            // 再找第三个下划线（毫秒部分）
            int thirdUnderscore = recycledFileName.indexOf('_', secondUnderscore + 1);
            if (thirdUnderscore != -1) {
                originalFilename = recycledFileName.mid(thirdUnderscore + 1);
            } else {
                originalFilename = recycledFileName.mid(secondUnderscore + 1);
            }
        } else {
            originalFilename = recycledFileName.mid(underscoreIndex + 1);
        }
    }

    QString userFolderPath = getUserFolderPath(account);
    QString targetPath = userFolderPath + "/" + originalFilename;

    // 如果目标文件已存在，添加后缀
    if (QFile::exists(targetPath)) {
        QFileInfo fileInfo(targetPath);
        QString baseName = fileInfo.completeBaseName();
        QString suffix = fileInfo.suffix();
        QString newName = QString("%1_恢复_%2.%3")
                              .arg(baseName)
                              .arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss"))
                              .arg(suffix);
        targetPath = userFolderPath + "/" + newName;
        qDebug() << "[DB] Target file exists, using new name:" << newName;
    }

    // 移动文件回用户目录
    if (QFile::rename(recycledFilePath, targetPath)) {
        qDebug() << "[DB] Restored file from recycle bin:" << recycledFileName << "->" << QFileInfo(targetPath).fileName();

        // 重新创建备份
        FileBackupManager::instance().backupFile(account, QFileInfo(targetPath).fileName(), targetPath);

        emit userFilesChanged(account);
        return true;
    }

    qDebug() << "[DB] Failed to restore file from recycle bin:" << recycledFileName;
    return false;
}

bool DatabaseManager::permanentlyDeleteFromRecycleBin(const QString &account, const QString &filename)
{
    QString recycledFilePath = getRecycleBinPath(account) + "/" + filename;

    if (!QFile::exists(recycledFilePath)) {
        qDebug() << "[DB] Recycled file not found:" << recycledFilePath;
        return false;
    }

    if (QFile::remove(recycledFilePath)) {
        qDebug() << "[DB] Permanently deleted from recycle bin:" << filename;
        emit userFilesChanged(account);
        return true;
    }

    qDebug() << "[DB] Failed to permanently delete from recycle bin:" << filename;
    return false;
}

QList<FileInfo> DatabaseManager::getRecycleBinFiles(const QString &account)
{
    QList<FileInfo> files;
    QString recyclePath = getRecycleBinPath(account);
    QDir recycleDir(recyclePath);

    if (!recycleDir.exists()) {
        return files;
    }

    QStringList fileList = recycleDir.entryList(QDir::Files | QDir::NoDotAndDotDot, QDir::Time);  // 按时间排序

    for (const QString &fileName : fileList) {
        FileInfo fileInfo;
        fileInfo.fileName = fileName;
        fileInfo.filePath = recycleDir.filePath(fileName);

        // 提取原始文件名（去掉时间戳）
        QString originalName = fileName;
        int firstUnderscore = fileName.indexOf('_');
        if (firstUnderscore != -1) {
            int secondUnderscore = fileName.indexOf('_', firstUnderscore + 1);
            if (secondUnderscore != -1) {
                int thirdUnderscore = fileName.indexOf('_', secondUnderscore + 1);
                if (thirdUnderscore != -1) {
                    originalName = fileName.mid(thirdUnderscore + 1);
                } else {
                    originalName = fileName.mid(secondUnderscore + 1);
                }
            }
        }
        fileInfo.fileType = "deleted";  // 标记为已删除的文件

        files.append(fileInfo);
    }

    qDebug() << "[DB] Retrieved" << files.size() << "files from recycle bin for user" << account;
    return files;
}

bool DatabaseManager::emptyRecycleBin(const QString &account)
{
    QString recyclePath = getRecycleBinPath(account);
    QDir recycleDir(recyclePath);

    if (!recycleDir.exists()) {
        return true;
    }

    bool success = true;
    QStringList files = recycleDir.entryList(QDir::Files | QDir::NoDotAndDotDot);

    for (const QString &file : files) {
        if (!recycleDir.remove(file)) {
            qDebug() << "[DB] Failed to delete recycled file:" << file;
            success = false;
        }
    }

    if (success) {
        // 删除空的回收站目录
        recycleDir.rmdir(recyclePath);
        qDebug() << "[DB] Emptied recycle bin for user" << account;
        emit userFilesChanged(account);
    }

    return success;
}

bool DatabaseManager::cleanExpiredRecycleBinFiles(const QString &account, int daysToKeep)
{
    QString recyclePath = getRecycleBinPath(account);
    QDir recycleDir(recyclePath);

    if (!recycleDir.exists()) {
        return true;
    }

    QDateTime expiryTime = QDateTime::currentDateTime().addDays(-daysToKeep);
    bool cleaned = false;

    QStringList files = recycleDir.entryList(QDir::Files | QDir::NoDotAndDotDot);

    for (const QString &file : files) {
        QString filePath = recycleDir.filePath(file);
        QFileInfo fileInfo(filePath);

        if (fileInfo.lastModified() < expiryTime) {
            if (recycleDir.remove(file)) {
                qDebug() << "[DB] Cleaned expired recycle bin file:" << file
                         << "(modified:" << fileInfo.lastModified().toString() << ")";
                cleaned = true;
            }
        }
    }

    if (cleaned) {
        emit userFilesChanged(account);
    }

    return cleaned;
}


// ============ 分享管理方法 ============

QString DatabaseManager::generateShareCode()
{
    const QString chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    QString code;

    for (int i = 0; i < 6; i++) {
        int index = QRandomGenerator::global()->bounded(chars.length());
        code.append(chars.at(index));
    }

    if (isShareCodeExist(code)) {
        return generateShareCode();
    }
    return code;
}

bool DatabaseManager::isShareCodeExist(const QString& code)
{
    QMutexLocker locker(&m_dbMutex);
    if (!m_database.isOpen() && !openDatabase()) {
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare("SELECT COUNT(*) FROM shares WHERE share_code = :code");
    query.bindValue(":code", code);

    if (query.exec() && query.next()) {
        return query.value(0).toInt() > 0;
    }
    return false;
}

QString DatabaseManager::createShare(const QString& ownerAccount,
                                     const QString& fileName,
                                     const QString& filePath)
{
    QString shareCode = generateShareCode();

    QMutexLocker locker(&m_dbMutex);
    if (!m_database.isOpen() && !openDatabase()) {
        return QString();
    }

    QSqlQuery query(m_database);
    query.prepare("INSERT INTO shares (share_code, owner_account, file_name, file_path) "
                  "VALUES (:share_code, :owner_account, :file_name, :file_path)");
    query.bindValue(":share_code", shareCode);
    query.bindValue(":owner_account", ownerAccount);
    query.bindValue(":file_name", fileName);
    query.bindValue(":file_path", filePath);

    if (query.exec()) {
        qDebug() << "[DB] Created share:" << shareCode << "for" << fileName;
        emit shareCreated(shareCode);
        return shareCode;
    }

    qDebug() << "[DB ERROR] Failed to create share:" << query.lastError().text();
    return QString();
}

ShareInfo DatabaseManager::getShareByCode(const QString& shareCode)
{
    ShareInfo info;

    QMutexLocker locker(&m_dbMutex);
    if (!m_database.isOpen() && !openDatabase()) {
        return info;
    }

    QSqlQuery query(m_database);
    query.prepare("SELECT share_code, owner_account, file_name, file_path, created_time "
                  "FROM shares WHERE share_code = :code");
    query.bindValue(":code", shareCode);

    if (query.exec() && query.next()) {
        info.shareCode = query.value(0).toString();
        info.ownerAccount = query.value(1).toString();
        info.fileName = query.value(2).toString();
        info.filePath = query.value(3).toString();
        info.createdTime = query.value(4).toDateTime();
    }

    return info;
}

QList<ShareInfo> DatabaseManager::getUserShares(const QString& ownerAccount)
{
    QList<ShareInfo> shares;

    QMutexLocker locker(&m_dbMutex);
    if (!m_database.isOpen() && !openDatabase()) {
        return shares;
    }

    QSqlQuery query(m_database);
    query.prepare("SELECT share_code, owner_account, file_name, file_path, created_time "
                  "FROM shares WHERE owner_account = :account ORDER BY created_time DESC");
    query.bindValue(":account", ownerAccount);

    if (query.exec()) {
        while (query.next()) {
            ShareInfo info;
            info.shareCode = query.value(0).toString();
            info.ownerAccount = query.value(1).toString();
            info.fileName = query.value(2).toString();
            info.filePath = query.value(3).toString();
            info.createdTime = query.value(4).toDateTime();
            shares.append(info);
        }
    }

    qDebug() << "[DB] Retrieved" << shares.size() << "shares for user" << ownerAccount;
    return shares;
}

bool DatabaseManager::cancelShare(const QString& shareCode)
{
    QMutexLocker locker(&m_dbMutex);
    if (!m_database.isOpen() && !openDatabase()) {
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare("DELETE FROM shares WHERE share_code = :share_code");
    query.bindValue(":share_code", shareCode);

    if (query.exec()) {
        qDebug() << "[DB] Cancelled share:" << shareCode;
        emit shareCancelled(shareCode);
        return true;
    }

    qDebug() << "[DB ERROR] Failed to cancel share:" << query.lastError().text();
    return false;
}

bool DatabaseManager::cancelSharesByFile(const QString& ownerAccount, const QString& fileName)
{
    QMutexLocker locker(&m_dbMutex);
    if (!m_database.isOpen() && !openDatabase()) {
        return false;
    }

    QSqlQuery query(m_database);
    query.prepare("DELETE FROM shares WHERE owner_account = :owner_account AND file_name = :file_name");
    query.bindValue(":owner_account", ownerAccount);
    query.bindValue(":file_name", fileName);

    if (query.exec()) {
        int deletedCount = query.numRowsAffected();
        if (deletedCount > 0) {
            qDebug() << "[DB] Cancelled" << deletedCount << "shares for file:" << fileName;
            emit shareCancelled("");
        }
        return true;
    }

    qDebug() << "[DB ERROR] Failed to cancel shares by file:" << query.lastError().text();
    return false;
}
