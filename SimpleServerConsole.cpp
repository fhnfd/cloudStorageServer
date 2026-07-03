#include "SimpleServerConsole.h"
#include <QCloseEvent>
#include <QScrollBar>
#include <QPalette>
#include <QFont>
#include <QDebug>
#include <QMessageBox>
#include <QStyle>
#include <QApplication>
#include <QTimer>

SimpleServerConsole::SimpleServerConsole(quint16 port, QWidget *parent)
    : QWidget(parent)
    , m_server(new HttpServer(this))
    , m_serverRunning(false)
    , m_serverPort(port)
    , m_isProcessingStop(false)
    , m_isServerStopped(false)
{
    // 确保数据库已初始化
    if (!DatabaseManager::instance().isOpen()) {
        qDebug() << "[CONSOLE] Database not open, attempting to initialize...";
        if (!DatabaseManager::instance().initialize()) {
            qDebug() << "[CONSOLE ERROR] Failed to initialize database";
        }
    }

    // 设置窗口
    setWindowTitle(QString("网盘HTTP服务器控制台 - 端口 %1").arg(port));
    setGeometry(100, 100, 900, 600);

    // 设置黑色控制台风格
    setAutoFillBackground(true);
    QPalette palette;
    palette.setColor(QPalette::Window, QColor(30, 30, 30));
    palette.setColor(QPalette::WindowText, Qt::white);
    this->setPalette(palette);

    setupUI();
    setupConnections();

    // 初始日志
    appendToConsole(QString("=== 网盘HTTP服务器控制台 (端口: %1) ===").arg(port), "white");
    appendToConsole("输入 'help' 查看可用命令", "#AAAAAA");
    appendToConsole(QString("准备启动HTTP服务器，端口: %1...").arg(port), "#AAAAAA");
    appendToConsole("", "white");

    updateStatusLabel();
}

SimpleServerConsole::~SimpleServerConsole()
{
    stopServer();
    saveLogToFile();
}

