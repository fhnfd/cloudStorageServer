#include "HttpServer.h"
#include <QNetworkInterface>
#include <QDateTime>
#include <QFileInfo>
#include <QDir>
#include <QStorageInfo>
#include <QUrl>
#include <QUrlQuery>
#include <QHttpServerResponse>
#include <QHttpHeaders>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>
#include <QHttpServerRequest>
#include <QCoreApplication>
#include <QUuid>
#include "FileBackupManager.h"

// Qt 6.8 兼容：QHttpServerResponse::setHeader() 被移除，改用 QHttpHeaders
// 此辅助函数保持与旧代码相同的调用方式
static void setResponseHeader(QHttpServerResponse &response, const QByteArray &name, const QByteArray &value)
{
    auto headers = response.headers();
    headers.append(name, value);
    response.setHeaders(headers);
}

HttpServer::HttpServer(QObject *parent)
    : QObject(parent)
    , m_server(nullptr)
    , m_httpServer(nullptr)
    , m_serverPort(0)
    , m_dbManager(DatabaseManager::instance())
    , m_isStopping(false)
    , m_clientCount(0)
{
    qDebug() << "[HttpServer] Constructor called";

    qputenv("QT_HTTP_SERVER_DEFAULT_MAX_REQUEST_COUNT_PER_CONNECTION", "1000");
    qputenv("QT_HTTP_SERVER_DEFAULT_KEEP_ALIVE_TIMEOUT", "60");
    qputenv("QT_HTTP_SERVER_DEFAULT_MAX_REQUEST_BODY_SIZE", "10485760"); // 10MB


    m_cleanupTimer = new QTimer(this);
    m_cleanupTimer->setInterval(30000); // 30秒清理一次
    connect(m_cleanupTimer, &QTimer::timeout, this, &HttpServer::cleanupInactiveClients);

    // 令牌清理定时器（每5分钟清理一次）
    QTimer *tokenCleanupTimer = new QTimer(this);
    tokenCleanupTimer->setInterval(300000); // 5分钟
    connect(tokenCleanupTimer, &QTimer::timeout, this, [this]() {
        QMutexLocker locker(&m_tokenMutex);
        QDateTime now = QDateTime::currentDateTime();
        QStringList expiredTokens;

        for (auto it = m_tokenExpiry.begin(); it != m_tokenExpiry.end(); ++it) {
            if (it.value() < now) {
                expiredTokens.append(it.key());
                qDebug() << "[HttpServer] Token expired (no activity for 5+ minutes):" << it.key();
            }
        }

        foreach (const QString &token, expiredTokens) {
            m_tempTokens.remove(token);
            m_tokenExpiry.remove(token);
        }

        if (!expiredTokens.isEmpty()) {
            qDebug() << "[HttpServer] Cleaned up" << expiredTokens.size() << "expired tokens";
        }
    });
    tokenCleanupTimer->start();

    // 添加会话清理定时器（每1分钟清理一次）
    QTimer *sessionCleanupTimer = new QTimer(this);
    sessionCleanupTimer->setInterval(60000); // 1分钟
    connect(sessionCleanupTimer, &QTimer::timeout, this, &HttpServer::cleanupExpiredSessions);
    sessionCleanupTimer->start();

    QTimer *recycleBinCleanupTimer = new QTimer(this);
    recycleBinCleanupTimer->setInterval(24 * 60 * 60 * 1000); // 24小时
    connect(recycleBinCleanupTimer, &QTimer::timeout, this, &HttpServer::cleanupExpiredRecycleBinFiles);
    recycleBinCleanupTimer->start();



}

HttpServer::~HttpServer()
{
    qDebug() << "[HttpServer] Destructor called";
    stopServer();
    qDebug() << "[HttpServer] Destructor completed";
}

bool HttpServer::startServer(quint16 port)
{
    qDebug() << "[HttpServer] startServer called with port:" << port;

    if (isRunning()) {
        emit logMessage("HTTP server is already running");
        return true;
    }

    m_server = new QTcpServer(this);
    connect(m_server, &QTcpServer::newConnection, this, &HttpServer::onNewConnection);

    if (!m_server->listen(QHostAddress::Any, port)) {
        QString errorMsg = QString("Failed to start HTTP server on port %1: %2")
                               .arg(port).arg(m_server->errorString());
        emit logMessage(errorMsg);
        delete m_server;
        m_server = nullptr;
        return false;
    }

    m_serverPort = m_server->serverPort();

    m_httpServer = new QHttpServer(this);
    m_httpServer->bind(m_server);
    qDebug() << "[HttpServer] HTTP server bound to TCP server";

    // 注册路由 - 在每个路由中添加活动跟踪
    m_httpServer->route("/api/login", QHttpServerRequest::Method::Post,
                        [this](const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/login matched <<<";
                            updateClientActivity(request);  // 更新活动时间
                            return handleLogin(request);
                        });

    m_httpServer->route("/api/logout", [this](const QHttpServerRequest &request) {
        qDebug() << ">>> Route /api/logout matched <<<";
        qDebug() << "Request method:" << request.method();
        updateClientActivity(request);  // 更新活动时间
        return handleLogout(request);
    });

    m_httpServer->route("/api/register", QHttpServerRequest::Method::Post,
                        [this](const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/register matched <<<";
                            updateClientActivity(request);  // 更新活动时间
                            return handleRegister(request);
                        });

    m_httpServer->route("/api/files", QHttpServerRequest::Method::Get,
                        [this](const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/files matched <<<";
                            updateClientActivity(request);  // 更新活动时间
                            return handleGetFileList(request);
                        });

    m_httpServer->route("/api/upload", QHttpServerRequest::Method::Post,
                        [this](const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/upload matched <<<";
                            updateClientActivity(request);  // 更新活动时间
                            return handleUploadFile(request);
                        });

    m_httpServer->route("/api/download/<arg>", QHttpServerRequest::Method::Get,
                        [this](const QString &filename, const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/download matched for:" << filename;
                            updateClientActivity(request);  // 更新活动时间
                            return handleDownloadFile(request, filename);
                        });

    m_httpServer->route("/api/delete/<arg>", QHttpServerRequest::Method::Delete,
                        [this](const QString &filename, const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/delete matched for:" << filename;
                            updateClientActivity(request);  // 更新活动时间
                            return handleDeleteFile(request, filename);
                        });

    m_httpServer->route("/api/rename", QHttpServerRequest::Method::Put,
                        [this](const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/rename matched <<<";
                            updateClientActivity(request);  // 更新活动时间
                            return handleRenameFile(request);
                        });

    m_httpServer->route("/api/preview/<arg>", QHttpServerRequest::Method::Get,
                        [this](const QString &filename, const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/preview matched for:" << filename;
                            updateClientActivity(request);  // 更新活动时间
                            return handlePreviewFile(request, filename);
                        });

    // 令牌获取路由
    m_httpServer->route("/api/stream/token/<arg>", QHttpServerRequest::Method::Get,
                        [this](const QString &filename, const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/stream/token matched for:" << filename;
                            return handleGetStreamToken(request, filename);
                        });

    // 流式播放路由（使用token）
    m_httpServer->route("/api/stream/<arg>", QHttpServerRequest::Method::Get,
                        [this](const QString &token, const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/stream (with token) matched for token:" << token;
                            return handleStreamWithToken(request, token);
                        });

    // 断点续传相关路由
    m_httpServer->route("/api/upload/progress/<arg>", QHttpServerRequest::Method::Get,
                        [this](const QString &sessionId, const QHttpServerRequest &request) {
                            return handleGetUploadProgress(request, sessionId);
                        });

    m_httpServer->route("/api/upload/pause/<arg>", QHttpServerRequest::Method::Post,
                        [this](const QString &sessionId, const QHttpServerRequest &request) {
                            return handlePauseUpload(request, sessionId);
                        });

    m_httpServer->route("/api/recyclebin", QHttpServerRequest::Method::Get,
                        [this](const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/recyclebin matched <<<";
                            updateClientActivity(request);
                            return handleGetRecycleBin(request);
                        });

    // 恢复所有文件
    m_httpServer->route("/api/recyclebin/restore/all", QHttpServerRequest::Method::Post,
                        [this](const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/recyclebin/restore/all matched <<<";
                            updateClientActivity(request);
                            return handleRestoreAllFromRecycleBin(request);
                        });

    // 从回收站恢复文件
    m_httpServer->route("/api/recyclebin/restore/<arg>", QHttpServerRequest::Method::Post,
                        [this](const QString &filename, const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/recyclebin/restore matched for:" << filename;
                            updateClientActivity(request);
                            return handleRestoreFromRecycleBin(request, filename);
                        });

    // 永久删除回收站文件
    m_httpServer->route("/api/recyclebin/permanent/<arg>", QHttpServerRequest::Method::Delete,
                        [this](const QString &filename, const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/recyclebin/permanent matched for:" << filename;
                            updateClientActivity(request);
                            return handlePermanentDeleteFromRecycleBin(request, filename);
                        });

    // 清空回收站
    m_httpServer->route("/api/recyclebin/empty", QHttpServerRequest::Method::Delete,
                        [this](const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/recyclebin/empty matched <<<";
                            updateClientActivity(request);
                            return handleEmptyRecycleBin(request);
                        });

    // 创建分享
    m_httpServer->route("/api/share/create", QHttpServerRequest::Method::Post,
                        [this](const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/share/create matched <<<";
                            updateClientActivity(request);
                            return handleCreateShare(request);
                        });
    qDebug() << "[HttpServer] Registered /api/share/create";

    // 获取我的分享列表
    m_httpServer->route("/api/share/list", QHttpServerRequest::Method::Get,
                        [this](const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/share/list matched <<<";
                            updateClientActivity(request);
                            return handleGetShareList(request);
                        });
    qDebug() << "[HttpServer] Registered /api/share/list";

    // 取消分享
    m_httpServer->route("/api/share/<arg>", QHttpServerRequest::Method::Delete,
                        [this](const QString &shareCode, const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/share/delete matched for:" << shareCode;
                            updateClientActivity(request);
                            return handleCancelShare(request, shareCode);
                        });
    qDebug() << "[HttpServer] Registered /api/share/delete";

    // 通过分享码下载文件（公开访问）
    m_httpServer->route("/api/share/<arg>", QHttpServerRequest::Method::Get,
                        [this](const QString &shareCode, const QHttpServerRequest &request) {
                            qDebug() << ">>> Route /api/share/<arg> matched for:" << shareCode;
                            return handleShareDownload(request, shareCode);
                        });
    qDebug() << "[HttpServer] Registered /api/share/download";





    // 启动清理定时器
    m_cleanupTimer->start();

    QString ipAddress = getServerAddress();
    QString successMsg = QString("HTTP server started successfully on http://%1:%2")
                             .arg(ipAddress).arg(m_serverPort);
    emit logMessage(successMsg);
    emit serverStarted(m_serverPort);

    qDebug() << "[HttpServer] Server started successfully with routes registered";
    qDebug() << "[HttpServer] Available endpoints:";
    qDebug() << "  - POST /api/login";
    qDebug() << "  - POST /api/logout";
    qDebug() << "  - POST /api/register";
    qDebug() << "  - GET  /api/files";
    qDebug() << "  - POST /api/upload";
    qDebug() << "  - GET  /api/download/[filename]";
    qDebug() << "  - DELETE /api/delete/[filename]";
    qDebug() << "  - PUT  /api/rename";
    qDebug() << "  - GET  /api/preview/[filename]";

    return true;
}

