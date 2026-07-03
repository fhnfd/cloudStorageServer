#include <QApplication>
#include "UserListWidget.h"
#include "DatabaseManager.h"
#include <QMessageBox>
#include <QDir>
#include "SimpleServerConsole.h"
#include "FileBackupManager.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setStyle("Fusion");

    // 初始化数据库（单例模式）
    DatabaseManager& db = DatabaseManager::instance();

    if (!db.initialize()) {
        QMessageBox::critical(nullptr, "数据库错误",
                              QString("无法初始化数据库！\n"
                                      "路径: %1\n"
                                      "请确保目录存在且有写入权限。")
                                  .arg("D:/NetSharingServer/SharingDataBase.db"));
        return -1;
    }

    qDebug() << "[MAIN] Database initialized successfully";

    // 程序启动时将所有用户状态设为离线
    QList<UserInfo> allUsers = db.getAllUsers();
    foreach (const UserInfo &user, allUsers) {
        if (user.loginStatus == 1) {
            db.setUserOffline(user.account);
            qDebug() << "[MAIN] Reset user" << user.account << "to offline on startup";
        }
    }

    // 检查用户数据目录
    QDir userDataDir("D:/NetSharingServer/UserData");
    if (!userDataDir.exists()) {
        if (!userDataDir.mkpath(".")) {
            QMessageBox::warning(nullptr, "警告", "无法创建用户数据目录");
        }
    }

    // 初始化备份管理器
    FileBackupManager& backup = FileBackupManager::instance();
    if (!backup.initialize("D:/NetSharingServer/Backup")) {
        QMessageBox::warning(nullptr, "警告", "备份管理器初始化失败，文件将不会备份");
    } else {
        // 启动时同步所有现有用户的文件
        qDebug() << "[MAIN] Starting initial backup sync...";

        DatabaseManager& db = DatabaseManager::instance();
        QList<UserInfo> allUsers = db.getAllUsers();

        int syncedCount = 0;
        foreach (const UserInfo &user, allUsers) {
            if (backup.syncUserFolder(user.account)) {
                syncedCount++;
                qDebug() << "[MAIN] Synced backup for user:" << user.account;
            }
        }

        qDebug() << "[MAIN] Initial backup sync completed for" << syncedCount << "users";
    }

    // 启动HTTP服务器
    quint16 serverPort = 8080;  // HTTP默认端口
    SimpleServerConsole *serverConsole = new SimpleServerConsole(serverPort);
    bool autoStartServer = true;  // 是否自动启动服务器
    bool showConsole = true;      // 是否显示控制台

    if (autoStartServer) {
        serverConsole->startServer(serverPort);
    }

    if (showConsole) {
        serverConsole->show();
    }

    // 创建并显示主窗口
    UserListWidget mainWindow;
    mainWindow.show();

    int result = app.exec();

    // 程序退出前关闭数据库
    db.close();

    return result;
}