void SimpleServerConsole::setupUI()
{
    // 主布局
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(5);
    mainLayout->setContentsMargins(10, 10, 10, 10);

    // 状态标签
    m_statusLabel = new QLabel(this);
    m_statusLabel->setStyleSheet(
        "QLabel {"
        "    color: #FF5555;"
        "    font-family: 'Segoe UI';"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    padding: 5px;"
        "    border: 1px solid #555555;"
        "    border-radius: 3px;"
        "    background-color: #222222;"
        "}"
        );
    mainLayout->addWidget(m_statusLabel);

    // 控制台显示区域
    m_console = new QTextEdit(this);
    m_console->setReadOnly(true);

    // 设置控制台样式
    QFont consoleFont("Consolas", 10);
    m_console->setFont(consoleFont);
    m_console->setStyleSheet(
        "QTextEdit {"
        "    background-color: black;"
        "    color: white;"
        "    border: 2px solid #555555;"
        "    border-radius: 5px;"
        "    padding: 10px;"
        "    selection-background-color: #555555;"
        "    font-family: 'Consolas';"
        "    font-size: 10px;"
        "}"
        );

    mainLayout->addWidget(m_console, 1);

    // 底部控制区域
    QHBoxLayout *controlLayout = new QHBoxLayout();

    // 命令输入框
    m_commandInput = new QLineEdit(this);
    m_commandInput->setPlaceholderText(QString("输入命令 (当前端口: %1)...").arg(m_serverPort));
    m_commandInput->setStyleSheet(
        "QLineEdit {"
        "    background-color: #222222;"
        "    color: white;"
        "    border: 1px solid #555555;"
        "    border-radius: 3px;"
        "    padding: 8px;"
        "    font-family: 'Consolas';"
        "    font-size: 11px;"
        "}"
        "QLineEdit:focus {"
        "    border: 1px solid #0078D7;"
        "}"
        );

    // 发送按钮
    m_sendBtn = new QPushButton("发送", this);
    m_sendBtn->setStyleSheet(
        "QPushButton {"
        "    background-color: #0078D7;"
        "    color: white;"
        "    border: none;"
        "    border-radius: 3px;"
        "    padding: 8px 15px;"
        "    font-family: 'Segoe UI';"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    min-width: 70px;"
        "}"
        "QPushButton:hover {"
        "    background-color: #005A9E;"
        "}"
        "QPushButton:pressed {"
        "    background-color: #004578;"
        "}"
        "QPushButton:disabled {"
        "    background-color: #555555;"
        "    color: #AAAAAA;"
        "}"
        );

    // 清空按钮
    m_clearBtn = new QPushButton("清空", this);
    m_clearBtn->setStyleSheet(
        "QPushButton {"
        "    background-color: #555555;"
        "    color: white;"
        "    border: none;"
        "    border-radius: 3px;"
        "    padding: 8px 15px;"
        "    font-family: 'Segoe UI';"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    min-width: 70px;"
        "}"
        "QPushButton:hover {"
        "    background-color: #666666;"
        "}"
        "QPushButton:pressed {"
        "    background-color: #444444;"
        "}"
        );

    // 启动/停止按钮
    m_startStopBtn = new QPushButton("启动HTTP服务器", this);
    m_startStopBtn->setStyleSheet(
        "QPushButton {"
        "    background-color: #28a745;"
        "    color: white;"
        "    border: none;"
        "    border-radius: 3px;"
        "    padding: 8px 15px;"
        "    font-family: 'Segoe UI';"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    min-width: 100px;"
        "}"
        "QPushButton:hover {"
        "    background-color: #218838;"
        "}"
        "QPushButton:pressed {"
        "    background-color: #1e7e34;"
        "}"
        );

    controlLayout->addWidget(m_commandInput, 1);
    controlLayout->addWidget(m_sendBtn);
    controlLayout->addWidget(m_clearBtn);
    controlLayout->addWidget(m_startStopBtn);

    mainLayout->addLayout(controlLayout);
}

void SimpleServerConsole::setupConnections()
{
    // 按钮连接
    connect(m_startStopBtn, &QPushButton::clicked,
            this, &SimpleServerConsole::onStartStopClicked);
    connect(m_sendBtn, &QPushButton::clicked,
            this, &SimpleServerConsole::onSendCommand);
    connect(m_clearBtn, &QPushButton::clicked,
            this, &SimpleServerConsole::onClearConsole);
    connect(m_commandInput, &QLineEdit::returnPressed,
            this, &SimpleServerConsole::onSendCommand);

    // ============ 服务器信号连接 ============
    connect(m_server, &HttpServer::serverStarted,
            this, &SimpleServerConsole::onServerStarted);
    connect(m_server, &HttpServer::serverStopped,
            this, &SimpleServerConsole::onServerStopped);

    // 不再连接 clientConnected 和 clientDisconnected 信号
    // connect(m_server, &HttpServer::clientConnected,
    //         this, &SimpleServerConsole::onClientConnected);
    // connect(m_server, &HttpServer::clientDisconnected,
    //         this, &SimpleServerConsole::onClientDisconnected);

    connect(m_server, &HttpServer::userStatusChanged,
            this, &SimpleServerConsole::onUserStatusChanged);

    // 每次用户状态变化时更新状态标签
    connect(m_server, &HttpServer::userStatusChanged,
            this, &SimpleServerConsole::updateStatusLabel);

    // ============ 日志信号连接 ============
    connect(m_server, &HttpServer::logMessage,
            this, &SimpleServerConsole::onLogMessageReceived);
}