void HttpServer::stopServer()
{
    qDebug() << "========== HttpServer: stopServer START ==========";

    m_isStopping = true;

    // 1. 先停止接受新连接
    if (m_server) {
        qDebug() << "Closing TCP server...";
        m_server->close();
    }

    // 2. 将所有在线用户设为离线
    qDebug() << "Setting all online users offline...";
    updateAllUsersOffline();

    // 3. 清空所有活跃客户端集合
    qDebug() << "Clearing all active clients. Current count:" << m_activeClientIds.size();

    // 记录每个被移除的客户端
    QStringList clientsToRemove = m_activeClientIds.values();
    foreach (const QString &clientId, clientsToRemove) {
        qDebug() << "Removing client on server stop:" << clientId;
        emit clientDisconnected(clientId);
        emit logMessage(QString("Client disconnected on server stop: %1").arg(clientId));
    }

    m_activeClientIds.clear();
    m_clientLastSeen.clear();
    m_clientCount = 0;
    emit clientCountChanged(0);
    qDebug() << "All active clients cleared, count now: 0";

    // 4. 清理上传状态
    qDebug() << "Cleaning up upload states...";
    for (auto it = m_uploads.begin(); it != m_uploads.end(); ++it) {
        if (it.value().file) {
            if (it.value().file->isOpen()) {
                it.value().file->close();
            }
            delete it.value().file;
        }
    }
    m_uploads.clear();

    // 5. 清理认证用户
    m_authenticatedUsers.clear();
    m_onlineUsers.clear();
    m_accountToClientId.clear();

    // 6. 断开所有客户端连接
    {
        QMutexLocker locker(&m_connectionsMutex);
        qDebug() << "Closing client connections. Count:" << m_activeConnections.size();

        QList<QTcpSocket*> sockets = m_activeConnections.keys();
        for (QTcpSocket *socket : sockets) {
            if (socket) {
                socket->disconnectFromHost();
            }
        }
        m_activeConnections.clear();
    }

    // 7. 给一点时间让连接断开
    QCoreApplication::processEvents();
    QThread::msleep(500);

    // 8. 停止清理定时器
    if (m_cleanupTimer) {
        m_cleanupTimer->stop();
        qDebug() << "Cleanup timer stopped";
    }

    // 9. 调度 HTTP 服务器删除
    qDebug() << "Scheduling HTTP server for deletion...";
    if (m_httpServer) {
        m_httpServer->deleteLater();
        m_httpServer = nullptr;
    }

    // 10. 处理事件
    QCoreApplication::processEvents();
    QThread::msleep(100);

    // 11. 最后删除 TCP 服务器
    qDebug() << "Scheduling TCP server for deletion...";
    if (m_server) {
        m_server->deleteLater();
        m_server = nullptr;
    }

    // 12. 最后一次处理事件
    QCoreApplication::processEvents();

    emit logMessage("HTTP server stopped");
    emit serverStopped();

    qDebug() << "========== HttpServer: stopServer END ==========";
}

QString HttpServer::getServerAddress() const
{
    QString wlanIp;
    QString fallbackIp;

    QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();

    for (const QNetworkInterface &interface : interfaces) {
        if (!(interface.flags() & QNetworkInterface::IsUp) ||
            !(interface.flags() & QNetworkInterface::IsRunning)) {
            continue;
        }

        QString interfaceName = interface.humanReadableName().toLower();

        QList<QNetworkAddressEntry> entries = interface.addressEntries();
        for (const QNetworkAddressEntry &entry : entries) {
            QHostAddress ip = entry.ip();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol || ip == QHostAddress::LocalHost) {
                continue;
            }

            if (interfaceName.contains("wlan") || interfaceName.contains("wi-fi") ||
                interfaceName.contains("wireless") || interfaceName.contains("wifi")) {
                if (wlanIp.isEmpty()) {
                    wlanIp = ip.toString();
                }
            } else if (fallbackIp.isEmpty()) {
                fallbackIp = ip.toString();
            }
        }
    }

    if (!wlanIp.isEmpty()) return wlanIp;
    if (!fallbackIp.isEmpty()) return fallbackIp;
    return QHostAddress(QHostAddress::LocalHost).toString();
}

void HttpServer::onNewConnection()
{
    qDebug() << "[HttpServer] onNewConnection called";

    while (m_server->hasPendingConnections()) {
        QTcpSocket *socket = m_server->nextPendingConnection();
        QString clientId = generateClientId(socket);

        m_activeConnections[socket] = clientId;

        // 连接断开信号
        connect(socket, &QTcpSocket::disconnected, this, &HttpServer::onSocketDisconnected);

        // 设置父对象，防止被意外删除
        socket->setParent(this);

        // 不再发射 clientConnected 信号
        // emit clientConnected(clientId);
        // emit logMessage(QString("Client connected: %1").arg(clientId));

        qDebug() << "[HttpServer] New client connected:" << clientId;
        qDebug() << "[HttpServer] Total active connections:" << m_activeConnections.size();
    }
}

void HttpServer::onSocketDisconnected()
{
    if (m_isStopping) {
        qDebug() << "Server is stopping, ignoring disconnect signal";
        return;
    }

    QTcpSocket *socket = qobject_cast<QTcpSocket*>(sender());
    if (!socket) return;

    QString clientId;
    {
        QMutexLocker locker(&m_connectionsMutex);
        clientId = m_activeConnections.value(socket);
        m_activeConnections.remove(socket);
    }

    qDebug() << "========== HttpServer: onSocketDisconnected ==========";
    qDebug() << "Socket disconnected:" << clientId;

    // 检查是否有认证用户
    if (m_authenticatedUsers.contains(clientId)) {
        QString account = m_authenticatedUsers[clientId];
        qDebug() << "User" << account << "was authenticated, setting offline";

        if (m_dbManager.setUserOffline(account)) {
            m_onlineUsers.remove(account);
            m_accountToClientId.remove(account);
            emit userStatusChanged(account, 0);
            // **用户断开已经通过 userStatusChanged 显示，不需要额外日志**
        }
    }

    // 不再维护客户端活动集合
    // if (m_activeClientIds.contains(clientId)) {
    //     m_activeClientIds.remove(clientId);
    //     m_clientLastSeen.remove(clientId);
    //     updateClientCount();
    //     emit clientDisconnected(clientId);
    //     emit logMessage(QString("Client disconnected: %1 (Remaining: %2)")
    //                         .arg(clientId).arg(m_activeClientIds.size()));
    // }

    // 清理上传状态
    if (m_uploads.contains(clientId)) {
        qDebug() << "Cleaning up upload state for client:" << clientId;
        UploadState &state = m_uploads[clientId];
        if (state.file) {
            if (state.file->isOpen()) {
                state.file->close();
            }
            delete state.file;
        }
        m_uploads.remove(clientId);
    }

    // 从映射中移除
    m_authenticatedUsers.remove(clientId);

    // 安全删除socket
    socket->deleteLater();
}

QString HttpServer::generateClientId(QTcpSocket *socket)
{
    return QString("%1_%2").arg(socket->peerAddress().toString())
        .arg(QDateTime::currentMSecsSinceEpoch());
}

bool HttpServer::authenticateUser(const QHttpServerRequest &request, QString &account)
{
    // 从请求头获取认证信息
    QString authHeader = request.value("Authorization");
    qDebug() << "Auth header:" << authHeader;

    if (!authHeader.startsWith("Bearer ")) {
        qDebug() << "Auth header does not start with Bearer";
        return false;
    }

    QString token = authHeader.mid(7); // 去掉 "Bearer "
    qDebug() << "Token:" << token;
    qDebug() << "Online users:" << m_onlineUsers;

    // 检查token是否对应一个在线用户
    if (m_onlineUsers.contains(token)) {
        account = token;
        qDebug() << "User authenticated:" << account;
        return true;
    }

    qDebug() << "Token not found in online users";
    return false;
}

// ============ HTTP路由处理函数 ============

