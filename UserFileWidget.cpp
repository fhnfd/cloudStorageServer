#include "UserFileWidget.h"
#include "DatabaseManager.h"
#include <QDesktopServices>
#include <QUrl>
#include <QDir>
#include <QFile>
#include <QInputDialog>
#include <QMessageBox>
#include <QHeaderView>
#include <QDateTime>
#include "FileBackupManager.h"

UserFileWidget::UserFileWidget(const QString &account, QWidget *parent)
    : QWidget(parent)
    , m_account(account)
    , selectedRow(-1)
    , refreshTimer(nullptr)
{
    setupUI();
    refreshFileList();

    // ============ 设置定时刷新 ============
    refreshTimer = new QTimer(this);
    connect(refreshTimer, &QTimer::timeout, this, &UserFileWidget::autoRefresh);
    refreshTimer->start(10000);  // 每10秒自动刷新一次

    // ============ 监听数据库文件变化信号 ============
    DatabaseManager& db = DatabaseManager::instance();
    connect(&db, &DatabaseManager::userFilesChanged,
            this, &UserFileWidget::onUserFilesChanged);
}

void UserFileWidget::setupUI()
{
    // 设置窗口属性
    this->setWindowTitle("用户文件管理");
    this->resize(1000, 700);

    // 设置背景颜色
    this->setAutoFillBackground(true);
    QPalette palette = this->palette();
    palette.setColor(QPalette::Window, Qt::white);
    this->setPalette(palette);

    // 主布局
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(15);
    mainLayout->setContentsMargins(30, 30, 30, 30);

    // 顶部信息区域
    QWidget *infoWidget = new QWidget(this);
    QVBoxLayout *infoLayout = new QVBoxLayout(infoWidget);
    infoLayout->setSpacing(10);

    titleLabel = new QLabel(this);
    QFont titleFont = titleLabel->font();
    titleFont.setPointSize(14);
    titleFont.setBold(true);
    titleLabel->setFont(titleFont);
    titleLabel->setAlignment(Qt::AlignCenter);
    titleLabel->setStyleSheet("color: black;");

    statusLabel = new QLabel(this);
    statusLabel->setAlignment(Qt::AlignCenter);
    statusLabel->setStyleSheet("color: black;");

    infoLayout->addWidget(titleLabel);
    infoLayout->addWidget(statusLabel);
    mainLayout->addWidget(infoWidget);

    // 文件列表区域 - 使用QListWidget（和UserListWidget一样）
    fileListWidget = new QListWidget(this);

    // 设置列表样式 - 和UserListWidget一样的样式
    QString listStyle =
        "QListWidget {"
        "    border: 2px solid #CCCCCC;"
        "    border-radius: 8px;"
        "    background-color: white;"
        "    padding: 5px;"
        "    outline: none;"
        "}"
        "QListWidget::item {"
        "    background-color: transparent;"
        "    border: none;"
        "    padding: 0px;"
        "    margin: 2px;"
        "}"
        "QListWidget::item:selected {"
        "    background-color: transparent;"
        "}"
        "QListWidget::item:focus {"
        "    outline: none;"
        "}";
    // 移除QToolTip样式

    fileListWidget->setStyleSheet(listStyle);
    fileListWidget->setSpacing(2);

    mainLayout->addWidget(fileListWidget, 1);

    // 底部按钮区域
    QHBoxLayout *buttonLayout = new QHBoxLayout();

    refreshButton = new QPushButton("刷新", this);
    openFolderButton = new QPushButton("打开文件夹", this);
    returnButton = new QPushButton("返回用户列表", this);

    // 设置按钮样式
    QString buttonStyle =
        "QPushButton {"
        "    background-color: #F0F0F0;"
        "    border: 1px solid #CCCCCC;"
        "    border-radius: 3px;"
        "    padding: 10px 25px;"
        "    color: black;"
        "    font-weight: bold;"
        "    font-family: 'Microsoft YaHei';"
        "    font-size: 11px;"
        "}"
        "QPushButton:hover {"
        "    background-color: #E0E0E0;"
        "}"
        "QPushButton:pressed {"
        "    background-color: #D0D0D0;"
        "}";

    refreshButton->setStyleSheet(buttonStyle);
    openFolderButton->setStyleSheet(buttonStyle);
    returnButton->setStyleSheet(buttonStyle);

    buttonLayout->addWidget(refreshButton);
    buttonLayout->addStretch();
    buttonLayout->addWidget(openFolderButton);
    buttonLayout->addWidget(returnButton);

    mainLayout->addLayout(buttonLayout);

    // 右键菜单
    contextMenu = new QMenu(this);
    openAction = contextMenu->addAction("打开");
    deleteAction = contextMenu->addAction("删除");
    renameAction = contextMenu->addAction("重命名");

    // 连接信号槽
    connect(refreshButton, &QPushButton::clicked, this, &UserFileWidget::refreshFileList);
    connect(openFolderButton, &QPushButton::clicked, this, &UserFileWidget::onOpenFolder);
    connect(returnButton, &QPushButton::clicked, this, &UserFileWidget::onReturn);
    connect(fileListWidget, &QListWidget::itemDoubleClicked, this, &UserFileWidget::onFileItemDoubleClicked);
    connect(fileListWidget, &QListWidget::itemClicked, this, &UserFileWidget::onFileItemClicked);
    connect(fileListWidget, &QListWidget::customContextMenuRequested, this, &UserFileWidget::onFileItemRightClicked);

    connect(openAction, &QAction::triggered, this, &UserFileWidget::onOpenFile);
    connect(deleteAction, &QAction::triggered, this, &UserFileWidget::onDeleteFile);
    connect(renameAction, &QAction::triggered, this, &UserFileWidget::onRenameFile);

    // 启用右键菜单
    fileListWidget->setContextMenuPolicy(Qt::CustomContextMenu);
}