void SimpleServerConsole::startServer(quint16 port)
{
    if (!m_serverRunning) {
        m_startTime = QDateTime::currentDateTime();
        m_serverPort = port;

        logMessage(QString("正在启动HTTP服务器，端口: %1...").arg(port), "SYSTEM");

        if (m_server->startServer(port)) {
            // 成功启动会在 onServerStarted 中处理
        } else {
            logMessage(QString("启动HTTP服务器失败，端口: %1").arg(port), "ERROR");
        }
    }
}

void SimpleServerConsole::stopServer()
{
    if (m_serverRunning) {
        logMessage("正在停止HTTP服务器...", "SYSTEM");

        // 先停止服务器
        m_server->stopServer();

        // 等待一小段时间让服务器完成清理
        QCoreApplication::processEvents();
        QThread::msleep(500);

        m_serverRunning = false;
        updateStatusLabel();

    }
}



void SimpleServerConsole::logMessage(const QString &message, const QString &type, const QString &client)
{
    QString timestamp = QDateTime::currentDateTime().toString("HH:mm:ss");
    QString logEntry;

    if (!client.isEmpty()) {
        logEntry = QString("[%1] [%2] [%3] %4")
                       .arg(timestamp)
                       .arg(type)
                       .arg(client)
                       .arg(message);
    } else {
        logEntry = QString("[%1] [%2] %3")
                       .arg(timestamp)
                       .arg(type)
                       .arg(message);
    }

    // 存储到缓冲区
    m_logBuffer.append(logEntry);

    // 显示到控制台
    QString color = "white";
    if (type == "ERROR") color = "#FF5555";
    else if (type == "WARNING") color = "#FFAA00";
    else if (type == "INFO") color = "#55AAFF";
    else if (type == "SYSTEM") color = "white";
    else if (type == "CLIENT") color = "#FF55FF";
    else if (type == "SERVER") color = "#00FFFF";

    appendToConsole(logEntry, color);
}

void SimpleServerConsole::appendToConsole(const QString &text, const QString &color)
{
    m_console->moveCursor(QTextCursor::End);
    m_console->textCursor().insertHtml(
        QString("<span style='color: %1;'>%2</span><br>")
            .arg(color)
            .arg(text.toHtmlEscaped())
        );

    // 自动滚动到底部
    QScrollBar *scrollBar = m_console->verticalScrollBar();
    scrollBar->setValue(scrollBar->maximum());
}

// ============ 命令处理 ============
void SimpleServerConsole::onStartStopClicked()
{
    if (!m_serverRunning) {
        startServer(m_serverPort);
    } else {
        stopServer();
    }
}

