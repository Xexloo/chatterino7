#pragma once
#include "widgets/settingspages/SettingsPage.hpp"

namespace chatterino {

/// Starts (or restarts) the hidden chat bridge.
bool startBridge();

class ChatterBoxPage : public SettingsPage
{
public:
    ChatterBoxPage();
};

}  // namespace chatterino