void UserFileWidget::setUserInfo(const QString &username, const QString &account, int status)
{
    m_username = username;
    m_userAccount = account;
    m_loginStatus = status;

    titleLabel->setText(QString("用户: %1 (%2)").arg(username).arg(account));

    QString statusText = (status == 1) ? "在线" : "离线";
    QString statusColor = (status == 1) ? "green" : "red";
    statusLabel->setText(QString("<span style='color: %1; font-weight: bold;'>%2</span>")
                             .arg(statusColor).arg(statusText));
}

void UserFileWidget::addFileItem(const QString &fileName, const QString &fileType, qint64 fileSize, const QDateTime &modifiedTime)
{
    // 创建自定义widget
    QWidget *itemWidget = new QWidget();

    // 设置基础背景色
    if (fileListWidget->count() % 2 == 0) {
        itemWidget->setStyleSheet(
            "QWidget {"
            "    background-color: #F0F8FF;"      // 淡蓝色背景（偶数行）
            "    border: 1px solid #B0E0E6;"      // 淡蓝色边框
            "    border-radius: 6px;"
            "    padding: 0px;"                   // 网格布局自己控制内边距
            "}"
            "QLabel {"
            "    background: transparent;"
            "    border: none;"
            "    color: black;"
            "}"
            );
    } else {
        itemWidget->setStyleSheet(
            "QWidget {"
            "    background-color: #E6F2FF;"      // 稍深的淡蓝色（奇数行）
            "    border: 1px solid #A0D0E0;"
            "    border-radius: 6px;"
            "    padding: 0px;"
            "}"
            "QLabel {"
            "    background: transparent;"
            "    border: none;"
            "    color: black;"
            "}"
            );
    }

    // 使用网格布局
    QGridLayout *layout = new QGridLayout(itemWidget);
    layout->setContentsMargins(12, 8, 12, 8);     // 内边距：左、上、右、下
    layout->setHorizontalSpacing(15);             // 水平间距
    layout->setVerticalSpacing(0);                // 垂直间距为0，单行显示

    // 文件名标签（第一列，左对齐）
    QLabel *nameLabel = new QLabel(fileName);
    QFont nameFont("Microsoft YaHei", 9, QFont::Bold);
    nameLabel->setFont(nameFont);
    nameLabel->setStyleSheet("color: black;");
    nameLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    // 设置文本省略模式（移除tooltip设置）
    nameLabel->setTextFormat(Qt::PlainText);
    QFontMetrics nameMetrics(nameFont);
    QString elidedName = nameMetrics.elidedText(fileName, Qt::ElideRight, 350);
    nameLabel->setText(elidedName);
    // 注释掉或移除这行：nameLabel->setToolTip(fileName);  // 不再显示tooltip

    // 格式化类型文本
    QString typeText;
    if (fileType == "image") {
        typeText = "图片";
    } else if (fileType == "video") {
        typeText = "视频";
    } else {
        typeText = "文件";
    }

    // 格式化大小文本
    QString sizeText;
    if (fileSize < 1024) {
        sizeText = QString("%1 B").arg(fileSize);
    } else if (fileSize < 1024 * 1024) {
        sizeText = QString("%1 KB").arg(fileSize / 1024.0, 0, 'f', 1);
    } else {
        sizeText = QString("%1 MB").arg(fileSize / (1024.0 * 1024.0), 0, 'f', 1);
    }

    // 修改时间标签（第二列，右对齐）
    QLabel *dateLabel = new QLabel(modifiedTime.toString("yyyy/MM/dd hh:mm"));
    QFont dateFont("Microsoft YaHei", 9);
    dateLabel->setFont(dateFont);
    dateLabel->setStyleSheet("color: #333333;");
    dateLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    dateLabel->setFixedWidth(140);  // 固定宽度

    // 文件类型标签（第三列，右对齐）
    QLabel *typeLabel = new QLabel(typeText);
    QFont typeFont("Microsoft YaHei", 9);
    typeLabel->setFont(typeFont);
    typeLabel->setStyleSheet("color: #333333;");
    typeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    typeLabel->setFixedWidth(60);   // 固定宽度

    // 文件大小标签（第四列，右对齐）
    QLabel *sizeLabel = new QLabel(sizeText);
    QFont sizeFont("Microsoft YaHei", 9);
    sizeLabel->setFont(sizeFont);
    sizeLabel->setStyleSheet("color: #333333;");
    sizeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    sizeLabel->setFixedWidth(80);   // 固定宽度

    // 添加到网格布局
    layout->addWidget(nameLabel, 0, 0, 1, 1);   // 第0行，第0列，文件名
    layout->addWidget(dateLabel, 0, 1, 1, 1);   // 第0行，第1列，修改时间
    layout->addWidget(typeLabel, 0, 2, 1, 1);   // 第0行，第2列，文件类型
    layout->addWidget(sizeLabel, 0, 3, 1, 1);   // 第0行，第3列，文件大小

    // 设置列的比例（0表示不拉伸，1表示拉伸）
    layout->setColumnStretch(0, 1);   // 第0列（文件名）可拉伸
    layout->setColumnStretch(1, 0);   // 第1列（修改时间）不拉伸
    layout->setColumnStretch(2, 0);   // 第2列（文件类型）不拉伸
    layout->setColumnStretch(3, 0);   // 第3列（文件大小）不拉伸

    // 创建QListWidgetItem
    QListWidgetItem *item = new QListWidgetItem();

    // 设置合适的高度
    itemWidget->setFixedHeight(36);
    item->setSizeHint(QSize(itemWidget->width(), 36));

    // 存储文件名和其他信息
    item->setData(Qt::UserRole, fileName);
    item->setData(Qt::UserRole + 1, fileType);
    item->setData(Qt::UserRole + 2, fileSize);
    item->setData(Qt::UserRole + 3, modifiedTime);

    fileListWidget->addItem(item);
    fileListWidget->setItemWidget(item, itemWidget);
}

