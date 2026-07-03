#include "UserListWidget.h"
#include "UserFileWidget.h"
#include <QApplication>
#include <QStyle>
#include <QPalette>
#include <QFont>
#include <QMessageBox>
#include <QDir>

UserListWidget::UserListWidget(QWidget *parent)
    : QWidget(parent)
    , userFileWidget(nullptr)
    , isSearching(false)
    , userContextMenu(nullptr)
    , openFolderAction(nullptr)
    , deleteUserAction(nullptr)
    , selectedUserAccount("")
{
    setupUI();
    refreshTimer = new QTimer(this);
    connect(refreshTimer, &QTimer::timeout, this, &UserListWidget::autoRefresh);
    refreshTimer->start(30000);

    DatabaseManager& db = DatabaseManager::instance();
    connect(&db, &DatabaseManager::userListChanged, this, &UserListWidget::onDatabaseChanged);
    connect(&db, &DatabaseManager::userStatusChanged, this, &UserListWidget::onDatabaseChanged);
}



void UserListWidget::onDatabaseChanged()
{
    // 如果不是在搜索状态，立即刷新用户列表
    if (!isSearching) {
        qDebug() << "[UserListWidget] Database changed, refreshing user list immediately";
        refreshUserList();
    }
}

void UserListWidget::setupUI()
{
    // 设置窗口属性
    this->setWindowTitle("NetSharing Server - 用户管理");
    this->resize(800, 600);

    // 设置背景颜色
    QPalette palette;
    palette.setColor(QPalette::Window, Qt::white);
    palette.setColor(QPalette::WindowText, Qt::black);
    this->setPalette(palette);
    this->setAutoFillBackground(true);

    // 主布局
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(20);
    mainLayout->setContentsMargins(30, 30, 30, 30);

    // 标题
    QLabel *titleLabel = new QLabel("用户列表", this);
    titleLabel->setAlignment(Qt::AlignCenter);
    QFont titleFont = titleLabel->font();
    titleFont.setPointSize(16);
    titleFont.setBold(true);
    titleLabel->setFont(titleFont);
    mainLayout->addWidget(titleLabel);

    // 用户列表区域
    userListWidget = new QListWidget(this);

    // 设置列表样式 - 这里就是 QString listStyle
    QString listStyle =
        // QListWidget 本身的样式
        "QListWidget {"
        "    border: 2px solid #CCCCCC;"          // 灰色边框
        "    border-radius: 8px;"                 // 圆角
        "    background-color: white;"            // 白色背景
        "    padding: 5px;"                       // 内边距
        "    outline: none;"                      // 移除焦点边框
        "}"

        // 列表项的样式（这些设置会被我们的自定义widget覆盖）
        "QListWidget::item {"
        "    background-color: transparent;"      // 透明背景
        "    border: none;"                       // 无边框
        "    padding: 0px;"                       // 无内边距
        "    margin: 3px;"                        // 词条之间的外边距
        "}"

        // 选中状态（这些设置会被我们的自定义widget覆盖）
        "QListWidget::item:selected {"
        "    background-color: transparent;"      // 透明背景
        "}"

        // 焦点状态
        "QListWidget::item:focus {"
        "    outline: none;"                      // 移除焦点边框
        "}";

    userListWidget->setStyleSheet(listStyle);
    userListWidget->setSpacing(3); // 设置词条间隔

    mainLayout->addWidget(userListWidget, 1);

    // 搜索区域
    QHBoxLayout *searchLayout = new QHBoxLayout();

    searchEdit = new QLineEdit(this);
    searchEdit->setPlaceholderText("请输入用户账号进行查询...");
    searchEdit->setMinimumHeight(35);

    searchButton = new QPushButton("查询", this);
    refreshButton = new QPushButton("刷新", this);

    // 设置按钮样式
    QString buttonStyle =
        "QPushButton {"
        "    background-color: #F0F0F0;"          // 淡灰色背景
        "    border: 1px solid #CCCCCC;"          // 灰色边框
        "    border-radius: 3px;"                 // 小圆角
        "    padding: 8px 20px;"                  // 内边距
        "    color: black;"                       // 黑色文字
        "    font-weight: bold;"                  // 粗体
        "    font-family: 'Microsoft YaHei';"     // 字体
        "    font-size: 11px;"                    // 字体大小
        "}"
        "QPushButton:hover {"
        "    background-color: #E0E0E0;"          // 悬停时深一点的灰色
        "}"
        "QPushButton:pressed {"
        "    background-color: #D0D0D0;"          // 按下时更深的灰色
        "}";

    searchButton->setStyleSheet(buttonStyle);
    refreshButton->setStyleSheet(buttonStyle);
    searchButton->setMinimumHeight(35);
    refreshButton->setMinimumHeight(35);

    searchLayout->addWidget(searchEdit, 3);
    searchLayout->addWidget(searchButton, 1);
    searchLayout->addWidget(refreshButton, 1);

    mainLayout->addLayout(searchLayout);

    // 连接信号槽
    connect(searchButton, &QPushButton::clicked, this, &UserListWidget::searchUser);
    connect(refreshButton, &QPushButton::clicked, this, [this]() {
        // 清空搜索框
        searchEdit->clear();

        // 确保计时器运行
        if (refreshTimer && !refreshTimer->isActive()) {
            refreshTimer->start(5000);
        }

        // 刷新用户列表
        refreshUserList();
    });
    connect(userListWidget, &QListWidget::itemClicked, this, &UserListWidget::onUserItemClicked);
    connect(userListWidget, &QListWidget::itemDoubleClicked, this, &UserListWidget::onUserItemDoubleClicked);

    // 新增：右键菜单连接
    connect(userListWidget, &QListWidget::customContextMenuRequested,
            this, &UserListWidget::onUserItemRightClicked);

    // 初始加载用户列表
    refreshUserList();

    // 初始化右键菜单
    userContextMenu = new QMenu(this);
    openFolderAction = userContextMenu->addAction("进入用户文件目录");
    deleteUserAction = userContextMenu->addAction("删除用户账户");

    connect(openFolderAction, &QAction::triggered, this, &UserListWidget::onOpenUserFolder);
    connect(deleteUserAction, &QAction::triggered, this, &UserListWidget::onDeleteUser);

    // 启用右键菜单
    userListWidget->setContextMenuPolicy(Qt::CustomContextMenu);
}

