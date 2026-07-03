#ifndef SIMPLESERVERCONSOLE_H
#define SIMPLESERVERCONSOLE_H

#include <QWidget>
#include <QTextEdit>
#include <QPushButton>
#include <QLineEdit>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QDateTime>
#include <QFile>
#include <QDir>
#include <QLabel>
#include "HttpServer.h"

class SimpleServerConsole : public QWidget
{
    Q_OBJECT

public:
    explicit SimpleServerConsole(quint16 port = 8080, QWidget *parent = nullptr);  // 修改默认端口为8080
    ~SimpleServerConsole();

    void startServer(quint16 port);
    void stopServer();

    // 日志函数
    void logMessage(const QString &message, const QString &type = "INFO",
                    const QString &client = "");

    // 服务器状态
    bool isServerRunning() const { return m_serverRunning; }
    quint16 getServerPort() const { return m_serverPort; }
    void setServerPort(quint16 port) { m_serverPort = port; }

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void onStartStopClicked();
    void onSendCommand();
    void onClearConsole();

    // 服务器信号处理
    void onServerStarted(quint16 port);
    void onServerStopped();
    void onClientConnected(const QString &clientId);
    void onClientDisconnected(const QString &clientId);
    void onUserStatusChanged(const QString &account, int status);
    void onLogMessageReceived(const QString &message);

private:
    void setupUI();
    void setupConnections();
    void saveLogToFile();
    QString getLogFileName() const;
    void appendToConsole(const QString &text, const QString &color = "white");
    void updateWindowTitle();
    void updateStatusLabel();

    HttpServer *m_server;
    bool m_serverRunning;
    quint16 m_serverPort;
    QDateTime m_startTime;
    QVector<QString> m_logBuffer;

    // UI组件
    QTextEdit *m_console;
    QLineEdit *m_commandInput;
    QPushButton *m_startStopBtn;
    QPushButton *m_clearBtn;
    QPushButton *m_sendBtn;
    QLabel *m_statusLabel;

    bool m_isProcessingStop;
    bool m_isServerStopped;

};

#endif // SIMPLESERVERCONSOLE_H