void UserFileWidget::refreshFileList()
{
    fileListWidget->clear();
    selectedRow = -1;

    // 使用单例数据库管理器
    DatabaseManager& db = DatabaseManager::instance();
    QList<FileInfo> files = db.getUserFiles(m_account);

    // 显示文件数量（新增最后更新时间）
    statusLabel->setText(QString("文件数量: %1 个 (最后更新: %2)")
                             .arg(files.size())
                             .arg(QDateTime::currentDateTime().toString("hh:mm:ss")));

    foreach (const FileInfo &fileInfo, files) {
        QFileInfo fileDetails(fileInfo.filePath);
        qint64 fileSize = fileDetails.size();
        QDateTime modifiedTime = fileDetails.lastModified();

        addFileItem(fileInfo.fileName, fileInfo.fileType, fileSize, modifiedTime);
    }
}

void UserFileWidget::updateItemColors()
{
    // 更新所有项目的颜色
    for (int i = 0; i < fileListWidget->count(); i++) {
        QListWidgetItem *item = fileListWidget->item(i);
        QWidget *widget = fileListWidget->itemWidget(item);

        if (!widget) continue;

        if (i == selectedRow) {
            // 选中行：淡黄色
            widget->setStyleSheet(
                "QWidget {"
                "    background-color: #FFF9C4;"      // 淡黄色背景
                "    border: 2px solid #FFD54F;"      // 金色边框
                "    border-radius: 6px;"
                "    padding: 0px;"                   // 网格布局自己控制内边距
                "}"
                "QLabel {"
                "    background: transparent;"
                "    border: none;"
                "    color: black;"
                "}"
                );
        } else {
            // 未选中行：根据奇偶行设置淡蓝色
            if (i % 2 == 0) {
                widget->setStyleSheet(
                    "QWidget {"
                    "    background-color: #F0F8FF;"      // 淡蓝色背景
                    "    border: 1px solid #B0E0E6;"      // 淡蓝色边框
                    "    border-radius: 6px;"
                    "    padding: 0px;"
                    "}"
                    "QLabel {"
                    "    background: transparent;"
                    "    border: none;"
                    "    color: black;"
                    "}"
                    );
            } else {
                widget->setStyleSheet(
                    "QWidget {"
                    "    background-color: #E6F2FF;"      // 稍深的淡蓝色
                    "    border: 1px solid #A0D0E0;"
                    "    border-radius: 6px;"
                    "    padding: 0px;"
                    "}"
                    "QLabel {"
                    "    background: transparent;"
                    "    border: none;"
                    "    color: black;"
                    "}"
                    );
            }
        }
    }
}

