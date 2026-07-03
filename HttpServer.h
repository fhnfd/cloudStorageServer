#ifndef HTTPSERVER_H
#define HTTPSERVER_H

#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QHttpServer>
#include <QHttpServerResponse>
#include <QHttpServerRequest>
#include <QHttpServerRouter>
#include <QMap>
#include <QSet>
#include <QRegularExpression>
#include "DatabaseManager.h"
#include <QFile>
#include <QJsonObject>
#include <QMutex>
#include <QTimer>
#include <QDateTime>

class HttpServer : public QObject
{
    Q_OBJECT

public:
    explicit HttpServer(QObject *parent = nullptr);
    ~HttpServer();

    bool startServer(quint16 port);
    void stopServer();

    bool isRunning() const { return m_server && m_server->isListening(); }
    quint16 getServerPort() const { return m_serverPort; }
    int getClientCount() const { return m_onlineUsers.size(); }
    int getOnlineUserCount() const { return m_onlineUsers.size(); }
    QString getServerAddress() const;

    // 流式处理函数
    QHttpServerResponse handleStreamVideo(const QHttpServerRequest &request, const QString &filename);


    QHttpServerResponse handleGetStreamToken(const QHttpServerRequest &request, const QString &filename);
    QHttpServerResponse handleStreamWithToken(const QHttpServerRequest &request, const QString &token);

signals:
    void serverStarted(quint16 port);
    void serverStopped();
    void clientConnected(const QString &clientId);
    void clientDisconnected(const QString &clientId);
    void userStatusChanged(const QString &account, int status);
    void logMessage(const QString &message);
    void clientCountChanged(int count);

private slots:
    void onNewConnection();
    void onSocketDisconnected();
    void cleanupInactiveClients();


private:
    // HTTP路由处理函数
    QHttpServerResponse handleLogin(const QHttpServerRequest &request);
    QHttpServerResponse handleLogout(const QHttpServerRequest &request);
    QHttpServerResponse handleRegister(const QHttpServerRequest &request);
    QHttpServerResponse handleGetFileList(const QHttpServerRequest &request);
    QHttpServerResponse handleUploadFile(const QHttpServerRequest &request);
    QHttpServerResponse handleDownloadFile(const QHttpServerRequest &request, const QString &filename);
    QHttpServerResponse handleDeleteFile(const QHttpServerRequest &request, const QString &filename);
    QHttpServerResponse handleRenameFile(const QHttpServerRequest &request);
    QHttpServerResponse handlePreviewFile(const QHttpServerRequest &request, const QString &filename);

    QHttpServerResponse handleGetRecycleBin(const QHttpServerRequest &request);
    QHttpServerResponse handleRestoreFromRecycleBin(const QHttpServerRequest &request, const QString &filename);
    QHttpServerResponse handleRestoreAllFromRecycleBin(const QHttpServerRequest &request);
    QHttpServerResponse handlePermanentDeleteFromRecycleBin(const QHttpServerRequest &request, const QString &filename);
    QHttpServerResponse handleEmptyRecycleBin(const QHttpServerRequest &request);

    // 辅助函数
    QString getUserFolderPath(const QString &account) const;
    QString getFilePath(const QString &account, const QString &filename) const;
    QJsonArray getFileListJson(const QString &account) const;
    bool validateFilename(const QString &filename) const;
    bool authenticateUser(const QHttpServerRequest &request, QString &account);
    QString generateClientId(QTcpSocket *socket);
    void updateAllUsersOffline();
    void updateClientActivity(const QHttpServerRequest &request);
    void updateClientCount();

    QByteArray getFileRange(const QString &filePath, qint64 start, qint64 end, qint64 &fileSize);
    qint64 parseRangeHeader(const QString &rangeHeader, qint64 fileSize, qint64 &start, qint64 &end);
    QString getVideoContentType(const QString &suffix);

    QMap<QString, QString> m_tempTokens;  // token -> filename
    QMap<QString, QDateTime> m_tokenExpiry;  // token -> expiry time
    QMutex m_tokenMutex;                         // 令牌互斥锁

    QString extractOriginalName(const QString &recycledFileName);

    void cleanupExpiredRecycleBinFiles();

    // 响应辅助函数
    QHttpServerResponse createSuccessResponse(const QString &message, const QJsonObject &data = QJsonObject());
    QHttpServerResponse createErrorResponse(int code, const QString &message, const QJsonObject &data = QJsonObject());

    QTcpServer *m_server;
    QHttpServer *m_httpServer;
    quint16 m_serverPort;
    DatabaseManager &m_dbManager;

    // 跟踪活跃连接
    QMap<QTcpSocket*, QString> m_activeConnections;  // socket -> clientId
    QMap<QString, QString> m_authenticatedUsers;      // clientId -> account
    QSet<QString> m_onlineUsers;                       // 在线用户账号
    QMutex m_connectionsMutex;

    QMap<QString, QString> m_accountToClientId;  // account -> clientId

    bool m_isStopping;
    int m_clientCount;


    // 客户端最后活动时间跟踪
    QMap<QString, QDateTime> m_clientLastSeen;
    QSet<QString> m_activeClientIds;
    QTimer *m_cleanupTimer;

    // 断点续传相关结构
    struct DownloadState {
        QString filename;
        QString account;
        qint64 fileSize;
        QDateTime lastAccess;
    };

    struct UploadSession {
        QString filename;
        QString account;
        QFile *file;
        qint64 totalSize;
        qint64 receivedSize;
        QDateTime lastUpdate;
        bool isPaused;
    };

    // 断点续传相关成员
    QMap<QString, DownloadState> m_downloadSessions;  // token -> download state
    QMap<QString, UploadSession> m_uploadSessions;    // sessionId -> upload state
    QMutex m_sessionMutex;

    // 新增处理函数
    QHttpServerResponse handleResumeUpload(const QHttpServerRequest &request, const QString &sessionId);
    QHttpServerResponse handleGetUploadProgress(const QHttpServerRequest &request, const QString &sessionId);
    QHttpServerResponse handlePauseUpload(const QHttpServerRequest &request, const QString &sessionId);
    QHttpServerResponse handleResumeDownload(const QHttpServerRequest &request, const QString &token);

    QString generateSessionId();
    void cleanupExpiredSessions();

    // 分享相关处理函数
    QHttpServerResponse handleCreateShare(const QHttpServerRequest &request);
    QHttpServerResponse handleShareDownload(const QHttpServerRequest &request, const QString &shareCode);
    QHttpServerResponse handleGetShareList(const QHttpServerRequest &request);
    QHttpServerResponse handleCancelShare(const QHttpServerRequest &request, const QString &shareCode);

    // 辅助方法
    QJsonObject parseJsonBody(const QHttpServerRequest &request);


    // 文件上传状态
    struct UploadState {
        QFile *file;
        QString filename;
        qint64 totalSize;
        qint64 receivedSize;
        QString account;
    };
    QMap<QString, UploadState> m_uploads;  // clientId -> upload state

};

#endif // HTTPSERVER_H
