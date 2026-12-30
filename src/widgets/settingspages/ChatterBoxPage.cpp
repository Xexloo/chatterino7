#include "widgets/settingspages/ChatterBoxPage.hpp"

#include <QCoreApplication>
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

}  // namespace

bool startBridge()
{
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
        {"youtube", "YouTube @handle"},
        {"tiktok", "TikTok username"},
        {"rumble", "Rumble API URL"},
    };
    QList<std::pair<QString, QLineEdit *>> edits;
    for (const auto &[key, label] : fields)
    {
        auto *edit = new QLineEdit(saved.value(key).toString());
        if (key == "rumble")
        {
            edit->setEchoMode(QLineEdit::Password);
        }
        form->addRow(label, edit);
        edits.append({key, edit});
    }

    auto *button = new QPushButton("Save and connect");
    auto *status = new QLabel("Then type /multi in a Twitch chat. "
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
                            ? "Bridge started. Type /multi in a Twitch chat."
                            : "The bridge could not start.");
    });
}

}  // namespace chatterino