void UserListWidget::createUserItem(const UserInfo &user)
{
    // 创建一行文本：用户名 + 多个空格 + 账号 + 多个空格 + 状态
    QString displayText;

    // 计算合适的空格数量，确保对齐
    int nameWidth = 12;  // 用户名区域宽度
    int accountWidth = 30; // 账号区域宽度

    QString paddedName = user.username;
    if (paddedName.length() < nameWidth) {
        paddedName = paddedName.leftJustified(nameWidth, ' ');
    }

    QString paddedAccount = user.account;
    if (paddedAccount.length() < accountWidth) {
        paddedAccount = paddedAccount.leftJustified(accountWidth, ' ');
    }

    // 构建显示文本
    displayText = paddedName + "    " + paddedAccount + "    ";

    QListWidgetItem *item = new QListWidgetItem(displayText);

    // 设置用户数据
    item->setData(Qt::UserRole, user.account);

    // 设置字体为等宽字体，确保对齐效果
    QFont font("Microsoft YaHei", 10);  // 使用微软雅黑或等宽字体
    font.setStyleHint(QFont::Monospace);  // 提示使用等宽字体
    item->setFont(font);

    // 设置tooltip
    item->setToolTip(QString("用户名: %1\n账号: %2").arg(user.username).arg(user.account));

    userListWidget->addItem(item);
}

