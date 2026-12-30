#include "widgets/settingspages/ChatterBoxPage.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QFormLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>

namespace chatterino {

ChatterBoxPage::ChatterBoxPage()
{
    auto *form = new QFormLayout(this);
    const QString dir = QCoreApplication::applicationDirPath() + "/bridge";

    QJsonObject saved;
    QFile in(dir + "/config.json");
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
        QFile out(dir + "/config.json");
        if (!out.open(QIODevice::WriteOnly))
        {
            status->setText("Could not write to " + dir);
            return;
        }
        out.write(QJsonDocument(config).toJson());
        out.close();

        // Owned by the app, so it keeps running when Settings closes.
        static QProcess *bridge = nullptr;
        if (bridge == nullptr)
        {
            bridge = new QProcess(qApp);
            bridge->setWorkingDirectory(dir);
            bridge->setStandardOutputFile(dir + "/bridge.log");
        }
        bridge->kill();
        bridge->waitForFinished(2000);
        bridge->start("node", {"bridge.js"});
        status->setText(bridge->waitForStarted(3000)
                            ? "Bridge started. Type /multi in a Twitch chat."
                            : "Could not start. Is Node.js installed?");
    });
}

}  // namespace chatterino
