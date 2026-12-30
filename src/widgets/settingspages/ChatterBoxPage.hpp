#pragma once
#include "widgets/settingspages/SettingsPage.hpp"

#include <QColor>

#include <memory>

namespace chatterino {

class Image;

/// Optional look for Twitch messages. Invalid color / null icon = unchanged.
struct TwitchStyle {
    QColor color;
    std::shared_ptr<Image> icon;
};
const TwitchStyle &twitchStyle(bool reload = false);

/// Starts (or restarts) the hidden chat bridge.
bool startBridge();

class ChatterBoxPage : public SettingsPage
{
public:
    ChatterBoxPage();
};

}  // namespace chatterino