QHttpServerResponse HttpServer::handleLogin(const QHttpServerRequest &request)
{
    qDebug() << "========== HttpServer: handleLogin called ==========";
    qDebug() << "Request URL:" << request.url().toString();
    qDebug() << "Request method:" << request.method();

    // 只更新最后活动时间，不添加客户端统计
    QString clientId = request.value("Host").split(':').first();
    m_clientLastSeen[clientId] = QDateTime::currentDateTime();

    // 打印所有请求头
    auto headers = request.headers();
    qDebug() << "Request headers (" << headers.size() << "):";
    for (qsizetype i = 0; i < headers.size(); ++i) {
        qDebug() << "  " << headers.nameAt(i) << ":" << headers.valueAt(i);
    }

    // 检查Connection头
    QString connection = request.value("Connection");
    qDebug() << "Connection header:" << connection;

    // 获取请求体
    QByteArray body = request.body();
    qDebug() << "Request body size:" << body.size();
    if (!body.isEmpty()) {
        qDebug() << "Request body:" << QString(body).left(500);
    }

    // 解析JSON
    QJsonParseError error;
    QJsonDocument doc = QJsonDocument::fromJson(body, &error);

    if (error.error != QJsonParseError::NoError) {
        qDebug() << "JSON parse error:" << error.errorString();
        qDebug() << "Error at position:" << error.offset;

        QJsonObject errorObj{
            {"code", 400},
            {"message", "Invalid JSON format: " + error.errorString()}
        };

        QHttpServerResponse response(QJsonDocument(errorObj).toJson(),
                                     QHttpServerResponse::StatusCode::BadRequest);

        setResponseHeader(response,"Connection", "keep-alive");
        setResponseHeader(response,"Keep-Alive", "timeout=60, max=1000");
        setResponseHeader(response,"Content-Type", "application/json");

        return response;
    }

    if (!doc.isObject()) {
        qDebug() << "Request body is not a JSON object";

        QJsonObject errorObj{
            {"code", 400},
            {"message", "Request body must be a JSON object"}
        };

        QHttpServerResponse response(QJsonDocument(errorObj).toJson(),
                                     QHttpServerResponse::StatusCode::BadRequest);

        setResponseHeader(response,"Connection", "keep-alive");
        setResponseHeader(response,"Keep-Alive", "timeout=60, max=1000");
        setResponseHeader(response,"Content-Type", "application/json");

        return response;
    }

    QJsonObject obj = doc.object();
    qDebug() << "JSON object keys:" << obj.keys();

    QString account = obj["account"].toString();
    QString password = obj["password"].toString();

    qDebug() << "Login attempt - account:" << account;

    if (account.isEmpty() || password.isEmpty()) {
        qDebug() << "Empty account or password";

        QJsonObject errorObj{
            {"code", 400},
            {"message", "Account and password cannot be empty"}
        };

        QHttpServerResponse response(QJsonDocument(errorObj).toJson(),
                                     QHttpServerResponse::StatusCode::BadRequest);

        setResponseHeader(response,"Connection", "keep-alive");
        setResponseHeader(response,"Keep-Alive", "timeout=60, max=1000");
        setResponseHeader(response,"Content-Type", "application/json");

        return response;
    }

    // 验证用户
    qDebug() << "Validating user credentials...";
    if (!m_dbManager.validateUser(account, password)) {
        qDebug() << "Invalid credentials for account:" << account;

        QJsonObject errorObj{
            {"code", 401},
            {"message", "Invalid account or password"}
        };

        QHttpServerResponse response(QJsonDocument(errorObj).toJson(),
                                     QHttpServerResponse::StatusCode::Unauthorized);

        setResponseHeader(response,"Connection", "keep-alive");
        setResponseHeader(response,"Keep-Alive", "timeout=60, max=1000");
        setResponseHeader(response,"Content-Type", "application/json");

        return response;
    }

    // 获取用户信息
    UserInfo user = m_dbManager.getUserByAccount(account);
    qDebug() << "User found: ID =" << user.id << ", Username =" << user.username;

    if (user.id == 0) {
        qDebug() << "Account not found in database";

        QJsonObject errorObj{
            {"code", 404},
            {"message", "Account does not exist"}
        };

        QHttpServerResponse response(QJsonDocument(errorObj).toJson(),
                                     QHttpServerResponse::StatusCode::NotFound);

        setResponseHeader(response,"Connection", "keep-alive");
        setResponseHeader(response,"Keep-Alive", "timeout=60, max=1000");
        setResponseHeader(response,"Content-Type", "application/json");

        return response;
    }

    // 检查用户是否已在线
    if (user.loginStatus == 1) {
        qDebug() << "User already logged in:" << account;

        QJsonObject errorObj{
            {"code", 409},
            {"message", "User is already logged in"}
        };

        QHttpServerResponse response(QJsonDocument(errorObj).toJson(),
                                     QHttpServerResponse::StatusCode::Conflict);

        setResponseHeader(response,"Connection", "keep-alive");
        setResponseHeader(response,"Keep-Alive", "timeout=60, max=1000");
        setResponseHeader(response,"Content-Type", "application/json");

        return response;
    }

    // 更新登录状态
    qDebug() << "Updating user status to online...";
    if (!m_dbManager.setUserOnline(account)) {
        qDebug() << "Failed to update user status";

        QJsonObject errorObj{
            {"code", 500},
            {"message", "Failed to update login status"}
        };

        QHttpServerResponse response(QJsonDocument(errorObj).toJson(),
                                     QHttpServerResponse::StatusCode::InternalServerError);

        setResponseHeader(response,"Connection", "keep-alive");
        setResponseHeader(response,"Keep-Alive", "timeout=60, max=1000");
        setResponseHeader(response,"Content-Type", "application/json");

        return response;
    }

    // 获取客户端ID并保存认证信息
    QTcpSocket *socket = qobject_cast<QTcpSocket*>(sender());
    if (socket) {
        QString socketClientId = m_activeConnections.value(socket);
        if (!socketClientId.isEmpty()) {
            m_authenticatedUsers[socketClientId] = account;
            m_accountToClientId[account] = socketClientId;
            qDebug() << "User" << account << "authenticated for client" << socketClientId;
        }
    }

    // 添加到在线用户集合
    m_onlineUsers.insert(account);
    qDebug() << "Online users now:" << m_onlineUsers;

    // 创建用户文件夹（如果不存在）
    m_dbManager.createUserFolder(account);

    // 构建成功响应数据
    QJsonObject result{
        {"username", user.username},
        {"account", user.account},
        {"loginTime", QDateTime::currentDateTime().toString(Qt::ISODate)},
        {"token", account}  // 简单token，实际应用应使用JWT
    };

    QJsonObject responseObj{
        {"code", 200},
        {"message", "Login successful"},
        {"data", result}
    };

    qDebug() << "Login successful, sending response";

    // 创建成功响应
    QHttpServerResponse response(QJsonDocument(responseObj).toJson(),
                                 QHttpServerResponse::StatusCode::Ok);

    setResponseHeader(response,"Connection", "keep-alive");
    setResponseHeader(response,"Keep-Alive", "timeout=60, max=1000");
    setResponseHeader(response,"Content-Type", "application/json");

    qDebug() << "Response Connection header:" << response.headers().value("Connection");
    qDebug() << "Response Keep-Alive header:" << response.headers().value("Keep-Alive");
    qDebug() << "Response Content-Type header:" << response.headers().value("Content-Type");

    // **发送信号 - 只发送用户状态变化，不发送客户端连接信息**
    emit userStatusChanged(account, 1);
    emit logMessage(QString("User %1 logged in").arg(account));

    qDebug() << "========== HttpServer: handleLogin END ==========";

    return response;
}

QHttpServerResponse HttpServer::handleLogout(const QHttpServerRequest &request)
{
    qDebug() << "========== HttpServer: handleLogout called ==========";
    qDebug() << "Request URL:" << request.url().toString();
    qDebug() << "Request method:" << request.method();

    // 打印所有请求头
    auto headers = request.headers();
    qDebug() << "Request headers (" << headers.size() << "):";
    for (qsizetype i = 0; i < headers.size(); ++i) {
        qDebug() << "  " << headers.nameAt(i) << ":" << headers.valueAt(i);
    }

    QString account;
    if (!authenticateUser(request, account)) {
        qDebug() << "Logout failed: Unauthorized - no valid token";
        return createErrorResponse(401, "Unauthorized");
    }

    qDebug() << "Authenticated user:" << account;
    qDebug() << "Current online users:" << m_onlineUsers;

    // 更新登出状态
    if (m_dbManager.setUserOffline(account)) {
        qDebug() << "User" << account << "set to offline in database";

        m_onlineUsers.remove(account);
        qDebug() << "Online users now:" << m_onlineUsers;

        // 从认证映射中移除
        QTcpSocket *socket = qobject_cast<QTcpSocket*>(sender());
        if (socket) {
            QString socketClientId = m_activeConnections.value(socket);
            if (!socketClientId.isEmpty()) {
                m_authenticatedUsers.remove(socketClientId);
                qDebug() << "Removed client" << socketClientId << "from authenticated users";
            }
        }

        QJsonObject result{
            {"account", account},
            {"logoutTime", QDateTime::currentDateTime().toString(Qt::ISODate)}
        };

        emit userStatusChanged(account, 0);
        emit logMessage(QString("User %1 logged out").arg(account));

        QHttpServerResponse response = createSuccessResponse("Logout successful", result);
        setResponseHeader(response,"Connection", "keep-alive");
        setResponseHeader(response,"Content-Type", "application/json");

        qDebug() << "Logout successful, sending response";
        return response;
    }

    qDebug() << "Failed to set user offline in database";
    return createErrorResponse(500, "Logout failed");
}

QHttpServerResponse HttpServer::handleRegister(const QHttpServerRequest &request)
{
    qDebug() << "[HttpServer] handleRegister called";

    QByteArray body = request.body();
    QJsonDocument doc = QJsonDocument::fromJson(body);
    if (!doc.isObject()) {
        return createErrorResponse(400, "Invalid JSON");
    }

    QJsonObject obj = doc.object();
    QString username = obj["username"].toString();
    QString account = obj["account"].toString();
    QString password = obj["password"].toString();

    if (username.isEmpty() || account.isEmpty() || password.isEmpty()) {
        return createErrorResponse(400, "All fields are required");
    }

    // 检查账号是否存在
    if (m_dbManager.isAccountExist(account)) {
        return createErrorResponse(409, "Account already exists");
    }

    // 添加用户
    if (m_dbManager.addUser(username, account, password)) {
        m_dbManager.createUserFolder(account);

        QJsonObject result{
            {"username", username},
            {"account", account},
            {"registerTime", QDateTime::currentDateTime().toString(Qt::ISODate)}
        };

        emit logMessage(QString("New user registered: %1 (%2)").arg(account).arg(username));

        return createSuccessResponse("Registration successful", result);
    }

    return createErrorResponse(500, "Registration failed");
}

QHttpServerResponse HttpServer::handleGetFileList(const QHttpServerRequest &request)
{
    qDebug() << "[HttpServer] handleGetFileList called";

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    QJsonArray fileList = getFileListJson(account);

    QJsonObject result{
        {"account", account},
        {"files", fileList},
        {"count", fileList.size()},
        {"folderPath", getUserFolderPath(account)}
    };

    return createSuccessResponse("File list retrieved", result);
}