void UserListWidget::refreshUserList()
{


    // 清空当前选中的用户
    selectedUserAccount.clear();

    userListWidget->clear();

    if (!isSearching) {
        searchEdit->clear();
    }

    // 使用单例数据库管理器
    DatabaseManager& db = DatabaseManager::instance();
    QList<UserInfo> users = db.getAllUsers();

    if (users.isEmpty()) {
        QListWidgetItem *item = new QListWidgetItem("暂无用户");
        item->setTextAlignment(Qt::AlignCenter);
        item->setForeground(QBrush(Qt::black));
        userListWidget->addItem(item);
        return;
    }

    // 计算最大宽度
    QFont font("Microsoft YaHei", 10);
    QFontMetrics fm(font);
    int maxNameWidth = 0;
    int maxAccountWidth = 0;

    foreach (const UserInfo &user, users) {
        maxNameWidth = qMax(maxNameWidth, fm.horizontalAdvance(user.username));
        maxAccountWidth = qMax(maxAccountWidth, fm.horizontalAdvance(user.account));
    }

    maxNameWidth += 30;
    maxAccountWidth += 50;

    // 创建用户项
    foreach (const UserInfo &user, users) {
        QListWidgetItem *item = new QListWidgetItem();
        QWidget *itemWidget = new QWidget();

        QHBoxLayout *layout = new QHBoxLayout(itemWidget);
        layout->setContentsMargins(12, 6, 12, 6);
        layout->setSpacing(15);

        // 用户名
        QLabel *nameLabel = new QLabel(user.username);
        QFont nameFont = font;
        nameFont.setBold(true);
        nameLabel->setFont(nameFont);
        nameLabel->setStyleSheet("color: black;");
        nameLabel->setFixedWidth(maxNameWidth);

        // 账号
        QLabel *accountLabel = new QLabel(user.account);
        accountLabel->setFont(font);
        accountLabel->setStyleSheet("color: #333333;");
        accountLabel->setFixedWidth(maxAccountWidth);

        // 状态
        QLabel *statusLabel = new QLabel();
        statusLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        statusLabel->setFont(font);
        statusLabel->setFixedWidth(80);

        if (user.loginStatus == 1) {
            statusLabel->setText("在线");
            statusLabel->setStyleSheet("color: #4CAF50; font-weight: bold;");
        } else {
            statusLabel->setText("离线");
            statusLabel->setStyleSheet("color: #F44336;");
        }

        layout->addWidget(nameLabel);
        layout->addWidget(accountLabel);
        layout->addStretch();
        layout->addWidget(statusLabel);

        itemWidget->setStyleSheet(
            "QWidget {"
            "    background-color: #F0F8FF;"
            "    border: 1px solid #B0E0E6;"
            "    border-radius: 6px;"
            "}"
            "QLabel {"
            "    background: transparent;"
            "    border: none;"
            "}"
            );

        itemWidget->setMinimumHeight(32);
        item->setSizeHint(QSize(itemWidget->width(), 36));

        userListWidget->addItem(item);
        userListWidget->setItemWidget(item, itemWidget);
        item->setData(Qt::UserRole, user.account);
    }
}

QList<UserInfo> UserListWidget::searchUsersByKeyword(const QString &keyword)
{
    QList<UserInfo> result;

    if (keyword.isEmpty()) {
        return DatabaseManager::instance().getAllUsers();
    }

    QList<UserInfo> allUsers = DatabaseManager::instance().getAllUsers();

    foreach (const UserInfo &user, allUsers) {
        // 检查用户名或账号是否包含关键词（不区分大小写）
        if (user.username.contains(keyword, Qt::CaseInsensitive) ||
            user.account.contains(keyword, Qt::CaseInsensitive)) {
            result.append(user);
        }
    }

    return result;
}