void UserFileWidget::onOpenFolder()
{
    QString folderPath = DatabaseManager::instance().getUserFolderPath(m_account);
    QDir dir(folderPath);

    if (!dir.exists()) {
        DatabaseManager::instance().createUserFolder(m_account);
    }

    QDesktopServices::openUrl(QUrl::fromLocalFile(folderPath));
}

void UserFileWidget::onReturn()
{
    emit returnToUserList();
}

void UserFileWidget::onFileItemDoubleClicked(QListWidgetItem *item)
{
    if (!item) return;

    QString fileName = item->data(Qt::UserRole).toString();
    QString filePath = QString("%1/%2").arg(DatabaseManager::instance().getUserFolderPath(m_account)).arg(fileName);

    if (QFile::exists(filePath)) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(filePath));
    }
}

void UserFileWidget::onFileItemClicked(QListWidgetItem *item)
{
    if (!item) return;

    int clickedIndex = fileListWidget->row(item);

    // 如果点击的是已经选中的行，则取消选中
    if (selectedRow == clickedIndex) {
        selectedRow = -1;
    } else {
        selectedRow = clickedIndex;
    }

    // 更新所有项目的颜色
    updateItemColors();
}

void UserFileWidget::onFileItemRightClicked(const QPoint &pos)
{
    QListWidgetItem *item = fileListWidget->itemAt(pos);
    if (item) {
        selectedRow = fileListWidget->row(item);
        updateItemColors();  // 确保右键点击的行也显示为选中状态
        QPoint globalPos = fileListWidget->mapToGlobal(pos);
        contextMenu->exec(globalPos);
    }
}

void UserFileWidget::onOpenFile()
{
    if (selectedRow >= 0) {
        QListWidgetItem *item = fileListWidget->item(selectedRow);
        QString fileName = item->data(Qt::UserRole).toString();
        QString filePath = QString("%1/%2").arg(DatabaseManager::instance().getUserFolderPath(m_account)).arg(fileName);

        if (QFile::exists(filePath)) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(filePath));
        }
    }
}