QHttpServerResponse HttpServer::handleUploadFile(const QHttpServerRequest &request)
{
    qDebug() << "[HttpServer] handleUploadFile called";

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    // **重要：只有同时有 X-Session-Id 和 Content-Range 才认为是续传**
    QString sessionId = request.value("X-Session-Id");
    QString contentRange = request.value("Content-Range");

    if (!sessionId.isEmpty() && !contentRange.isEmpty()) {
        qDebug() << "[HttpServer] Detected resume upload for session:" << sessionId;
        return handleResumeUpload(request, sessionId);
    }

    // 如果是第一次上传，可能有 X-Session-Id 但它是临时的，我们忽略它
    if (!sessionId.isEmpty()) {
        qDebug() << "[HttpServer] Ignoring temporary session ID for first upload:" << sessionId;
    }

    QString contentType = request.value("Content-Type");
    QByteArray body = request.body();

    QString filename;
    QByteArray fileData;

    // 解析 multipart/form-data
    if (contentType.startsWith("multipart/form-data")) {
        QRegularExpression boundaryRegex("boundary=(.+)$");
        QRegularExpressionMatch match = boundaryRegex.match(contentType);
        QString boundaryStr = match.captured(1);
        boundaryStr.remove('"');

        if (!boundaryStr.isEmpty()) {
            QByteArray boundary = ("--" + boundaryStr).toUtf8();

            int pos = 0;
            int boundaryPos = body.indexOf(boundary);
            if (boundaryPos != -1) {
                pos = boundaryPos + boundary.size();
                int headerEndPos = body.indexOf("\r\n\r\n", pos);

                if (headerEndPos != -1) {
                    QByteArray headersPart = body.mid(pos, headerEndPos - pos);

                    QRegularExpression filenameRegex("filename=\"([^\"]+)\"");
                    QRegularExpressionMatch filenameMatch = filenameRegex.match(QString(headersPart));
                    if (filenameMatch.hasMatch()) {
                        filename = filenameMatch.captured(1);
                        qDebug() << "[HttpServer] Extracted filename from multipart:" << filename;
                    }

                    int dataStart = headerEndPos + 4;
                    int nextBoundaryPos = body.indexOf(boundary, dataStart);

                    if (nextBoundaryPos != -1) {
                        fileData = body.mid(dataStart, nextBoundaryPos - dataStart - 2);
                        if (fileData.endsWith("\r\n")) {
                            fileData.chop(2);
                        }
                    }
                }
            }
        }
    } else {
        fileData = body;

        QString contentDisposition = request.value("Content-Disposition");
        QRegularExpression filenameRegex("filename=\"([^\"]+)\"");
        QRegularExpressionMatch match = filenameRegex.match(contentDisposition);
        if (match.hasMatch()) {
            filename = match.captured(1);
            qDebug() << "[HttpServer] Extracted filename from Content-Disposition:" << filename;
        }

        if (filename.isEmpty()) {
            QUrlQuery query(request.url());
            filename = query.queryItemValue("filename");
            qDebug() << "[HttpServer] Extracted filename from URL:" << filename;
        }
    }

    // 如果没有找到文件名，才使用默认名
    if (filename.isEmpty()) {
        filename = "uploaded_file.dat";
        qDebug() << "[HttpServer] Using default filename:" << filename;
    }

    if (!validateFilename(filename)) {
        return createErrorResponse(400, "Invalid filename");
    }

    if (fileData.isEmpty()) {
        return createErrorResponse(400, "File data is empty");
    }

    QString filePath = getFilePath(account, filename);

    // 检查文件是否已存在
    bool fileExists = QFile::exists(filePath);
    qint64 existingSize = 0;

    if (fileExists) {
        QFileInfo existingFile(filePath);
        existingSize = existingFile.size();
        qDebug() << "[HttpServer] File exists, size:" << existingSize;
    }

    // 保存文件
    QIODevice::OpenMode mode = fileExists ? QIODevice::Append : QIODevice::WriteOnly;

    QFile file(filePath);
    if (!file.open(mode)) {
        return createErrorResponse(500, "Cannot create file");
    }

    qint64 bytesWritten = file.write(fileData);
    file.flush();
    file.close();

    if (bytesWritten != fileData.size()) {
        return createErrorResponse(500, "Failed to write complete file");
    }

    // 生成新的会话ID用于后续续传
    QString newSessionId = generateSessionId();

    // 获取文件总大小 - 从 X-File-Size 头获取
    qint64 totalSize = existingSize + fileData.size();
    QString fileSizeHeader = request.value("X-File-Size");
    if (!fileSizeHeader.isEmpty()) {
        totalSize = fileSizeHeader.toLongLong();
        qDebug() << "[HttpServer] Got total size from X-File-Size header:" << totalSize;
    }

    // 保存上传会话状态，包括原始文件名和总大小
    {
        QMutexLocker locker(&m_sessionMutex);
        UploadSession session;
        session.filename = filename;  // 保存原始文件名
        session.account = account;
        session.totalSize = totalSize;
        session.receivedSize = existingSize + fileData.size();
        session.lastUpdate = QDateTime::currentDateTime();
        session.isPaused = false;
        session.file = nullptr;
        m_uploadSessions[newSessionId] = session;
        qDebug() << "[HttpServer] Created upload session:" << newSessionId
                 << "for file:" << filename << "size:" << totalSize;
    }

    // 判断文件是否真的完成
    bool isComplete = (existingSize + fileData.size() >= totalSize);

    QJsonObject result{
        {"filename", filename},
        {"size", bytesWritten},
        {"uploadTime", QDateTime::currentDateTime().toString(Qt::ISODate)},
        {"sessionId", newSessionId},
        {"receivedSize", existingSize + fileData.size()},
        {"totalSize", totalSize},
        {"complete", isComplete}
    };


    if (isComplete) {
        FileBackupManager::instance().backupFile(account, filename, filePath);
        qDebug() << "[HttpServer] Backup created for completed upload:" << filename;
    }

    // 优化日志输出：只在开始时输出一次0%
    static QMap<QString, bool> uploadStarted;
    static QMap<QString, int> lastProgress;
    QString fileKey = account + ":" + filename;

    // 开始上传（只在第一个块且文件刚开始时输出）
    if (!uploadStarted.contains(fileKey) && existingSize == 0) {
        emit logMessage(QString("Upload started: %1 by %2 (size: %3 MB)")
                            .arg(filename)
                            .arg(account)
                            .arg(totalSize / (1024.0 * 1024.0), 0, 'f', 2));
        uploadStarted[fileKey] = true;
        lastProgress[fileKey] = -1;

        // 在第一次上传时输出0%
        emit logMessage(QString("Upload progress: %1 by %2 - 0% (0.00 MB / %3 MB)")
                            .arg(filename)
                            .arg(account)
                            .arg(totalSize / (1024.0 * 1024.0), 0, 'f', 2));
        lastProgress[fileKey] = 0;
    }

    m_dbManager.emitUserFilesChanged(account);

    if (isComplete) {
        emit logMessage(QString("Upload completed: %1 by %2 (total: %3 MB)")
                            .arg(filename)
                            .arg(account)
                            .arg(totalSize / (1024.0 * 1024.0), 0, 'f', 2));
        uploadStarted.remove(fileKey);
        lastProgress.remove(fileKey);
    }

    QHttpServerResponse response = createSuccessResponse("Chunk uploaded successfully", result);
    setResponseHeader(response,"Connection", "keep-alive");
    setResponseHeader(response,"Content-Type", "application/json");

    return response;
}

QHttpServerResponse HttpServer::handleDownloadFile(const QHttpServerRequest &request, const QString &filename)
{
    qDebug() << "[HttpServer] handleDownloadFile called for filename:" << filename;

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    if (filename.isEmpty()) {
        return createErrorResponse(400, "Filename cannot be empty");
    }

    QString filePath = getFilePath(account, filename);
    if (!QFile::exists(filePath)) {
        return createErrorResponse(404, "File not found");
    }

    QFileInfo fileInfo(filePath);
    qint64 fileSize = fileInfo.size();

    // 获取 Range 头
    QString rangeHeader = request.value("Range");
    qint64 start = 0;
    qint64 end = fileSize - 1;
    bool isFirstRequest = rangeHeader.isEmpty();

    if (!rangeHeader.isEmpty()) {
        QRegularExpression rangeRegex("bytes=(\\d*)-(\\d*)");
        QRegularExpressionMatch match = rangeRegex.match(rangeHeader);

        if (match.hasMatch()) {
            QString startStr = match.captured(1);
            QString endStr = match.captured(2);

            if (!startStr.isEmpty()) {
                start = startStr.toLongLong();
            }
            if (!endStr.isEmpty()) {
                end = endStr.toLongLong();
            }

            if (start < 0) start = 0;
            if (end >= fileSize) end = fileSize - 1;
            if (start > end) {
                return createErrorResponse(416, "Range not satisfiable");
            }
        }
    }

    // 读取文件
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return createErrorResponse(500, "Cannot open file");
    }

    if (!file.seek(start)) {
        file.close();
        return createErrorResponse(500, "Cannot seek in file");
    }

    qint64 bytesToRead = end - start + 1;
    QByteArray fileData = file.read(bytesToRead);
    file.close();

    // 创建响应
    QHttpServerResponse response(fileData,
                                 isFirstRequest ? QHttpServerResponse::StatusCode::Ok
                                                : QHttpServerResponse::StatusCode::PartialContent);

    setResponseHeader(response,"Content-Type", "application/octet-stream");
    setResponseHeader(response,"Content-Disposition",
                       QByteArray("attachment; filename=\"") + filename.toUtf8() + "\"");
    setResponseHeader(response,"Content-Length", QByteArray::number(fileData.size()));
    setResponseHeader(response,"Accept-Ranges", "bytes");

    if (!isFirstRequest) {
        QByteArray contentRange = "bytes " + QByteArray::number(start) + "-" +
                                  QByteArray::number(end) + "/" + QByteArray::number(fileSize);
        setResponseHeader(response,"Content-Range", contentRange);
    }

    //  Download started 日志和进度日志
    static QMap<QString, bool> downloadStarted;
    static QMap<QString, int> lastProgress;
    QString fileKey = account + ":" + filename;

    // 第一次请求（没有Range头）时输出 Download started 和 0%
    if (isFirstRequest) {
        if (!downloadStarted.contains(fileKey)) {
            // 开始下载
            emit logMessage(QString("Download started: %1 by %2 (size: %3 MB)")
                                .arg(filename)
                                .arg(account)
                                .arg(fileSize / (1024.0 * 1024.0), 0, 'f', 2));
            downloadStarted[fileKey] = true;

            // 输出0%进度
            emit logMessage(QString("Download progress: %1 by %2 - 0% (0.00 MB / %3 MB)")
                                .arg(filename)
                                .arg(account)
                                .arg(fileSize / (1024.0 * 1024.0), 0, 'f', 2));
            lastProgress[fileKey] = 0;
        }
    }
    // 续传请求（有Range头）时输出进度
    else {
        int currentProgress = (end + 1) * 100 / fileSize;
        int roundedProgress = (currentProgress / 10) * 10;

        // 确保进度记录存在
        if (!lastProgress.contains(fileKey)) {
            lastProgress[fileKey] = 0;
        }

        // 输出10%、20%等进度（不包括0%，因为已经在第一次请求时输出）
        if (roundedProgress > 0 && lastProgress[fileKey] != roundedProgress) {
            emit logMessage(QString("Download progress: %1 by %2 - %3% (%4 MB / %5 MB)")
                                .arg(filename)
                                .arg(account)
                                .arg(roundedProgress)
                                .arg((end + 1) / (1024.0 * 1024.0), 0, 'f', 2)
                                .arg(fileSize / (1024.0 * 1024.0), 0, 'f', 2));
            lastProgress[fileKey] = roundedProgress;
        }
    }

    // 下载完成
    if (end == fileSize - 1) {
        emit logMessage(QString("Download completed: %1 by %2 (total: %3 MB)")
                            .arg(filename)
                            .arg(account)
                            .arg(fileSize / (1024.0 * 1024.0), 0, 'f', 2));
        downloadStarted.remove(fileKey);
        lastProgress.remove(fileKey);
    }

    return response;
}

QHttpServerResponse HttpServer::handleDeleteFile(const QHttpServerRequest &request, const QString &filename)
{
    qDebug() << "[HttpServer] handleDeleteFile called for filename:" << filename;

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    if (filename.isEmpty()) {
        return createErrorResponse(400, "Filename cannot be empty");
    }

    QString filePath = getFilePath(account, filename);
    if (!QFile::exists(filePath)) {
        return createErrorResponse(404, "File not found");
    }

    // 将文件移动到回收站而不是直接删除
    if (m_dbManager.moveToRecycleBin(account, filename)) {

        // 新增：删除该文件的所有分享记录
        m_dbManager.cancelSharesByFile(account, filename);

        QJsonObject result{
            {"filename", filename},
            {"deleteTime", QDateTime::currentDateTime().toString(Qt::ISODate)},
            {"recycled", true}  // 标记为已移到回收站
        };

        emit logMessage(QString("File moved to recycle bin: %1 by %2").arg(filename).arg(account));

        return createSuccessResponse("File moved to recycle bin", result);
    }

    return createErrorResponse(500, "Failed to move file to recycle bin");
}

