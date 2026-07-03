#ifndef USERLISTWIDGET_H
#define USERLISTWIDGET_H

#include <QWidget>
#include <QListWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QLineEdit>
#include <QLabel>
#include <QTimer>
#include <QListWidgetItem>
#include <QMenu>
#include "DatabaseManager.h"

class UserFileWidget;

class UserListWidget : public QWidget
{
    Q_OBJECT

public:
    explicit UserListWidget(QWidget *parent = nullptr);

private slots:
    void refreshUserList();
    void searchUser();
    void onUserItemClicked(QListWidgetItem *item);
    void onUserItemDoubleClicked(QListWidgetItem *item);
    void onReturnToUserList();
    void autoRefresh();
    void onDatabaseChanged();

    // 右键菜单槽函数
    void onUserItemRightClicked(const QPoint &pos);
    void onOpenUserFolder();
    void onDeleteUser();

private:
    void setupUI();
    void createUserItem(const UserInfo &user);
    bool isSearching;
    QList<UserInfo> searchUsersByKeyword(const QString &keyword);
    QListWidget *userListWidget;
    QLineEdit *searchEdit;
    QPushButton *searchButton;
    QPushButton *refreshButton;
    QTimer *refreshTimer;

    // 右键菜单
    QMenu *userContextMenu;
    QAction *openFolderAction;
    QAction *deleteUserAction;

    UserFileWidget *userFileWidget;

    // 当前选中的用户账号
    QString selectedUserAccount;
};

#endif // USERLISTWIDGET_H