void UserFileWidget::onDeleteFile()
{
    if (selectedRow < 0) return;

    QListWidgetItem *item = fileListWidget->item(selectedRow);
    QString fileName = item->data(Qt::UserRole).toString();
    QString filePath = QString("%1/%2").arg(DatabaseManager::instance().getUserFolderPath(m_account)).arg(fileName);

    int ret = QMessageBox::question(this, "确认删除",
                                    QString("确定要删除文件 '%1' 吗？").arg(fileName),
                                    QMessageBox::Yes | QMessageBox::No);

    if (ret == QMessageBox::Yes) {
        if (QFile::remove(filePath)) {
            delete fileListWidget->takeItem(selectedRow);
            selectedRow = -1;
            updateItemColors();  // 更新颜色
            QMessageBox::information(this, "成功", "文件删除成功");

            // 删除备份
            FileBackupManager::instance().deleteBackupFile(m_account, fileName);

            // ============ 通知数据库文件已删除 ============
            DatabaseManager::instance().emitUserFilesChanged(m_account);
        } else {
            QMessageBox::warning(this, "错误", "文件删除失败");
        }
    }
}

void UserFileWidget::onRenameFile()
{
    if (selectedRow < 0) return;

    QListWidgetItem *item = fileListWidget->item(selectedRow);
    QString oldFileName = item->data(Qt::UserRole).toString();
    QString oldFilePath = QString("%1/%2").arg(DatabaseManager::instance().getUserFolderPath(m_account)).arg(oldFileName);

    bool ok;
    QString newFileName = QInputDialog::getText(this, "重命名文件",
                                                "请输入新的文件名:",
                                                QLineEdit::Normal,
                                                oldFileName, &ok);

    if (ok && !newFileName.isEmpty() && newFileName != oldFileName) {
        QString newFilePath = QString("%1/%2").arg(DatabaseManager::instance().getUserFolderPath(m_account)).arg(newFileName);

        if (QFile::rename(oldFilePath, newFilePath)) {
            // 更新存储的数据
            QString fileType = item->data(Qt::UserRole + 1).toString();
            qint64 fileSize = item->data(Qt::UserRole + 2).toLongLong();
            QDateTime modifiedTime = item->data(Qt::UserRole + 3).toDateTime();

            QFileInfo newFileInfo(newFilePath);
            modifiedTime = newFileInfo.lastModified();

            // 更新存储的数据
            item->setData(Qt::UserRole, newFileName);
            item->setData(Qt::UserRole + 3, modifiedTime);

            // 更新widget显示
            QWidget *widget = fileListWidget->itemWidget(item);
            if (widget) {
                // 查找所有标签
                QList<QLabel*> labels = widget->findChildren<QLabel*>();
                if (labels.size() >= 4) {
                    // 更新文件名（第一个标签）
                    QFont nameFont("Microsoft YaHei", 9, QFont::Bold);
                    QFontMetrics nameMetrics(nameFont);
                    QString elidedName = nameMetrics.elidedText(newFileName, Qt::ElideRight, 350);
                    labels[0]->setText(elidedName);
                    labels[0]->setToolTip(newFileName);

                    // 更新修改时间（第二个标签）
                    labels[1]->setText(modifiedTime.toString("yyyy/MM/dd hh:mm"));

                    // 文件类型（第三个标签）不变
                    // 文件大小（第四个标签）不变
                }
            }

            QMessageBox::information(this, "成功", "文件重命名成功");

            // 重命名备份
            FileBackupManager::instance().renameBackupFile(m_account, oldFileName, newFileName);

            // ============ 通知数据库文件已重命名 ============
            DatabaseManager::instance().emitUserFilesChanged(m_account);
        } else {
            QMessageBox::warning(this, "错误", "文件重命名失败");
        }
    }
}


UserFileWidget::~UserFileWidget()
{
    // 清理定时器
    if (refreshTimer && refreshTimer->isActive()) {
        refreshTimer->stop();
    }
}


void UserFileWidget::onUserFilesChanged(const QString &account)
{
    // 只有当信号是针对当前用户时才刷新
    if (account == m_account && isVisible()) {
        qDebug() << "[UserFileWidget] Files changed for user" << account << ", refreshing immediately";

        // 延迟一小段时间刷新，确保文件操作已完成
        QTimer::singleShot(100, this, [this]() {
            refreshFileList();
        });
    }
}


void UserFileWidget::autoRefresh()
{
    // 只在窗口可见时刷新
    if (isVisible()) {
        qDebug() << "[UserFileWidget] Auto-refreshing file list for user:" << m_account;
        refreshFileList();
    }
}