void SimpleServerConsole::onSendCommand()
{
    QString command = m_commandInput->text().trimmed();
    if (command.isEmpty()) return;

    // 显示输入的命令
    appendToConsole("> " + command, "#FFFF55");

    // 处理命令
    if (command.toLower() == "help") {
        appendToConsole("可用命令:", "white");
        appendToConsole("  help          - 显示帮助", "#AAAAAA");
        appendToConsole("  port [num]    - 修改服务器端口 (需要重启)", "#AAAAAA");
        appendToConsole("  start [port]  - 在指定端口启动HTTP服务器", "#AAAAAA");
        appendToConsole("  stop          - 停止HTTP服务器", "#AAAAAA");
        appendToConsole("  clear         - 清空控制台", "#AAAAAA");
        appendToConsole("  status        - 显示服务器状态", "#AAAAAA");
        appendToConsole("  users         - 显示当前在线用户数量", "#AAAAAA");
        appendToConsole("  exit          - 退出程序", "#AAAAAA");
        appendToConsole("", "#AAAAAA");
        appendToConsole("HTTP API端点:", "white");
        appendToConsole("  POST   /api/login     - 登录 (JSON)", "#AAAAAA");
        appendToConsole("  POST   /api/logout    - 登出 (需要Authorization头)", "#AAAAAA");
        appendToConsole("  POST   /api/register  - 注册 (JSON)", "#AAAAAA");
        appendToConsole("  GET    /api/files     - 获取文件列表 (需要Authorization头)", "#AAAAAA");
        appendToConsole("  POST   /api/upload    - 上传文件 (multipart/form-data)", "#AAAAAA");
        appendToConsole("  GET    /api/download/[filename] - 下载文件", "#AAAAAA");
        appendToConsole("  DELETE /api/delete/[filename]   - 删除文件", "#AAAAAA");
        appendToConsole("  PUT    /api/rename    - 重命名文件 (JSON)", "#AAAAAA");
        appendToConsole("  GET    /api/preview/[filename]  - 预览文件", "#AAAAAA");
        appendToConsole("", "#AAAAAA");
        appendToConsole("认证方式: Authorization: Bearer {账号}", "#FFFF55");
    }
    else if (command.toLower().startsWith("port ")) {
        QStringList parts = command.split(" ");
        if (parts.size() > 1) {
            bool ok;
            quint16 newPort = parts[1].toUShort(&ok);
            if (ok && newPort >= 1024 && newPort <= 65535) {
                if (!m_serverRunning) {
                    m_serverPort = newPort;
                    updateWindowTitle();
                    m_commandInput->setPlaceholderText(
                        QString("输入命令 (当前端口: %1)...").arg(newPort));
                    logMessage(QString("端口已修改为: %1").arg(newPort), "SYSTEM");
                } else {
                    logMessage("服务器正在运行，无法修改端口。请先停止服务器。", "ERROR");
                }
            } else {
                logMessage("无效的端口号 (1024-65535)", "ERROR");
            }
        }
    }
    else if (command.toLower().startsWith("start")) {
        QStringList parts = command.split(" ");
        quint16 port = m_serverPort;

        if (parts.size() > 1) {
            bool ok;
            port = parts[1].toUShort(&ok);
            if (!ok || port < 1024) {
                logMessage("无效的端口号，使用当前端口 " + QString::number(m_serverPort), "WARNING");
                port = m_serverPort;
            }
        }

        startServer(port);
    }
    else if (command.toLower() == "stop") {
        stopServer();
    }
    else if (command.toLower() == "clear") {
        onClearConsole();
    }
    else if (command.toLower() == "status") {
        QString status = m_serverRunning ? "运行中" : "已停止";
        appendToConsole(QString("HTTP服务器状态: %1").arg(status),
                        m_serverRunning ? "white" : "#FF5555");
        if (m_serverRunning) {
            appendToConsole(QString("端口: %1").arg(m_server->getServerPort()), "#AAAAAA");
            appendToConsole(QString("地址: http://%1:%2")
                                .arg(m_server->getServerAddress())
                                .arg(m_server->getServerPort()), "#AAAAAA");
            appendToConsole(QString("在线用户: %1").arg(m_server->getOnlineUserCount()), "#AAAAAA");
            appendToConsole(QString("TCP连接数: %1").arg(m_server->getClientCount()), "#888888"); // 可选，显示原始客户端连接数
        } else {
            appendToConsole(QString("配置端口: %1").arg(m_serverPort), "#AAAAAA");
        }
    }
    else if (command.toLower() == "users") {
        if (m_serverRunning) {
            appendToConsole(QString("当前在线用户: %1").arg(m_server->getOnlineUserCount()), "#AAAAAA");
        } else {
            appendToConsole("服务器未运行", "#FF5555");
        }
    }
    else if (command.toLower() == "exit") {
        close();
    }
    else {
        appendToConsole("未知命令。输入 'help' 查看可用命令。", "#FF5555");
    }

    m_commandInput->clear();
}

void SimpleServerConsole::onClearConsole()
{
    m_console->clear();
    // 重新添加标题
    appendToConsole(QString("=== 网盘HTTP服务器控制台 (端口: %1) ===").arg(m_serverPort), "white");
    appendToConsole("控制台已清空", "#AAAAAA");
    appendToConsole("", "white");
}