void UserListWidget::searchUser()
{
    QString searchText = searchEdit->text().trimmed();

    isSearching = !searchText.isEmpty();


    if (refreshTimer && refreshTimer->isActive()) {
        refreshTimer->stop();
    }

    if (searchText.isEmpty()) {
        isSearching = false;  // 清空搜索时重置状态
        if (refreshTimer && !refreshTimer->isActive()) {
            refreshTimer->start(5000);
        }
        refreshUserList();
        return;
    }

    userListWidget->clear();

    // 使用单例数据库管理器
    DatabaseManager& db = DatabaseManager::instance();
    QList<UserInfo> allUsers = db.getAllUsers();
    QList<UserInfo> matchedUsers;

    foreach (const UserInfo &user, allUsers) {
        if (user.username.contains(searchText, Qt::CaseInsensitive) ||
            user.account.contains(searchText, Qt::CaseInsensitive)) {
            matchedUsers.append(user);
        }
    }

    if (!matchedUsers.isEmpty()) {
        // 显示匹配的用户
        QFont font("Microsoft YaHei", 10);
        QFontMetrics fm(font);

        // 计算最大宽度
        int maxNameWidth = 0;
        int maxAccountWidth = 0;

        foreach (const UserInfo &user, matchedUsers) {
            maxNameWidth = qMax(maxNameWidth, fm.horizontalAdvance(user.username));
            maxAccountWidth = qMax(maxAccountWidth, fm.horizontalAdvance(user.account));
        }

        maxNameWidth += 30;
        maxAccountWidth += 50;

        foreach (const UserInfo &user, matchedUsers) {
            QListWidgetItem *item = new QListWidgetItem();
            QWidget *itemWidget = new QWidget();

            QHBoxLayout *layout = new QHBoxLayout(itemWidget);
            layout->setContentsMargins(12, 6, 12, 6);
            layout->setSpacing(15);

            // 用户名
            QLabel *nameLabel = new QLabel(user.username);
            QFont nameFont = font;
            nameFont.setBold(true);
            nameLabel->setFont(nameFont);
            nameLabel->setStyleSheet("color: black;");
            nameLabel->setFixedWidth(maxNameWidth);

            // 账号
            QLabel *accountLabel = new QLabel(user.account);
            accountLabel->setFont(font);
            accountLabel->setStyleSheet("color: #333333;");
            accountLabel->setFixedWidth(maxAccountWidth);

            // 状态
            QLabel *statusLabel = new QLabel();
            statusLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            statusLabel->setFont(font);
            statusLabel->setFixedWidth(80);

            if (user.loginStatus == 1) {
                statusLabel->setText("在线");
                statusLabel->setStyleSheet("color: #4CAF50; font-weight: bold;");
            } else {
                statusLabel->setText("离线");
                statusLabel->setStyleSheet("color: #F44336;");
            }

            layout->addWidget(nameLabel);
            layout->addWidget(accountLabel);
            layout->addStretch();
            layout->addWidget(statusLabel);

            itemWidget->setStyleSheet(
                "QWidget {"
                "    background-color: #F0F8FF;"
                "    border: 1px solid #B0E0E6;"
                "    border-radius: 6px;"
                "}"
                "QLabel {"
                "    background: transparent;"
                "    border: none;"
                "}"
                );

            itemWidget->setMinimumHeight(32);
            item->setSizeHint(QSize(itemWidget->width(), 36));

            userListWidget->addItem(item);
            userListWidget->setItemWidget(item, itemWidget);
            item->setData(Qt::UserRole, user.account);
        }
    } else {
        QListWidgetItem *item = new QListWidgetItem("未找到匹配的用户");
        item->setTextAlignment(Qt::AlignCenter);

        QFont font("Microsoft YaHei", 10);
        item->setFont(font);
        item->setForeground(QBrush(Qt::red));

        userListWidget->addItem(item);
    }

    // 搜索完成后不自动重启计时器，等待用户操作
}

void UserListWidget::onUserItemClicked(QListWidgetItem *item)
{
    if (!item) return;

    // 记录选中的用户账号
    selectedUserAccount = item->data(Qt::UserRole).toString();

    // 重置所有item的样式（恢复淡蓝色）
    for (int i = 0; i < userListWidget->count(); i++) {
        QListWidgetItem *listItem = userListWidget->item(i);
        if (QWidget *widget = userListWidget->itemWidget(listItem)) {
            widget->setStyleSheet(
                "QWidget {"
                "    background-color: #F0F8FF;"      // 淡蓝色背景
                "    border: 1px solid #B0E0E6;"      // 淡蓝色边框
                "    border-radius: 6px;"
                "    padding: 0px;"
                "    margin: 0px;"
                "}"
                "QLabel {"
                "    background: transparent;"
                "    border: none;"
                "    padding: 0px;"
                "    margin: 0px;"
                "}"
                );
        }
    }

    // 设置当前选中item的样式（淡黄色）
    if (QWidget *widget = userListWidget->itemWidget(item)) {
        widget->setStyleSheet(
            "QWidget {"
            "    background-color: #FFF9C4;"      // 淡黄色背景
            "    border: 2px solid #FFD54F;"      // 金色边框
            "    border-radius: 6px;"
            "    padding: 0px;"
            "    margin: 0px;"
            "}"
            "QLabel {"
            "    background: transparent;"
            "    border: none;"
            "    padding: 0px;"
            "    margin: 0px;"
            "}"
            );
    }

    QString account = item->data(Qt::UserRole).toString();
    if (!account.isEmpty()) {
        DatabaseManager::instance().createUserFolder(account);
    }
}

