#include "widgets/settingspages/ChatterBoxPage.hpp"

#include "Application.hpp"
#include "common/Channel.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "messages/Image.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"

#include <QCheckBox>
#include <QColorDialog>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QPixmap>
#include <QRegularExpression>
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

struct Platform {
    const char *tag;
    const char *name;
    const char *color;
};
const Platform PLATFORMS[] = {
    {"YT", "YouTube", "#ff4e45"},   {"TT", "TikTok", "#25f4ee"},
    {"RUMBLE", "Rumble", "#85c742"}, {"FB", "Facebook", "#4599ff"},
    {"IG", "Instagram", "#e1306c"},
};

void post(Channel &channel, const QString &line, const QJsonObject &config)
{
    static const QRegularExpression format(R"(^\[(\w+)\] ([^:]*): (.*)$)");
    const auto match = format.match(line);
    if (!match.hasMatch())
    {
        channel.addSystemMessage(line);
        return;
    }
    const auto tag = match.captured(1);
    QColor color("#aaaaaa");
    for (const auto &p : PLATFORMS)
    {
        if (tag == p.tag)
        {
            color = QColor(config.value("color" + tag).toString(p.color));
        }
    }

    MessageBuilder builder;
    builder.emplace<TimestampElement>();
    QPixmap icon(config.value("icon" + tag).toString());
    if (!icon.isNull())
    {
        builder.emplace<ImageElement>(
            Image::fromResourcePixmap(icon.scaled(
                18, 18, Qt::KeepAspectRatio, Qt::SmoothTransformation)),
            MessageElementFlag::AlwaysShow);
    }
    else
    {
        builder.emplace<TextElement>("[" + tag + "]", MessageElementFlag::Text,
                                     MessageColor(color),
                                     FontStyle::ChatMediumBold);
    }
    builder.emplace<TextElement>(match.captured(2) + ":",
                                 MessageElementFlag::Text, MessageColor(color),
                                 FontStyle::ChatMediumBold);
    builder.emplace<TextElement>(match.captured(3), MessageElementFlag::Text);
    builder->messageText = line;
    builder->searchText = line;
    channel.addMessage(builder.release(), MessageContext::Original);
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
            const auto config =
                QJsonDocument::fromJson(file.readAll()).object();
            if (!config.value("multichat").toBool(true))
            {
                return;
            }
            auto name = config.value("channel").toString().trimmed();
            if (name.isEmpty())  // default to your own channel
            {
                name = getApp()->getAccounts()->twitch.getCurrent()
                           ->getUserName();
            }
            auto channel = getApp()->getTwitch()->getChannelOrEmpty(name);
            for (const auto &line : lines)
            {
                post(*channel, line, config);
            }
        });
    });
    timer->start(1000);
}

}  // namespace