// ============ 服务器信号处理 ============
void SimpleServerConsole::onServerStarted(quint16 port)
{
    m_serverRunning = true;
    m_serverPort = port;
    m_isServerStopped = false;

    m_startStopBtn->setText("停止HTTP服务器");
    m_startStopBtn->setStyleSheet(
        "QPushButton {"
        "    background-color: #dc3545;"
        "    color: white;"
        "    border: none;"
        "    border-radius: 3px;"
        "    padding: 8px 15px;"
        "    font-family: 'Segoe UI';"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    min-width: 100px;"
        "}"
        "QPushButton:hover {"
        "    background-color: #c82333;"
        "}"
        "QPushButton:pressed {"
        "    background-color: #bd2130;"
        "}"
        );

    updateWindowTitle();
    updateStatusLabel();

    logMessage(QString("HTTP服务器启动成功，端口: %1").arg(port), "SYSTEM");
}

void SimpleServerConsole::onServerStopped()
{
    qDebug() << "SimpleServerConsole: onServerStopped called, m_isServerStopped =" << m_isServerStopped;

    // 如果已经处理过停止事件，直接返回
    if (m_isServerStopped) {
        qDebug() << "Server stop already processed, ignoring duplicate call";
        return;
    }

    // 立即设置标志，防止重复处理
    m_isServerStopped = true;
    m_serverRunning = false;

    m_startStopBtn->setText("启动HTTP服务器");
    m_startStopBtn->setStyleSheet(
        "QPushButton {"
        "    background-color: #28a745;"
        "    color: white;"
        "    border: none;"
        "    border-radius: 3px;"
        "    padding: 8px 15px;"
        "    font-family: 'Segoe UI';"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    min-width: 100px;"
        "}"
        "QPushButton:hover {"
        "    background-color: #218838;"
        "}"
        "QPushButton:pressed {"
        "    background-color: #1e7e34;"
        "}"
        );

    updateWindowTitle();
    updateStatusLabel();  // 这会显示客户端数量为0

    // 只输出一次日志
    logMessage("HTTP服务器已停止", "SYSTEM");

    // 自动保存日志
    saveLogToFile();
}

void SimpleServerConsole::onClientConnected(const QString &clientId)
{
    logMessage(QString("客户端已连接 (ID: %1)").arg(clientId),
               "CLIENT", clientId);
    //updateStatusLabel();
}

void SimpleServerConsole::onClientDisconnected(const QString &clientId)
{
    logMessage(QString("客户端已断开 (ID: %1)").arg(clientId),
               "CLIENT", clientId);
    //updateStatusLabel();
}

void SimpleServerConsole::onUserStatusChanged(const QString &account, int status)
{
    QString statusStr = (status == 1) ? "在线" : "离线";
    logMessage(QString("用户状态变化: %1 现在%2").arg(account).arg(statusStr),
               "INFO", QString("User-%1").arg(account));
}

// ============ 日志接收处理 ============
void SimpleServerConsole::onLogMessageReceived(const QString &message)
{
    // 直接显示服务器转发的日志消息
    logMessage(message, "SERVER");
}

// ============ 辅助函数 ============
void SimpleServerConsole::updateWindowTitle()
{
    QString status = m_serverRunning ? "运行中" : "已停止";
    setWindowTitle(QString("网盘HTTP服务器控制台 - 端口 %1 [%2]").arg(m_serverPort).arg(status));
}