QHttpServerResponse HttpServer::handleRenameFile(const QHttpServerRequest &request)
{
    qDebug() << "[HttpServer] handleRenameFile called";
    qDebug() << "Request URL:" << request.url().toString();
    qDebug() << "Request method:" << request.method();

    QString account;
    if (!authenticateUser(request, account)) {
        qDebug() << "Rename failed: Unauthorized";
        return createErrorResponse(401, "Unauthorized");
    }

    qDebug() << "Authenticated user:" << account;

    QByteArray body = request.body();
    qDebug() << "Request body size:" << body.size();
    qDebug() << "Request body:" << QString(body);

    QJsonParseError error;
    QJsonDocument doc = QJsonDocument::fromJson(body, &error);

    if (error.error != QJsonParseError::NoError) {
        qDebug() << "JSON parse error:" << error.errorString();
        return createErrorResponse(400, "Invalid JSON");
    }

    if (!doc.isObject()) {
        qDebug() << "Request body is not a JSON object";
        return createErrorResponse(400, "Request body must be a JSON object");
    }

    QJsonObject obj = doc.object();
    qDebug() << "JSON object keys:" << obj.keys();

    QString oldName = obj["oldName"].toString();
    QString newName = obj["newName"].toString();

    qDebug() << "Rename request - oldName:" << oldName << ", newName:" << newName;

    if (oldName.isEmpty() || newName.isEmpty()) {
        qDebug() << "Empty filenames";
        return createErrorResponse(400, "Filenames cannot be empty");
    }

    if (!validateFilename(newName)) {
        qDebug() << "Invalid new filename:" << newName;
        return createErrorResponse(400, "Invalid new filename");
    }

    QString oldPath = getFilePath(account, oldName);
    QString newPath = getFilePath(account, newName);

    qDebug() << "Old path:" << oldPath;
    qDebug() << "New path:" << newPath;

    if (!QFile::exists(oldPath)) {
        qDebug() << "Source file not found:" << oldPath;
        return createErrorResponse(404, "Source file not found");
    }

    if (QFile::exists(newPath)) {
        qDebug() << "Target file already exists:" << newPath;
        return createErrorResponse(409, "Target file already exists");
    }

    if (QFile::rename(oldPath, newPath)) {
        qDebug() << "File renamed successfully";

        // 新增：更新分享记录中的文件名和路径
        // 先删除旧的分享，重新创建新的分享（简单处理）
        m_dbManager.cancelSharesByFile(account, oldName);

        // 可选：重新创建分享（如果需要保持分享链接不变，可以单独写一个更新方法）
        // 这里简单处理，让用户重新创建分享

        QJsonObject result{
            {"oldName", oldName},
            {"newName", newName},
            {"renameTime", QDateTime::currentDateTime().toString(Qt::ISODate)}
        };

        m_dbManager.emitUserFilesChanged(account);
        emit logMessage(QString("File renamed: %1 -> %2 by %3")
                            .arg(oldName).arg(newName).arg(account));

        // 同时重命名备份
        FileBackupManager::instance().renameBackupFile(account, oldName, newName);

        QHttpServerResponse response = createSuccessResponse("File renamed successfully", result);
        setResponseHeader(response,"Connection", "keep-alive");
        setResponseHeader(response,"Content-Type", "application/json");

        return response;
    }

    qDebug() << "Failed to rename file";
    return createErrorResponse(500, "Failed to rename file");
}

QHttpServerResponse HttpServer::handlePreviewFile(const QHttpServerRequest &request, const QString &filename)
{
    qDebug() << "[HttpServer] handlePreviewFile called for filename:" << filename;

    // URL解码文件名
    QString decodedFilename = QUrl::fromPercentEncoding(filename.toUtf8());
    qDebug() << "[HttpServer] Decoded filename:" << decodedFilename;

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    if (decodedFilename.isEmpty()) {
        return createErrorResponse(400, "Filename cannot be empty");
    }

    QString filePath = getFilePath(account, decodedFilename);
    qDebug() << "[HttpServer] File path:" << filePath;

    if (!QFile::exists(filePath)) {
        qDebug() << "[HttpServer] File not found:" << filePath;
        return createErrorResponse(404, "File not found");
    }

    QFileInfo fileInfo(filePath);

    // 修改：预览文件大小限制为 100MB
    const qint64 MAX_PREVIEW_SIZE = 100 * 1024 * 1024; // 100MB
    if (fileInfo.size() > MAX_PREVIEW_SIZE) {
        QJsonObject errorData{
            {"filename", decodedFilename},
            {"size", fileInfo.size()},
            {"maxSize", "100MB"}
        };
        return createErrorResponse(400, "File too large for preview", errorData);
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return createErrorResponse(500, "Cannot open file");
    }

    QByteArray content = file.readAll();
    file.close();

    QJsonObject result{
        {"filename", decodedFilename},
        {"size", fileInfo.size()},
        {"content", QString(content.toBase64())}
    };

    emit logMessage(QString("File previewed: %1 by %2 (%3 bytes)")
                        .arg(decodedFilename).arg(account).arg(fileInfo.size()));

    QHttpServerResponse response = createSuccessResponse("File content", result);
    setResponseHeader(response,"Connection", "keep-alive");
    setResponseHeader(response,"Content-Type", "application/json");

    return response;
}

// ============ 辅助函数 ============

QHttpServerResponse HttpServer::createSuccessResponse(const QString &message, const QJsonObject &data)
{
    QJsonObject obj{
        {"code", 200},
        {"message", message}
    };
    if (!data.isEmpty()) {
        obj["data"] = data;
    }
    return QHttpServerResponse(QJsonDocument(obj).toJson(),
                               QHttpServerResponse::StatusCode::Ok);
}

QHttpServerResponse HttpServer::createErrorResponse(int code, const QString &message, const QJsonObject &data)
{
    QJsonObject obj{
        {"code", code},
        {"message", message}
    };
    if (!data.isEmpty()) {
        obj["data"] = data;
    }
    return QHttpServerResponse(QJsonDocument(obj).toJson(),
                               static_cast<QHttpServerResponse::StatusCode>(code));
}

QString HttpServer::getUserFolderPath(const QString &account) const
{
    return m_dbManager.getUserFolderPath(account);
}

QString HttpServer::getFilePath(const QString &account, const QString &filename) const
{
    return getUserFolderPath(account) + "/" + filename;
}

QJsonArray HttpServer::getFileListJson(const QString &account) const
{
    QJsonArray fileArray;
    QString folderPath = getUserFolderPath(account);
    QDir userDir(folderPath);

    if (!userDir.exists()) {
        return fileArray;
    }

    QStringList fileList = userDir.entryList(QDir::Files | QDir::NoDotAndDotDot);

    foreach (const QString &fileName, fileList) {
        QFileInfo fileInfo(userDir.filePath(fileName));
        QJsonObject obj;
        obj["name"] = fileName;
        obj["size"] = fileInfo.size();
        obj["lastModified"] = fileInfo.lastModified().toString(Qt::ISODate);
        fileArray.append(obj);
    }

    return fileArray;
}

bool HttpServer::validateFilename(const QString &filename) const
{
    if (filename.isEmpty() || filename.length() > 255) {
        return false;
    }

    static QStringList invalidChars = {"\\", "/", ":", "*", "?", "\"", "<", ">", "|"};
    foreach (const QString &ch, invalidChars) {
        if (filename.contains(ch)) {
            return false;
        }
    }

    if (filename.startsWith(".")) {
        return false;
    }

    return true;
}

void HttpServer::updateAllUsersOffline()
{
    qDebug() << "[HttpServer] updateAllUsersOffline called";

    try {
        QList<UserInfo> allUsers = m_dbManager.getAllUsers();
        qDebug() << "Found" << allUsers.size() << "users in database";

        int offlineCount = 0;
        foreach (const UserInfo &user, allUsers) {
            if (user.loginStatus == 1) {
                qDebug() << "Setting user" << user.account << "offline";
                if (m_dbManager.setUserOffline(user.account)) {
                    offlineCount++;
                    // 发射用户状态变化信号
                    emit userStatusChanged(user.account, 0);
                    emit logMessage(QString("User %1 set offline on server stop").arg(user.account));
                } else {
                    qDebug() << "Failed to set user" << user.account << "offline";
                }
            }
        }

        m_onlineUsers.clear();
        qDebug() << "All users set offline, online users cleared. Total offline users:" << offlineCount;

    } catch (const std::exception &e) {
        qDebug() << "Exception in updateAllUsersOffline:" << e.what();
    } catch (...) {
        qDebug() << "Unknown exception in updateAllUsersOffline";
    }
}


void HttpServer::updateClientActivity(const QHttpServerRequest &request)
{
    // 不再维护客户端连接统计，只用于更新最后活动时间
    QString clientId = request.value("Host").split(':').first();
    m_clientLastSeen[clientId] = QDateTime::currentDateTime();
}

void HttpServer::updateClientCount()
{
    int oldCount = m_clientCount;
    m_clientCount = m_activeClientIds.size();

    if (oldCount != m_clientCount) {
        emit clientCountChanged(m_clientCount);
    }
}

void HttpServer::cleanupInactiveClients()
{
    QDateTime now = QDateTime::currentDateTime();
    QDateTime timeoutThreshold = now.addSecs(-60); // 60秒无活动视为断开

    QStringList inactiveClients;

    for (auto it = m_clientLastSeen.begin(); it != m_clientLastSeen.end(); ++it) {
        if (it.value() < timeoutThreshold) {
            inactiveClients.append(it.key());
        }
    }

    if (!inactiveClients.isEmpty()) {
        qDebug() << "Found" << inactiveClients.size() << "inactive clients to clean up";
    }

    foreach (const QString &clientId, inactiveClients) {
        qDebug() << "Removing inactive client:" << clientId;
        m_activeClientIds.remove(clientId);
        m_clientLastSeen.remove(clientId);

        // 如果这个客户端有认证用户，也要清理
        // 注意：这里需要通过某种方式找到对应的account
        // 可以遍历 m_authenticatedUsers 查找
        QString accountToRemove;
        for (auto it = m_authenticatedUsers.begin(); it != m_authenticatedUsers.end(); ++it) {
            if (it.key() == clientId) {
                accountToRemove = it.value();
                break;
            }
        }

        if (!accountToRemove.isEmpty()) {
            m_authenticatedUsers.remove(clientId);
            m_onlineUsers.remove(accountToRemove);
            qDebug() << "Also removed authenticated user:" << accountToRemove;
        }

        m_clientCount = m_activeClientIds.size();
        emit clientCountChanged(m_clientCount);

        emit clientDisconnected(clientId);
        emit logMessage(QString("Client inactive (timeout): %1 (Remaining: %2)")
                            .arg(clientId).arg(m_clientCount));
    }
}



QString HttpServer::getVideoContentType(const QString &suffix)
{
    if (suffix == "mp4") return "video/mp4";
    if (suffix == "avi") return "video/x-msvideo";
    if (suffix == "mkv") return "video/x-matroska";
    if (suffix == "mov") return "video/quicktime";
    if (suffix == "wmv") return "video/x-ms-wmv";
    if (suffix == "flv") return "video/x-flv";
    if (suffix == "webm") return "video/webm";
    if (suffix == "m4v") return "video/x-m4v";
    if (suffix == "mpg" || suffix == "mpeg") return "video/mpeg";
    if (suffix == "ts") return "video/MP2T";
    if (suffix == "3gp") return "video/3gpp";
    return "application/octet-stream";
}

