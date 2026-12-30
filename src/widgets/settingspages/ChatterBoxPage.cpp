#include "widgets/settingspages/ChatterBoxPage.hpp"

#include "Application.hpp"
#include "common/Channel.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"

#include <QCoreApplication>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QStandardPaths>

namespace chatterino {

namespace {

QString bridgeDir()
{
    return QCoreApplication::applicationDirPath() + "/bridge";
}

// Kept outside the app folder so it survives new downloads.
QString configPath()
{
    const auto dir = QStandardPaths::writableLocation(
        QStandardPaths::GenericDataLocation) + "/ChatterBox";
    QDir().mkpath(dir);
    return dir + "/config.json";
}

// Replaces the plugin and /multi: reads the bridge and posts into the channel.
void startFeed()
{
    static QTimer *timer = nullptr;
    if (timer != nullptr)
    {
        return;
    }
    timer = new QTimer(qApp);
    auto *net = new QNetworkAccessManager(qApp);
    QObject::connect(timer, &QTimer::timeout, qApp, [net] {
        static qint64 after = -1;
        static bool busy = false;
        if (busy)
        {
            return;
        }
        busy = true;
        QString url = "http://127.0.0.1:8787/";
        if (after >= 0)
        {
            url += "?after=" + QString::number(after);
        }
        QNetworkRequest request{QUrl(url)};
        request.setTransferTimeout(3000);
        auto *reply = net->get(request);
        QObject::connect(reply, &QNetworkReply::finished, qApp, [reply] {
            busy = false;
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError)
            {
                return;
            }
            auto lines = QString::fromUtf8(reply->readAll()).split('\n');
            after = lines.takeFirst().toLongLong();

            QFile file(configPath());
            if (!file.open(QIODevice::ReadOnly))
            {
                return;
            }
            const auto name = QJsonDocument::fromJson(file.readAll())
                                  .object()
                                  .value("channel")
                                  .toString();
            if (name.isEmpty())
            {
                return;
            }
            auto channel = getApp()->getTwitch()->getChannelOrEmpty(name);
            for (const auto &line : lines)
            {
                channel->addSystemMessage(line);
            }
        });
    });
    timer->start(1000);
}

}  // namespace

bool startBridge()
{
    startFeed();
    static QProcess *bridge = nullptr;
    if (bridge == nullptr)
    {
        bridge = new QProcess(qApp);
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("CHATTERBOX_CONFIG", configPath());
        bridge->setProcessEnvironment(env);
        bridge->setWorkingDirectory(bridgeDir());
        bridge->setStandardOutputFile(configPath() + ".log");
        bridge->setStandardErrorFile(configPath() + ".err.log");
        // 42 means "settings saved on the web page, restart me"
        QObject::connect(bridge, &QProcess::finished, qApp, [](int code) {
            if (code == 42)
            {
                startBridge();
            }
        });
        QObject::connect(qApp, &QCoreApplication::aboutToQuit, qApp, [] {
            bridge->kill();
            bridge->waitForFinished(2000);
        });
    }
    if (bridge->state() != QProcess::NotRunning)
    {
        bridge->kill();
        bridge->waitForFinished(2000);
    }
    const QString bundled = bridgeDir() + "/node.exe";
    bridge->start(QFile::exists(bundled) ? bundled : QString("node"),
                  {"bridge.js"});
    return bridge->waitForStarted(3000);
}

ChatterBoxPage::ChatterBoxPage()
{
    auto *form = new QFormLayout(this);

    QJsonObject saved;
    QFile in(configPath());
    if (in.open(QIODevice::ReadOnly))
    {
        saved = QJsonDocument::fromJson(in.readAll()).object();
    }

    const QList<std::pair<QString, QString>> fields{
        {"channel", "Show chats in this Twitch channel"},
        {"youtube", "YouTube @handle"},
        {"tiktok", "TikTok username"},
        {"rumble", "Rumble API URL"},
        {"fbPage", "Facebook Page ID"},
        {"fbToken", "Facebook Page token"},
        {"igUser", "Instagram account ID"},
        {"igToken", "Instagram token"},
    };
    QList<std::pair<QString, QLineEdit *>> edits;
    for (const auto &[key, label] : fields)
    {
        auto *edit = new QLineEdit(saved.value(key).toString());
        if (key == "rumble" || key.endsWith("Token"))
        {
            edit->setEchoMode(QLineEdit::Password);
        }
        form->addRow(label, edit);
        edits.append({key, edit});
    }

    auto *button = new QPushButton("Save and connect");
    auto *status = new QLabel("No /multi needed. "
                              "Add Kick with Ctrl+T.");
    status->setWordWrap(true);
    form->addRow(button);
    form->addRow(status);

    QObject::connect(button, &QPushButton::clicked, this, [=] {
        QJsonObject config;
        for (const auto &[key, edit] : edits)
        {
            config[key] = edit->text().trimmed();
        }
        QFile out(configPath());
        if (!out.open(QIODevice::WriteOnly))
        {
            status->setText("Could not save your settings.");
            return;
        }
        out.write(QJsonDocument(config).toJson());
        out.close();
        status->setText(startBridge()
                            ? "Bridge started."
                            : "The bridge could not start.");
    });
}

}  // namespace chatterino