void SimpleServerConsole::updateStatusLabel()
{
    QString statusText;
    if (m_serverRunning) {
        QString address = m_server->getServerAddress();
        int onlineCount = m_server->getOnlineUserCount();  // **使用在线用户数量**

        statusText = QString("状态: 运行中 | 端口: %1 | 地址: http://%2:%1 | 在线用户: %3")
                         .arg(m_serverPort)
                         .arg(address)
                         .arg(onlineCount);  // **显示在线用户数量**

        m_statusLabel->setStyleSheet(
            "QLabel {"
            "    color: white;"
            "    font-family: 'Segoe UI';"
            "    font-size: 11px;"
            "    font-weight: bold;"
            "    padding: 5px;"
            "    border: 1px solid white;"
            "    border-radius: 3px;"
            "    background-color: #222222;"
            "}"
            );
    } else {
        statusText = QString("状态: 已停止 | 配置端口: %1").arg(m_serverPort);
        m_statusLabel->setStyleSheet(
            "QLabel {"
            "    color: #FF5555;"
            "    font-family: 'Segoe UI';"
            "    font-size: 11px;"
            "    font-weight: bold;"
            "    padding: 5px;"
            "    border: 1px solid #FF5555;"
            "    border-radius: 3px;"
            "    background-color: #222222;"
            "}"
            );
    }
    m_statusLabel->setText(statusText);
}

void SimpleServerConsole::closeEvent(QCloseEvent *event)
{
    qDebug() << "SimpleServerConsole: Close event triggered";

    // 停止服务器
    if (m_serverRunning) {
        logMessage("正在停止HTTP服务器...", "SYSTEM");
        m_server->stopServer();

        // 给服务器足够时间完成清理
        for (int i = 0; i < 5; ++i) {
            QCoreApplication::processEvents();
            QThread::msleep(200);
        }

        m_serverRunning = false;
    }

    // 保存日志
    saveLogToFile();

    qDebug() << "SimpleServerConsole: Accepting close event";
    event->accept();
}

void SimpleServerConsole::saveLogToFile()
{
    if (m_logBuffer.isEmpty()) {
        return;
    }

    // 确保日志目录存在
    QString baseDir = "D:/NetSharingServer/ServerLog";
    QDir dir(baseDir);
    if (!dir.exists()) {
        dir.mkpath(".");
    }

    // 创建以日期命名的文件夹
    QString dateStr = QDate::currentDate().toString("yyyy-MM-dd");
    QString dateDir = baseDir + "/" + dateStr;
    QDir(dateDir).mkpath(".");

    // 生成以退出时间命名的日志文件
    QString timeStr = QTime::currentTime().toString("HH-mm-ss");
    QString fileName = QString("%1/server_%2.log").arg(dateDir).arg(timeStr);

    QFile file(fileName);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QString content;

        // 构建头部信息
        content += "=== 网盘HTTP服务器日志 ===\n";
        content += "启动时间: " + m_startTime.toString("yyyy-MM-dd HH:mm:ss") + "\n";
        content += "结束时间: " + QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss") + "\n";
        if (m_serverRunning) {
            content += "运行时长: " + QString::number(m_startTime.secsTo(QDateTime::currentDateTime())) + "秒\n";
        }
        content += "服务器端口: " + QString::number(m_serverPort) + "\n";
        content += "=================================\n\n";

        // 添加所有日志条目
        for (const QString &logEntry : m_logBuffer) {
            content += logEntry + "\n";
        }

        // 添加统计信息
        content += "\n=== 会话统计 ===\n";
        content += "总日志条目: " + QString::number(m_logBuffer.size()) + "\n";
        content += "服务器状态: " + QString(m_serverRunning ? "运行中" : "已停止") + "\n";
        content += "最大客户端数: " + QString::number(m_server ? m_server->getClientCount() : 0) + "\n";
        content += "=================================\n";

        // 直接写入UTF-8编码的内容
        file.write(content.toUtf8());
        file.close();

        // 清空缓冲区
        m_logBuffer.clear();
    }
}

QString SimpleServerConsole::getLogFileName() const
{
    QString dateStr = QDate::currentDate().toString("yyyy-MM-dd");
    QString timeStr = QTime::currentTime().toString("HH-mm-ss");
    return QString("D:/NetSharingServer/ServerLog/%1/server_%2.log")
        .arg(dateStr)
        .arg(timeStr);
}
