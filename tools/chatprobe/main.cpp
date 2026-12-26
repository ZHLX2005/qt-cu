// OpenAI 兼容 SSE 流式客户端测试：ChatProbe <endpoint> <apiKey> <prompt>
#include "OpenAIChatClient.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QTextStream>
#include <QTimer>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTextStream out(stdout);

    if (argc < 4) {
        out << "usage: ChatProbe <endpoint> <apikey> <prompt>\n";
        return 2;
    }

    OpenAIChatClient client;
    client.setEndpoint(QUrl(QString::fromLocal8Bit(argv[1])));
    client.setApiKey(QString::fromLocal8Bit(argv[2]));
    client.setModel(QStringLiteral("deepseek-chat"));

    QJsonArray messages;
    QJsonObject sys;
    sys.insert("role", "system");
    sys.insert("content", "你是一个中文语音助手，回答简洁口语化。");
    messages.append(sys);
    QJsonObject user;
    user.insert("role", "user");
    user.insert("content", QString::fromLocal8Bit(argv[3]));
    messages.append(user);

    QObject::connect(&client, &OpenAIChatClient::delta, [&](const QString &d) {
        out << "[delta] " << d << "\n";
        out.flush();
    });
    QObject::connect(&client, &OpenAIChatClient::finished, [&](const QString &full) {
        out << "[finished] " << full << "\n";
        out.flush();
        app.exit(full.isEmpty() ? 1 : 0);
    });
    QObject::connect(&client, &OpenAIChatClient::failed, [&](const QString &e) {
        out << "[failed] " << e << "\n";
        out.flush();
        app.exit(3);
    });

    QTimer::singleShot(0, [&]() { client.sendChat(messages); });
    QTimer::singleShot(30000, [&]() {
        out << "[timeout]\n";
        app.exit(9);
    });

    return app.exec();
}
