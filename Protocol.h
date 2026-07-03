#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <QString>
#include <QByteArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QFileInfo>
#include <QDateTime>
#include <QDebug>


// 消息类型定义
enum MessageType {
    MT_UNKNOWN = 0,
    MT_LOGIN = 1,           // 登录
    MT_REGISTER = 2,        // 注册
    MT_LOGOUT = 3,          // 登出
    MT_GET_FILE_LIST = 4,   // 获取文件列表
    MT_UPLOAD_FILE = 5,     // 上传文件
    MT_DOWNLOAD_FILE = 6,   // 下载文件
    MT_DELETE_FILE = 7,     // 删除文件
    MT_RENAME_FILE = 8,     // 重命名文件
    MT_PREVIEW_FILE = 9,    // 预览文件（获取文件内容）
    MT_RESPONSE = 100       // 响应消息
};

// 响应状态码
enum ResponseCode {
    RC_SUCCESS = 200,       // 成功
    RC_ERROR = 400,         // 错误
    RC_UNAUTHORIZED = 401,  // 未授权
    RC_NOT_FOUND = 404,     // 未找到
    RC_SERVER_ERROR = 500   // 服务器错误
};

// 协议工具类
class Protocol {
public:
    // 创建消息
    static QByteArray createMessage(MessageType type, const QJsonObject &data) {
        QJsonObject message;
        message["type"] = (int)type;
        message["data"] = data;
        message["timestamp"] = QDateTime::currentDateTime().toMSecsSinceEpoch();

        QJsonDocument doc(message);
        QByteArray jsonData = doc.toJson(QJsonDocument::Compact);

        qDebug() << "[PROTOCOL DEBUG] Created message:";
        qDebug() << "[PROTOCOL DEBUG] Type:" << type;
        qDebug() << "[PROTOCOL DEBUG] Data:" << QJsonDocument(data).toJson(QJsonDocument::Compact);
        qDebug() << "[PROTOCOL DEBUG] Full JSON:" << QString(jsonData);

        return jsonData + "\n";  // 添加换行符作为消息分隔符
    }

    // 创建响应消息
    static QByteArray createResponse(ResponseCode code, const QString &message, const QJsonObject &data = QJsonObject()) {
        QJsonObject response;
        response["code"] = (int)code;
        response["message"] = message;
        if (!data.isEmpty()) {
            response["data"] = data;
        }

        return createMessage(MT_RESPONSE, response);
    }

    // 解析消息
    static bool parseMessage(const QByteArray &data, MessageType &type, QJsonObject &jsonData) {
        qDebug() << "[PROTOCOL DEBUG] ===== parseMessage START =====";
        qDebug() << "[PROTOCOL DEBUG] Input data size:" << data.size() << "bytes";
        qDebug() << "[PROTOCOL DEBUG] Input data (first 500 chars):" << QString(data).left(500);

        // 检查数据是否为空
        if (data.isEmpty()) {
            qDebug() << "[PROTOCOL ERROR] Empty data received";
            return false;
        }

        // 检查数据是否以 { 开头，以 } 结束（基本JSON检查）
        QString dataStr = QString(data).trimmed();
        if (!dataStr.startsWith('{') || !dataStr.endsWith('}')) {
            qDebug() << "[PROTOCOL ERROR] Data is not valid JSON (missing braces)";
            qDebug() << "[PROTOCOL ERROR] Data:" << dataStr;
            return false;
        }

        QJsonParseError error;
        QJsonDocument doc = QJsonDocument::fromJson(data, &error);

        if (error.error != QJsonParseError::NoError) {
            qDebug() << "[PROTOCOL ERROR] JSON parse error:" << error.errorString();
            qDebug() << "[PROTOCOL ERROR] Error at position:" << error.offset;

            // 提供错误上下文
            if (error.offset > 0 && error.offset < data.size()) {
                int start = qMax(0, (int)error.offset - 20);
                int length = qMin(40, data.size() - start);
                qDebug() << "[PROTOCOL ERROR] Context around error:"
                         << QString(data.mid(start, length));
            }

            return false;
        }

        if (!doc.isObject()) {
            qDebug() << "[PROTOCOL ERROR] Document is not a JSON object";
            return false;
        }

        QJsonObject obj = doc.object();

        // 检查必需字段
        if (!obj.contains("type")) {
            qDebug() << "[PROTOCOL ERROR] Missing 'type' field";
            qDebug() << "[PROTOCOL ERROR] Available fields:" << obj.keys();
            return false;
        }

        if (!obj.contains("data")) {
            qDebug() << "[PROTOCOL ERROR] Missing 'data' field";
            return false;
        }

        // 检查字段类型
        if (!obj["type"].isDouble()) {
            qDebug() << "[PROTOCOL ERROR] 'type' field is not a number";
            return false;
        }

        if (!obj["data"].isObject()) {
            qDebug() << "[PROTOCOL ERROR] 'data' field is not an object";
            return false;
        }

        // 获取字段值
        int typeValue = obj["type"].toInt();
        type = (MessageType)typeValue;
        jsonData = obj["data"].toObject();

        // 检查消息类型是否有效
        if (type < MT_UNKNOWN || (type > MT_PREVIEW_FILE && type != MT_RESPONSE)) {
            qDebug() << "[PROTOCOL WARNING] Unknown message type:" << typeValue;
        }

        qDebug() << "[PROTOCOL DEBUG] Parsed successfully:";
        qDebug() << "[PROTOCOL DEBUG] Message type:" << type << "(" << typeValue << ")";
        qDebug() << "[PROTOCOL DEBUG] Data:" << QJsonDocument(jsonData).toJson(QJsonDocument::Compact);

        if (obj.contains("timestamp")) {
            qint64 timestamp = obj["timestamp"].toVariant().toLongLong();
            QDateTime dt = QDateTime::fromMSecsSinceEpoch(timestamp);
            qDebug() << "[PROTOCOL DEBUG] Timestamp:" << timestamp << "(" << dt.toString(Qt::ISODate) << ")";
        }

        qDebug() << "[PROTOCOL DEBUG] ===== parseMessage END (Success) =====";
        return true;
    }

    // 获取文件信息JSON
    static QJsonObject fileInfoToJson(const QFileInfo &fileInfo) {
        QJsonObject obj;
        obj["name"] = fileInfo.fileName();
        obj["size"] = fileInfo.size();
        obj["lastModified"] = fileInfo.lastModified().toString(Qt::ISODate);
        obj["type"] = getFileType(fileInfo.suffix().toLower());

        return obj;
    }

    static QString getFileType(const QString &suffix) {
        static QStringList imageSuffixes = {"jpg", "jpeg", "png", "gif", "bmp", "webp"};
        static QStringList videoSuffixes = {"mp4", "avi", "mkv", "mov", "wmv", "flv", "webm"};

        if (imageSuffixes.contains(suffix)) {
            return "image";
        } else if (videoSuffixes.contains(suffix)) {
            return "video";
        } else {
            return "other";
        }
    }
};

#endif // PROTOCOL_H
