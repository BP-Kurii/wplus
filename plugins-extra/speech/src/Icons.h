#pragma once

#include <QIcon>

namespace speech {

// Drawn at run time in the window's text color, so they fit light and dark themes.
QIcon microphoneIcon(); // voice commands
QIcon dictationIcon();  // a microphone with lines of text

} // namespace speech