qint64 HttpServer::parseRangeHeader(const QString &rangeHeader, qint64 fileSize, qint64 &start, qint64 &end)
{
    // 默认返回整个文件
    start = 0;
    end = fileSize - 1;

    if (rangeHeader.isEmpty()) {
        return fileSize;
    }

    // 解析 Range: bytes=start-end
    // 格式: "bytes=0-100" 或 "bytes=100-" 或 "bytes=-100"
    QRegularExpression rangeRegex("bytes=(\\d*)-(\\d*)");
    QRegularExpressionMatch match = rangeRegex.match(rangeHeader);

    if (!match.hasMatch()) {
        return fileSize;
    }

    QString startStr = match.captured(1);
    QString endStr = match.captured(2);

    if (!startStr.isEmpty()) {
        start = startStr.toLongLong();
    }

    if (!endStr.isEmpty()) {
        end = endStr.toLongLong();
    } else {
        // 如果没有指定结束位置，默认返回从start到文件末尾
        end = fileSize - 1;
    }

    // 验证范围
    if (start < 0) start = 0;
    if (end >= fileSize) end = fileSize - 1;
    if (start > end) {
        start = 0;
        end = fileSize - 1;
    }

    return end - start + 1;
}

QByteArray HttpServer::getFileRange(const QString &filePath, qint64 start, qint64 end, qint64 &fileSize)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        fileSize = 0;
        return QByteArray();
    }

    fileSize = file.size();

    // 确保范围有效
    if (start < 0) start = 0;
    if (end >= fileSize) end = fileSize - 1;
    if (start > end) {
        file.close();
        return QByteArray();
    }

    // 定位到开始位置
    if (!file.seek(start)) {
        file.close();
        return QByteArray();
    }

    // 读取指定范围的数据
    qint64 bytesToRead = end - start + 1;
    const qint64 CHUNK_SIZE = 1024 * 1024; // 1MB 块大小
    QByteArray result;
    result.reserve(bytesToRead);

    char buffer[CHUNK_SIZE];
    qint64 remaining = bytesToRead;

    while (remaining > 0) {
        qint64 toRead = qMin(remaining, CHUNK_SIZE);
        qint64 bytesRead = file.read(buffer, toRead);
        if (bytesRead <= 0) break;

        result.append(buffer, bytesRead);
        remaining -= bytesRead;
    }

    file.close();
    return result;
}


QHttpServerResponse HttpServer::handleStreamVideo(const QHttpServerRequest &request, const QString &filename)
{
    qDebug() << "[HttpServer] handleStreamVideo called for filename:" << filename;

    // URL解码文件名
    QString decodedFilename = QUrl::fromPercentEncoding(filename.toUtf8());
    qDebug() << "[HttpServer] Decoded filename:" << decodedFilename;

    // 认证检查 - 必须放在最前面
    QString account;
    if (!authenticateUser(request, account)) {
        qDebug() << "[HttpServer] Stream authentication failed";
        return createErrorResponse(401, "Unauthorized");
    }

    qDebug() << "[HttpServer] Authenticated user:" << account;

    if (decodedFilename.isEmpty()) {
        return createErrorResponse(400, "Filename cannot be empty");
    }

    QString filePath = getFilePath(account, decodedFilename);
    qDebug() << "[HttpServer] File path:" << filePath;

    if (!QFile::exists(filePath)) {
        qDebug() << "[HttpServer] File not found:" << filePath;
        return createErrorResponse(404, "File not found");
    }

    QFileInfo fileInfo(filePath);
    qint64 fileSize = fileInfo.size();

    // 获取 Range 头
    QString rangeHeader = request.value("Range");
    qDebug() << "[HttpServer] Range header:" << rangeHeader;

    // 解析 Range
    qint64 start = 0, end = fileSize - 1;
    qint64 contentLength = parseRangeHeader(rangeHeader, fileSize, start, end);

    // 获取请求的文件块
    qint64 actualFileSize = 0;
    QByteArray fileData = getFileRange(filePath, start, end, actualFileSize);

    if (fileData.isEmpty()) {
        return createErrorResponse(500, "Failed to read file");
    }

    // 获取 Content-Type
    QString suffix = fileInfo.suffix().toLower();
    QByteArray contentType = getVideoContentType(suffix).toUtf8();

    if (rangeHeader.isEmpty()) {
        // 没有 Range 头，返回整个文件 (200 OK)
        QHttpServerResponse response(fileData, QHttpServerResponse::StatusCode::Ok);
        setResponseHeader(response,"Accept-Ranges", QByteArray("bytes"));
        setResponseHeader(response,"Content-Length", QByteArray::number(fileSize));
        setResponseHeader(response,"Content-Type", contentType);
        setResponseHeader(response,"Connection", QByteArray("keep-alive"));
        setResponseHeader(response,"Cache-Control", QByteArray("no-cache"));

        qDebug() << "[HttpServer] Streaming entire file:" << fileSize << "bytes";

        emit logMessage(QString("Video streamed (full): %1 by %2 (%3 bytes)")
                            .arg(decodedFilename).arg(account).arg(fileSize));

        return response;
    } else {
        // 有 Range 头，返回部分内容 (206 Partial Content)
        QHttpServerResponse response(fileData, QHttpServerResponse::StatusCode::PartialContent);

        // 设置 Content-Range 头
        QByteArray contentRange = QByteArray("bytes ") +
                                  QByteArray::number(start) + "-" +
                                  QByteArray::number(end) + "/" +
                                  QByteArray::number(fileSize);
        setResponseHeader(response,"Content-Range", contentRange);
        setResponseHeader(response,"Content-Length", QByteArray::number(contentLength));
        setResponseHeader(response,"Content-Type", contentType);
        setResponseHeader(response,"Accept-Ranges", QByteArray("bytes"));
        setResponseHeader(response,"Connection", QByteArray("keep-alive"));
        setResponseHeader(response,"Cache-Control", QByteArray("no-cache"));

        qDebug() << "[HttpServer] Streaming range:" << start << "-" << end
                 << "size:" << contentLength << "of" << fileSize;

        emit logMessage(QString("Video streamed (range): %1 by %2 (range %3-%4/%5)")
                            .arg(decodedFilename).arg(account)
                            .arg(start).arg(end).arg(fileSize));

        return response;
    }
}

QHttpServerResponse HttpServer::handleGetStreamToken(const QHttpServerRequest &request, const QString &filename)
{
    qDebug() << "[HttpServer] handleGetStreamToken called for filename:" << filename;

    // URL解码文件名
    QString decodedFilename = QUrl::fromPercentEncoding(filename.toUtf8());
    qDebug() << "[HttpServer] Decoded filename:" << decodedFilename;

    // 认证用户（使用原有的认证机制）
    QString account;
    if (!authenticateUser(request, account)) {
        qDebug() << "[HttpServer] Token request authentication failed";
        return createErrorResponse(401, "Unauthorized");
    }

    qDebug() << "[HttpServer] Authenticated user:" << account;

    if (decodedFilename.isEmpty()) {
        return createErrorResponse(400, "Filename cannot be empty");
    }

    QString filePath = getFilePath(account, decodedFilename);
    qDebug() << "[HttpServer] File path:" << filePath;

    if (!QFile::exists(filePath)) {
        qDebug() << "[HttpServer] File not found:" << filePath;
        return createErrorResponse(404, "File not found");
    }

    // 生成临时令牌（使用QUuid生成唯一令牌）
    QString token = QUuid::createUuid().toString().remove('-').remove('{').remove('}');

    // 存储令牌（5分钟有效）
    {
        QMutexLocker locker(&m_tokenMutex);
        m_tempTokens[token] = filePath;
        m_tokenExpiry[token] = QDateTime::currentDateTime().addSecs(300); // 5分钟
    }

    qDebug() << "[HttpServer] Generated token:" << token << "for file:" << decodedFilename;

    // 构建响应
    QJsonObject result{
        {"token", token},
        {"expiresIn", 300},
        {"streamUrl", "/api/stream/" + token}
    };

    emit logMessage(QString("Stream token generated for %1 by %2").arg(decodedFilename).arg(account));

    return createSuccessResponse("Token generated", result);
}


QHttpServerResponse HttpServer::handleStreamWithToken(const QHttpServerRequest &request, const QString &token)
{
    qDebug() << "[HttpServer] handleStreamWithToken called with token:" << token;

    // 检查令牌是否存在且未过期
    QString filePath;
    {
        QMutexLocker locker(&m_tokenMutex);

        if (!m_tempTokens.contains(token)) {
            qDebug() << "[HttpServer] Invalid token - token not found";
            return createErrorResponse(401, "Invalid token");
        }

        if (m_tokenExpiry[token] < QDateTime::currentDateTime()) {
            qDebug() << "[HttpServer] Token expired - last activity:"
                     << m_tokenExpiry[token].toString("HH:mm:ss")
                     << "current:" << QDateTime::currentDateTime().toString("HH:mm:ss");
            m_tempTokens.remove(token);
            m_tokenExpiry.remove(token);
            return createErrorResponse(401, "Token expired");
        }

        filePath = m_tempTokens[token];

        // 每次请求都刷新令牌过期时间
        // 只要视频在播放（不断有请求），令牌就永远有效
        m_tokenExpiry[token] = QDateTime::currentDateTime().addSecs(300); // 刷新为5分钟
        qDebug() << "[HttpServer] Refreshed token expiry, now valid until:"
                 << m_tokenExpiry[token].toString("HH:mm:ss");
    }

    QFileInfo fileInfo(filePath);
    QString decodedFilename = fileInfo.fileName();
    qint64 fileSize = fileInfo.size();

    qDebug() << "[HttpServer] Streaming file:" << decodedFilename << "size:" << fileSize << "bytes";

    // 检查文件是否存在
    if (!QFile::exists(filePath)) {
        qDebug() << "[HttpServer] File not found:" << filePath;
        return createErrorResponse(404, "File not found");
    }

    // 获取 Range 头
    QString rangeHeader = request.value("Range");
    qDebug() << "[HttpServer] Range header:" << rangeHeader;

    // 解析 Range
    qint64 start = 0, end = fileSize - 1;
    qint64 contentLength = parseRangeHeader(rangeHeader, fileSize, start, end);

    // 验证范围有效性
    if (start < 0 || end >= fileSize || start > end) {
        qDebug() << "[HttpServer] Invalid range:" << start << "-" << end;
        return createErrorResponse(416, "Range not satisfiable");
    }

    // 获取请求的文件块
    qint64 actualFileSize = 0;
    QByteArray fileData = getFileRange(filePath, start, end, actualFileSize);

    if (fileData.isEmpty()) {
        qDebug() << "[HttpServer] Failed to read file range";
        return createErrorResponse(500, "Failed to read file");
    }

    qDebug() << "[HttpServer] Read" << fileData.size() << "bytes from file";

    // 获取 Content-Type
    QString suffix = fileInfo.suffix().toLower();
    QByteArray contentType = getVideoContentType(suffix).toUtf8();

    if (rangeHeader.isEmpty()) {
        // 没有 Range 头，返回整个文件 (200 OK)
        QHttpServerResponse response(fileData, QHttpServerResponse::StatusCode::Ok);
        setResponseHeader(response,"Accept-Ranges", QByteArray("bytes"));
        setResponseHeader(response,"Content-Length", QByteArray::number(fileSize));
        setResponseHeader(response,"Content-Type", contentType);
        setResponseHeader(response,"Connection", QByteArray("keep-alive"));
        setResponseHeader(response,"Cache-Control", QByteArray("no-cache"));

        qDebug() << "[HttpServer] Streaming entire file:" << fileSize << "bytes";

        emit logMessage(QString("Video streamed (full) with token: %1 (%2 bytes)")
                            .arg(decodedFilename).arg(fileSize));

        return response;
    } else {
        // 有 Range 头，返回部分内容 (206 Partial Content)
        QHttpServerResponse response(fileData, QHttpServerResponse::StatusCode::PartialContent);

        // 设置 Content-Range 头
        QByteArray contentRange = QByteArray("bytes ") +
                                  QByteArray::number(start) + "-" +
                                  QByteArray::number(end) + "/" +
                                  QByteArray::number(fileSize);
        setResponseHeader(response,"Content-Range", contentRange);
        setResponseHeader(response,"Content-Length", QByteArray::number(contentLength));
        setResponseHeader(response,"Content-Type", contentType);
        setResponseHeader(response,"Accept-Ranges", QByteArray("bytes"));
        setResponseHeader(response,"Connection", QByteArray("keep-alive"));
        setResponseHeader(response,"Cache-Control", QByteArray("no-cache"));

        qDebug() << "[HttpServer] Streaming range:" << start << "-" << end
                 << "size:" << contentLength << "of" << fileSize;

        emit logMessage(QString("Video streamed (range) with token: %1 (range %2-%3/%4)")
                            .arg(decodedFilename).arg(start).arg(end).arg(fileSize));

        return response;
    }
}