void UserListWidget::onUserItemDoubleClicked(QListWidgetItem *item)
{
    QString account = item->data(Qt::UserRole).toString();
    if (!account.isEmpty()) {
        if (userFileWidget) {
            userFileWidget->deleteLater();
            userFileWidget = nullptr;
        }

        userFileWidget = new UserFileWidget(account, nullptr);  // 设置为顶层窗口
        connect(userFileWidget, &UserFileWidget::returnToUserList,
                this, &UserListWidget::onReturnToUserList);

        // 获取用户信息
        UserInfo user = DatabaseManager::instance().getUserByAccount(account);
        userFileWidget->setUserInfo(user.username, account, user.loginStatus);

        this->hide();
        userFileWidget->show();
    }
}

void UserListWidget::onReturnToUserList()
{
    if (userFileWidget) {
        userFileWidget->hide();
        userFileWidget->deleteLater();
        userFileWidget = nullptr;
    }
    this->show();
    refreshUserList();
}

void UserListWidget::autoRefresh()
{
    // 只有在不是搜索状态时才刷新
    if (!isSearching) {
        refreshUserList();
    }
}


// 新增：右键点击事件处理
void UserListWidget::onUserItemRightClicked(const QPoint &pos)
{
    QListWidgetItem *item = userListWidget->itemAt(pos);
    if (item) {
        // 触发点击事件，让项目变为淡黄色
        onUserItemClicked(item);

        // 记录选中的用户账号
        selectedUserAccount = item->data(Qt::UserRole).toString();

        // 显示右键菜单
        QPoint globalPos = userListWidget->mapToGlobal(pos);
        userContextMenu->exec(globalPos);
    }
}

// 新增：打开用户文件夹
void UserListWidget::onOpenUserFolder()
{
    if (!selectedUserAccount.isEmpty()) {
        // 创建用户文件夹（如果不存在）
        DatabaseManager::instance().createUserFolder(selectedUserAccount);

        // 打开用户文件目录（与双击功能相同）
        QListWidgetItem *item = nullptr;
        for (int i = 0; i < userListWidget->count(); i++) {
            QListWidgetItem *currentItem = userListWidget->item(i);
            if (currentItem->data(Qt::UserRole).toString() == selectedUserAccount) {
                item = currentItem;
                break;
            }
        }

        if (item) {
            onUserItemDoubleClicked(item);
        }
    }
}

// 新增：删除用户账户
void UserListWidget::onDeleteUser()
{
    if (selectedUserAccount.isEmpty()) {
        return;
    }

    // 确认对话框
    DatabaseManager& db = DatabaseManager::instance();
    UserInfo user = db.getUserByAccount(selectedUserAccount);

    int ret = QMessageBox::question(this, "确认删除",
                                    QString("确定要删除用户 '%1' (%2) 吗？\n"
                                            "此操作将删除用户账户及其所有文件！")
                                        .arg(user.username)
                                        .arg(selectedUserAccount),
                                    QMessageBox::Yes | QMessageBox::No);

    if (ret == QMessageBox::Yes) {
        // 首先删除用户文件夹
        QString userFolderPath = db.getUserFolderPath(selectedUserAccount);
        QDir userDir(userFolderPath);

        bool folderDeleted = true;
        if (userDir.exists()) {
            // 删除文件夹及其所有内容
            folderDeleted = userDir.removeRecursively();
        }

        if (folderDeleted) {
            // 从数据库删除用户
            QSqlQuery query = db.executeQuery(
                QString("DELETE FROM users WHERE account = '%1'")
                    .arg(selectedUserAccount)
                );

            if (query.numRowsAffected() > 0) {
                QMessageBox::information(this, "成功", "用户删除成功");

                // 立即刷新用户列表
                refreshUserList();

                // 清空选中的用户账号
                selectedUserAccount.clear();

                // 发射数据库变化信号（其他组件可以监听）
                emit db.userListChanged();
            } else {
                QMessageBox::warning(this, "错误", "从数据库删除用户失败");
            }
        } else {
            QMessageBox::warning(this, "错误", "删除用户文件夹失败");
        }
    }
}
