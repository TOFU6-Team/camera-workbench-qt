#pragma once
#include <QtGlobal>

// Initial UI values only. Keep saved preferences and the separate 48M controls intact.
namespace clientDefaults {
#ifdef Q_OS_WIN
// TVMS 1.1.0.0 video_system.ini: EnableConfig2, VideoConfig3 and DeviceAI.
inline constexpr bool showNvr = false;
inline constexpr int alarmSeconds = 10;
inline constexpr int photoGap = 0;
inline constexpr int handSpeed = 20;
#else
inline constexpr bool showNvr = true;
inline constexpr int alarmSeconds = 15;
inline constexpr int photoGap = 2;
inline constexpr int handSpeed = 13;
#endif
} // namespace clientDefaults