const TwitchStyle &twitchStyle(bool reload)
{
    static TwitchStyle style;
    static bool loaded = false;
    if (loaded && !reload)
    {
        return style;
    }
    loaded = true;
    style = {};
    QFile file(configPath());
    if (!file.open(QIODevice::ReadOnly))
    {
        return style;
    }
    const auto config = QJsonDocument::fromJson(file.readAll()).object();
    style.color = QColor::fromString(config.value("colorTwitch").toString());
    const QPixmap icon(config.value("iconTwitch").toString());
    if (!icon.isNull())
    {
        style.icon = Image::fromResourcePixmap(icon.scaled(
            18, 18, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    return style;
}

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

    auto *enabled = new QCheckBox("Show other platforms in Twitch chat");
    enabled->setChecked(saved.value("multichat").toBool(true));
    form->addRow("Multichat", enabled);

    const QList<std::pair<QString, QString>> fields{
        {"channel", "Twitch channel (empty = yours)"},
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

    // Color and icon pickers. The button's text holds the chosen value.
    QList<std::pair<QString, QPushButton *>> styles;
    for (const auto &p : PLATFORMS)
    {
        const QString tag = p.tag;
        auto *color = new QPushButton(
            saved.value("color" + tag).toString(p.color));
        auto *icon = new QPushButton(saved.value("icon" + tag).toString());
        auto *clear = new QPushButton("No icon");
        icon->setToolTip("Icon image. Empty shows a text label.");
        color->setStyleSheet("color: " + color->text());
        QObject::connect(color, &QPushButton::clicked, this, [this, color] {
            const auto picked =
                QColorDialog::getColor(QColor(color->text()), this);
            if (picked.isValid())
            {
                color->setText(picked.name());
                color->setStyleSheet("color: " + picked.name());
            }
        });
        QObject::connect(icon, &QPushButton::clicked, this, [this, icon] {
            const auto file = QFileDialog::getOpenFileName(
                this, "Choose an icon", {}, "Images (*.png *.jpg *.jpeg)");
            if (!file.isEmpty())
            {
                icon->setText(file);
            }
        });
        QObject::connect(clear, &QPushButton::clicked, this, [icon] {
            icon->setText("");
        });
        auto *row = new QHBoxLayout;
        row->addWidget(color);
        row->addWidget(icon, 1);
        row->addWidget(clear);
        form->addRow(QString(p.name) + " color / icon", row);
        styles.append({"color" + tag, color});
        styles.append({"icon" + tag, icon});
    }

    // Twitch keeps its normal look until a color or logo is chosen.
    auto *twitchColor =
        new QPushButton(saved.value("colorTwitch").toString("Default"));
    auto *twitchIcon = new QPushButton(saved.value("iconTwitch").toString());
    auto *restore = new QPushButton("Restore original");
    twitchIcon->setToolTip("Logo shown before Twitch names.");
    QObject::connect(twitchColor, &QPushButton::clicked, this,
                     [this, twitchColor] {
                         const auto picked = QColorDialog::getColor(
                             Qt::white, this);
                         if (picked.isValid())
                         {
                             twitchColor->setText(picked.name());
                         }
                     });
    QObject::connect(twitchIcon, &QPushButton::clicked, this,
                     [this, twitchIcon] {
                         const auto file = QFileDialog::getOpenFileName(
                             this, "Choose a logo", {},
                             "Images (*.png *.jpg *.jpeg)");
                         if (!file.isEmpty())
                         {
                             twitchIcon->setText(file);
                         }
                     });
    QObject::connect(restore, &QPushButton::clicked, this,
                     [twitchColor, twitchIcon] {
                         twitchColor->setText("Default");
                         twitchIcon->setText("");
                     });
    auto *twitchRow = new QHBoxLayout;
    twitchRow->addWidget(twitchColor);
    twitchRow->addWidget(twitchIcon, 1);
    twitchRow->addWidget(restore);
    form->addRow("Twitch color / logo", twitchRow);
    styles.append({"colorTwitch", twitchColor});
    styles.append({"iconTwitch", twitchIcon});

    auto *button = new QPushButton("Save and connect");
    auto *status = new QLabel("No /multi needed. "
                              "Add Kick with Ctrl+T.");
    status->setWordWrap(true);
    form->addRow(button);
    auto *titles = new QPushButton("Stream title (Twitch, Kick, YouTube)");
    QObject::connect(titles, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl("http://localhost:8787/titles"));
    });
    form->addRow(titles);
    form->addRow(status);

    QObject::connect(button, &QPushButton::clicked, this, [=] {
        QJsonObject config;
        for (const auto &[key, edit] : edits)
        {
            config[key] = edit->text().trimmed();
        }
        for (const auto &[key, widget] : styles)
        {
            config[key] = widget->text();
        }
        config["multichat"] = enabled->isChecked();
        QFile out(configPath());
        if (!out.open(QIODevice::WriteOnly))
        {
            status->setText("Could not save your settings.");
            return;
        }
        out.write(QJsonDocument(config).toJson());
        out.close();
        twitchStyle(true);
        status->setText(startBridge()
                            ? "Bridge started."
                            : "The bridge could not start.");
    });
}

}  // namespace chatterino
