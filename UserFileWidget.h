#ifndef USERFILEWIDGET_H
#define USERFILEWIDGET_H

#include <QWidget>
#include <QListWidget>
#include <QPushButton>
#include <QLabel>
#include <QMenu>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTimer>

class UserFileWidget : public QWidget
{
    Q_OBJECT

public:
    explicit UserFileWidget(const QString &account, QWidget *parent = nullptr);
    ~UserFileWidget();

    void setUserInfo(const QString &username, const QString &account, int status);
    void refreshFileList();

signals:
    void returnToUserList();

private slots:
    void onOpenFolder();
    void onReturn();
    void onFileItemDoubleClicked(QListWidgetItem *item);
    void onFileItemRightClicked(const QPoint &pos);
    void onOpenFile();
    void onDeleteFile();
    void onRenameFile();
    void onFileItemClicked(QListWidgetItem *item);


    void autoRefresh();  // 自动刷新
    void onUserFilesChanged(const QString &account);  // 响应文件变化信号

private:
    void setupUI();
    void addFileItem(const QString &fileName, const QString &fileType, qint64 fileSize, const QDateTime &modifiedTime);
    void updateItemColors();

    QString m_account;
    QString m_username;
    QString m_userAccount;
    int m_loginStatus;

    QLabel *titleLabel;
    QLabel *statusLabel;
    QListWidget *fileListWidget;
    QPushButton *refreshButton;
    QPushButton *openFolderButton;
    QPushButton *returnButton;

    QMenu *contextMenu;
    QAction *openAction;
    QAction *deleteAction;
    QAction *renameAction;

    int selectedRow;

    QTimer *refreshTimer;
};

#endif // USERFILEWIDGET_H