//断点续传相关函数
QString HttpServer::generateSessionId()
{
    return QUuid::createUuid().toString().remove('-').remove('{').remove('}');
}

void HttpServer::cleanupExpiredSessions()
{
    QMutexLocker locker(&m_sessionMutex);
    QDateTime now = QDateTime::currentDateTime();
    QDateTime expiryThreshold = now.addSecs(-3600); // 1小时无活动过期

    // 清理上传会话
    QStringList expiredUploads;
    for (auto it = m_uploadSessions.begin(); it != m_uploadSessions.end(); ++it) {
        if (it.value().lastUpdate < expiryThreshold) {
            if (it.value().file && it.value().file->isOpen()) {
                it.value().file->close();
                delete it.value().file;
            }
            expiredUploads.append(it.key());
        }
    }
    foreach (const QString &id, expiredUploads) {
        m_uploadSessions.remove(id);
        qDebug() << "[HttpServer] Cleaned up expired upload session:" << id;
    }

    // 清理下载会话
    QStringList expiredDownloads;
    for (auto it = m_downloadSessions.begin(); it != m_downloadSessions.end(); ++it) {
        if (it.value().lastAccess < expiryThreshold) {
            expiredDownloads.append(it.key());
        }
    }
    foreach (const QString &token, expiredDownloads) {
        m_downloadSessions.remove(token);
        qDebug() << "[HttpServer] Cleaned up expired download session:" << token;
    }
}

QHttpServerResponse HttpServer::handleResumeUpload(const QHttpServerRequest &request, const QString &sessionId)
{
    qDebug() << "[HttpServer] handleResumeUpload for session:" << sessionId;

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    // 检查会话是否存在
    UploadSession session;
    {
        QMutexLocker locker(&m_sessionMutex);
        if (!m_uploadSessions.contains(sessionId)) {
            qDebug() << "[HttpServer] Upload session not found:" << sessionId;
            return createErrorResponse(404, "Upload session not found");
        }
        session = m_uploadSessions[sessionId];

        // 验证用户
        if (session.account != account) {
            qDebug() << "[HttpServer] Session belongs to another user:" << session.account << "vs" << account;
            return createErrorResponse(403, "Session belongs to another user");
        }
    }

    // 解析 Content-Range
    QString contentRange = request.value("Content-Range");
    qDebug() << "[HttpServer] Content-Range:" << contentRange;

    QRegularExpression rangeRegex("bytes (\\d+)-(\\d+)/(\\d+)");
    QRegularExpressionMatch match = rangeRegex.match(contentRange);

    if (!match.hasMatch()) {
        qDebug() << "[HttpServer] Invalid Content-Range format";
        return createErrorResponse(400, "Invalid Content-Range format");
    }

    qint64 rangeStart = match.captured(1).toLongLong();
    qint64 rangeEnd = match.captured(2).toLongLong();
    qint64 totalSize = match.captured(3).toLongLong();

    QByteArray chunkData = request.body();
    qDebug() << "[HttpServer] Received chunk:" << rangeStart << "-" << rangeEnd
             << "size:" << chunkData.size() << "bytes, total:" << totalSize;

    QString filePath = getFilePath(account, session.filename);

    // 以追加模式打开文件
    QFile file(filePath);
    if (!file.open(QIODevice::Append)) {
        qDebug() << "[HttpServer] Cannot open file for appending:" << file.errorString();
        return createErrorResponse(500, "Cannot open file for appending");
    }

    // 验证写入位置
    if (file.size() != rangeStart) {
        qDebug() << "[HttpServer] Position mismatch: file size" << file.size() << "expected start" << rangeStart;
        file.close();
        QJsonObject result{
            {"receivedSize", file.size()},
            {"filename", session.filename}
        };
        return createErrorResponse(409, "Position mismatch", result);
    }

    qint64 bytesWritten = file.write(chunkData);
    file.flush();
    file.close();

    if (bytesWritten != chunkData.size()) {
        qDebug() << "[HttpServer] Failed to write complete chunk:" << bytesWritten << "vs" << chunkData.size();
        return createErrorResponse(500, "Failed to write chunk");
    }

    // 更新会话状态
    qint64 newReceivedSize = rangeEnd + 1;
    {
        QMutexLocker locker(&m_sessionMutex);
        m_uploadSessions[sessionId].receivedSize = newReceivedSize;
        m_uploadSessions[sessionId].totalSize = totalSize;
        m_uploadSessions[sessionId].lastUpdate = QDateTime::currentDateTime();
    }

    bool isComplete = (newReceivedSize >= totalSize);

    // 优化日志输出：只输出10%、20%等进度，0%已经在第一次上传时输出
    QString fileKey = account + ":" + session.filename;
    static QMap<QString, int> lastProgress;
    int currentProgress = newReceivedSize * 100 / totalSize;
    int roundedProgress = (currentProgress / 10) * 10;

    if (!lastProgress.contains(fileKey)) {
        lastProgress[fileKey] = 0; // 假设0%已经输出过
    }

    if (!isComplete && roundedProgress > 0) {
        if (lastProgress[fileKey] != roundedProgress) {
            emit logMessage(QString("Upload progress: %1 by %2 - %3% (%4 MB / %5 MB)")
                                .arg(session.filename)
                                .arg(account)
                                .arg(roundedProgress)
                                .arg(newReceivedSize / (1024.0 * 1024.0), 0, 'f', 2)
                                .arg(totalSize / (1024.0 * 1024.0), 0, 'f', 2));
            lastProgress[fileKey] = roundedProgress;
        }
    }

    QJsonObject result{
        {"received", newReceivedSize},
        {"total", totalSize},
        {"complete", isComplete},
        {"filename", session.filename}
    };

    if (isComplete) {
        // 上传完成，清理会话

        QString filePath = getFilePath(account, session.filename);
        FileBackupManager::instance().backupFile(account, session.filename, filePath);
        qDebug() << "[HttpServer] Backup created for completed resume upload:" << session.filename;

        {
            QMutexLocker locker(&m_sessionMutex);
            m_uploadSessions.remove(sessionId);
        }
        m_dbManager.emitUserFilesChanged(account);
        emit logMessage(QString("Upload completed: %1 by %2 (total: %3 MB)")
                            .arg(session.filename)
                            .arg(account)
                            .arg(totalSize / (1024.0 * 1024.0), 0, 'f', 2));
        lastProgress.remove(fileKey);
    }

    return createSuccessResponse(isComplete ? "Upload complete" : "Chunk received", result);
}

QHttpServerResponse HttpServer::handleGetUploadProgress(const QHttpServerRequest &request, const QString &sessionId)
{
    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    QMutexLocker locker(&m_sessionMutex);
    if (!m_uploadSessions.contains(sessionId)) {
        return createErrorResponse(404, "Upload session not found");
    }

    const UploadSession &session = m_uploadSessions[sessionId];
    if (session.account != account) {
        return createErrorResponse(403, "Session belongs to another user");
    }

    QJsonObject result{
        {"filename", session.filename},
        {"receivedSize", session.receivedSize},
        {"totalSize", session.totalSize},
        {"isPaused", session.isPaused},
        {"lastUpdate", session.lastUpdate.toString(Qt::ISODate)}
    };

    return createSuccessResponse("Progress retrieved", result);
}

QHttpServerResponse HttpServer::handlePauseUpload(const QHttpServerRequest &request, const QString &sessionId)
{
    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    QMutexLocker locker(&m_sessionMutex);
    if (!m_uploadSessions.contains(sessionId)) {
        return createErrorResponse(404, "Upload session not found");
    }

    UploadSession &session = m_uploadSessions[sessionId];
    if (session.account != account) {
        return createErrorResponse(403, "Session belongs to another user");
    }

    session.isPaused = true;
    session.lastUpdate = QDateTime::currentDateTime();

    QJsonObject result{
        {"filename", session.filename},
        {"receivedSize", session.receivedSize},
        {"totalSize", session.totalSize}
    };

    return createSuccessResponse("Upload paused", result);
}


// ============ 回收站处理函数 ============

QHttpServerResponse HttpServer::handleGetRecycleBin(const QHttpServerRequest &request)
{
    qDebug() << "[HttpServer] handleGetRecycleBin called";

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    QList<FileInfo> files = m_dbManager.getRecycleBinFiles(account);

    QJsonArray fileArray;
    for (const FileInfo &file : files) {
        QFileInfo fileInfo(file.filePath);
        QJsonObject obj;
        obj["name"] = file.fileName;
        obj["originalName"] = extractOriginalName(file.fileName);  // 提取原始文件名
        obj["size"] = fileInfo.size();
        obj["deletedTime"] = fileInfo.lastModified().toString(Qt::ISODate);
        fileArray.append(obj);
    }

    QJsonObject result{
        {"account", account},
        {"files", fileArray},
        {"count", fileArray.size()}
    };

    return createSuccessResponse("Recycle bin files retrieved", result);
}

QHttpServerResponse HttpServer::handleRestoreFromRecycleBin(const QHttpServerRequest &request, const QString &filename)
{
    qDebug() << "[HttpServer] handleRestoreFromRecycleBin called for:" << filename;

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    if (filename.isEmpty()) {
        return createErrorResponse(400, "Filename cannot be empty");
    }

    if (m_dbManager.restoreFromRecycleBin(account, filename)) {
        emit logMessage(QString("File restored from recycle bin: %1 by %2").arg(filename).arg(account));
        return createSuccessResponse("File restored successfully");
    }

    return createErrorResponse(500, "Failed to restore file");
}

QHttpServerResponse HttpServer::handlePermanentDeleteFromRecycleBin(const QHttpServerRequest &request, const QString &filename)
{
    qDebug() << "[HttpServer] handlePermanentDeleteFromRecycleBin called for:" << filename;

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    if (filename.isEmpty()) {
        return createErrorResponse(400, "Filename cannot be empty");
    }

    if (m_dbManager.permanentlyDeleteFromRecycleBin(account, filename)) {
        emit logMessage(QString("File permanently deleted from recycle bin: %1 by %2").arg(filename).arg(account));
        return createSuccessResponse("File permanently deleted");
    }

    return createErrorResponse(500, "Failed to permanently delete file");
}

