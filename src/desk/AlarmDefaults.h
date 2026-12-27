#pragma once
#include <QSettings>

namespace clientDefaults {
// Applying this on upgrade could change which alarm notifications are accepted
// or subscribe to uploads on an existing capture/recording profile.
inline void initializeAlarmSource(QSettings &settings, bool newDatabase) {
#ifdef Q_OS_WIN
    if (newDatabase && settings.allKeys().isEmpty())
        settings.setValue("desktop/imageAlarmStyle", 1);
#else
    Q_UNUSED(settings)
    Q_UNUSED(newDatabase)
#endif
}
} // namespace clientDefaults