QHttpServerResponse HttpServer::handleEmptyRecycleBin(const QHttpServerRequest &request)
{
    qDebug() << "[HttpServer] handleEmptyRecycleBin called";

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    if (m_dbManager.emptyRecycleBin(account)) {
        emit logMessage(QString("Recycle bin emptied by %1").arg(account));
        return createSuccessResponse("Recycle bin emptied");
    }

    return createErrorResponse(500, "Failed to empty recycle bin");
}

// 辅助函数：从回收站文件名中提取原始文件名
QString HttpServer::extractOriginalName(const QString &recycledFileName)
{
    // 文件名格式: yyyyMMdd_HHmmss_zzz_原始文件名
    int firstUnderscore = recycledFileName.indexOf('_');
    if (firstUnderscore == -1) return recycledFileName;

    int secondUnderscore = recycledFileName.indexOf('_', firstUnderscore + 1);
    if (secondUnderscore == -1) return recycledFileName;

    int thirdUnderscore = recycledFileName.indexOf('_', secondUnderscore + 1);
    if (thirdUnderscore != -1) {
        return recycledFileName.mid(thirdUnderscore + 1);
    }

    return recycledFileName.mid(secondUnderscore + 1);
}


void HttpServer::cleanupExpiredRecycleBinFiles()
{
    qDebug() << "[HttpServer] Cleaning expired recycle bin files...";

    QList<UserInfo> allUsers = m_dbManager.getAllUsers();
    int cleanedCount = 0;

    for (const UserInfo &user : allUsers) {
        if (m_dbManager.cleanExpiredRecycleBinFiles(user.account, 30)) {
            cleanedCount++;
        }
    }

    if (cleanedCount > 0) {
        qDebug() << "[HttpServer] Cleaned expired recycle bin files for" << cleanedCount << "users";
    }
}


// ============ 回收站处理函数 ============

QHttpServerResponse HttpServer::handleRestoreAllFromRecycleBin(const QHttpServerRequest &request)
{
    qDebug() << "[HttpServer] handleRestoreAllFromRecycleBin called";

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    // 获取回收站中的所有文件
    QList<FileInfo> files = m_dbManager.getRecycleBinFiles(account);

    if (files.isEmpty()) {
        QJsonObject result{
            {"restored", 0},
            {"failed", 0},
            {"message", "Recycle bin is empty"}
        };
        return createSuccessResponse("No files to restore", result);
    }

    int successCount = 0;
    int failCount = 0;
    QStringList failedFiles;

    // 逐个恢复文件
    for (const FileInfo &file : files) {
        if (m_dbManager.restoreFromRecycleBin(account, file.fileName)) {
            successCount++;
            qDebug() << "[HttpServer] Restored file:" << file.fileName;
        } else {
            failCount++;
            failedFiles.append(file.fileName);
            qDebug() << "[HttpServer] Failed to restore file:" << file.fileName;
        }
    }

    emit logMessage(QString("Restored %1 files from recycle bin for %2 (failed: %3)")
                        .arg(successCount).arg(account).arg(failCount));

    QJsonObject result{
        {"restored", successCount},
        {"failed", failCount}
    };

    if (failCount > 0) {
        result["failedFiles"] = QJsonArray::fromStringList(failedFiles);
    }

    QString message = QString("Restored %1 files").arg(successCount);
    if (failCount > 0) {
        message += QString(", %1 files failed").arg(failCount);
    }

    return createSuccessResponse(message, result);
}


// 在文件开头附近添加（其他辅助函数附近）
QJsonObject HttpServer::parseJsonBody(const QHttpServerRequest &request)
{
    QByteArray body = request.body();
    QJsonParseError error;
    QJsonDocument doc = QJsonDocument::fromJson(body, &error);

    if (error.error != QJsonParseError::NoError) {
        qDebug() << "[HttpServer] JSON parse error:" << error.errorString();
        return QJsonObject();
    }

    return doc.object();
}

// ============ 分享处理函数 ============

QHttpServerResponse HttpServer::handleCreateShare(const QHttpServerRequest &request)
{
    qDebug() << "[HttpServer] handleCreateShare called";

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    QJsonObject req = parseJsonBody(request);
    QString fileName = req["fileName"].toString();

    if (fileName.isEmpty()) {
        return createErrorResponse(400, "File name required");
    }

    qDebug() << "[HttpServer] User" << account << "sharing file:" << fileName;

    // 检查文件是否存在
    QString filePath = getFilePath(account, fileName);
    if (!QFile::exists(filePath)) {
        qDebug() << "[HttpServer] File not found:" << filePath;
        return createErrorResponse(404, "File not found");
    }

    // 创建分享
    QString shareCode = m_dbManager.createShare(account, fileName, filePath);
    if (shareCode.isEmpty()) {
        return createErrorResponse(500, "Failed to create share");
    }

    QJsonObject result;
    result["shareCode"] = shareCode;
    result["shareUrl"] = QString("http://%1:%2/s/%3")
                             .arg(getServerAddress()).arg(m_serverPort).arg(shareCode);

    emit logMessage(QString("User %1 shared file: %2 (code: %3)")
                        .arg(account).arg(fileName).arg(shareCode));

    return createSuccessResponse("Share created", result);
}

QHttpServerResponse HttpServer::handleShareDownload(const QHttpServerRequest &request,
                                                    const QString &shareCode)
{
    // 获取分享信息
    ShareInfo info = m_dbManager.getShareByCode(shareCode);
    if (info.shareCode.isEmpty()) {
        return createErrorResponse(404, "Share link not found or expired");
    }

    // 检查文件是否存在
    if (!QFile::exists(info.filePath)) {
        m_dbManager.cancelShare(shareCode);
        return createErrorResponse(404, "File no longer available");
    }

    // 获取文件大小
    QFileInfo fileInfo(info.filePath);
    qint64 fileSize = fileInfo.size();

    // 支持断点续传
    QString rangeHeader = request.value("Range");
    qint64 start = 0;
    qint64 end = fileSize - 1;

    if (!rangeHeader.isEmpty()) {
        QRegularExpression rangeRegex("bytes=(\\d*)-(\\d*)");
        QRegularExpressionMatch match = rangeRegex.match(rangeHeader);
        if (match.hasMatch()) {
            QString startStr = match.captured(1);
            QString endStr = match.captured(2);
            if (!startStr.isEmpty()) start = startStr.toLongLong();
            if (!endStr.isEmpty()) end = endStr.toLongLong();
            if (start < 0) start = 0;
            if (end >= fileSize) end = fileSize - 1;
        }
    }

    // 读取文件
    QFile file(info.filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return createErrorResponse(500, "Cannot open file");
    }
    if (!file.seek(start)) {
        file.close();
        return createErrorResponse(500, "Cannot seek in file");
    }
    qint64 bytesToRead = end - start + 1;
    QByteArray fileData = file.read(bytesToRead);
    file.close();

    // 创建响应
    bool isPartial = (start > 0 || end < fileSize - 1);
    QHttpServerResponse response(fileData,
                                 isPartial ? QHttpServerResponse::StatusCode::PartialContent
                                           : QHttpServerResponse::StatusCode::Ok);

    setResponseHeader(response,"Content-Type", "application/octet-stream");

    // ========== 关键：完全复制普通下载的方式 ==========
    // 普通下载是这样写的：
    // setResponseHeader(response,"Content-Disposition",
    //                    QByteArray("attachment; filename=\"") + filename.toUtf8() + "\"");
    // 分享下载也用完全一样的方式
    setResponseHeader(response,"Content-Disposition",
                       QByteArray("attachment; filename=\"") + info.fileName.toUtf8() + "\"");
    // ================================================

    setResponseHeader(response,"Content-Length", QByteArray::number(fileData.size()));
    setResponseHeader(response,"Accept-Ranges", "bytes");

    if (isPartial) {
        QByteArray contentRange = "bytes " + QByteArray::number(start) + "-" +
                                  QByteArray::number(end) + "/" + QByteArray::number(fileSize);
        setResponseHeader(response,"Content-Range", contentRange);
    }

    // 进度日志（每10%输出一次）
    static QMap<QString, int> lastProgress;
    if (fileSize > 0 && start > 0) {
        int currentProgress = (start * 100) / fileSize;
        int roundedProgress = (currentProgress / 10) * 10;
        if (roundedProgress > 0 && lastProgress.value(shareCode, -1) != roundedProgress) {
            emit logMessage(QString("Share download progress: %1 via code %2 - %3% (%4 MB / %5 MB)")
                                .arg(info.fileName)
                                .arg(shareCode)
                                .arg(roundedProgress)
                                .arg(start / (1024.0 * 1024.0), 0, 'f', 2)
                                .arg(fileSize / (1024.0 * 1024.0), 0, 'f', 2));
            lastProgress[shareCode] = roundedProgress;
        }
        if (end == fileSize - 1) {
            emit logMessage(QString("Share download completed: %1 via code %2 (size: %3 MB)")
                                .arg(info.fileName)
                                .arg(shareCode)
                                .arg(fileSize / (1024.0 * 1024.0), 0, 'f', 2));
            lastProgress.remove(shareCode);
        }
    }

    return response;
}

QHttpServerResponse HttpServer::handleGetShareList(const QHttpServerRequest &request)
{
    qDebug() << "[HttpServer] handleGetShareList called";

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    QList<ShareInfo> shares = m_dbManager.getUserShares(account);

    QJsonArray shareArray;
    for (const ShareInfo &info : shares) {
        QJsonObject obj;
        obj["shareCode"] = info.shareCode;
        obj["fileName"] = info.fileName;
        obj["createdTime"] = info.createdTime.toString(Qt::ISODate);
        obj["shareUrl"] = QString("http://%1:%2/s/%3")
                              .arg(getServerAddress()).arg(m_serverPort).arg(info.shareCode);
        shareArray.append(obj);
    }

    QJsonObject result;
    result["shares"] = shareArray;
    result["count"] = shareArray.size();

    qDebug() << "[HttpServer] Returning" << shareArray.size() << "shares for user" << account;

    return createSuccessResponse("Share list retrieved", result);
}

QHttpServerResponse HttpServer::handleCancelShare(const QHttpServerRequest &request,
                                                  const QString &shareCode)
{
    qDebug() << "[HttpServer] handleCancelShare called for code:" << shareCode;

    QString account;
    if (!authenticateUser(request, account)) {
        return createErrorResponse(401, "Unauthorized");
    }

    // 验证分享属于当前用户
    ShareInfo info = m_dbManager.getShareByCode(shareCode);
    if (info.shareCode.isEmpty()) {
        return createErrorResponse(404, "Share not found");
    }

    if (info.ownerAccount != account) {
        qDebug() << "[HttpServer] User" << account << "tried to cancel share belonging to"
                 << info.ownerAccount;
        return createErrorResponse(403, "You don't own this share");
    }

    if (m_dbManager.cancelShare(shareCode)) {
        emit logMessage(QString("User %1 cancelled share: %2").arg(account).arg(shareCode));
        return createSuccessResponse("Share cancelled");
    }

    return createErrorResponse(500, "Failed to cancel share");
}
