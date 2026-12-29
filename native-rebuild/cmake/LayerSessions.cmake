# Sessions and feature modules that wire core and platform together (apps/shell).
# Statements keep their original relative order; a library sits in the highest
# layer any of its sources belong to.

add_library(lume-desktop-icons-session STATIC apps/shell/desktop_icons_session.cpp)
target_include_directories(lume-desktop-icons-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-desktop-icons-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-desktop-icons-session PUBLIC lume-desktop-icons-windows lume-platform-windows)
lume_enable_native_warnings(lume-desktop-icons-session)

# Public lyrics search & LRC fetch for external media playing in Dynamic Island.
add_library(lume-external-lyrics STATIC
  platform/windows/music_online_provider.cpp
  apps/shell/external_lyrics.cpp
)
target_include_directories(lume-external-lyrics PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(lume-external-lyrics PUBLIC cxx_std_17)
target_compile_definitions(lume-external-lyrics PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-external-lyrics PUBLIC lume-music-http lume-core)
lume_enable_native_warnings(lume-external-lyrics)

add_library(lume-music-desktop-session STATIC apps/shell/music_desktop_session.cpp)
target_include_directories(lume-music-desktop-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-music-desktop-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-music-desktop-session PUBLIC lume-music-desktop-controls lume-platform-windows)
lume_enable_native_warnings(lume-music-desktop-session)

add_library(lume-performance-session STATIC apps/shell/performance_session.cpp)

add_library(lume-device-battery-session STATIC apps/shell/device_battery_session.cpp)
target_include_directories(lume-device-battery-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-device-battery-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-device-battery-session PUBLIC lume-device-battery-view lume-device-battery-runtime lume-widget-window lume-platform-windows)
lume_enable_native_warnings(lume-device-battery-session)

add_library(lume-pomodoro-session STATIC apps/shell/pomodoro_session.cpp)
target_include_directories(lume-pomodoro-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-pomodoro-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-pomodoro-session PUBLIC lume-pomodoro-view lume-platform-windows)
lume_enable_native_warnings(lume-pomodoro-session)

add_library(lume-moments-session STATIC apps/shell/moments_session.cpp)
target_include_directories(lume-moments-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-moments-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-moments-session PUBLIC lume-moments-player lume-platform-windows PRIVATE shell32 ole32)
lume_enable_native_warnings(lume-moments-session)

add_library(lume-countdown-session STATIC apps/shell/countdown_session.cpp)
target_include_directories(lume-countdown-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-countdown-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-countdown-session PUBLIC lume-countdown-view lume-platform-windows)
lume_enable_native_warnings(lume-countdown-session)

add_library(lume-weather-session STATIC apps/shell/weather_session.cpp platform/windows/weather/weather_tooltip.cpp)

add_library(lume-organizer-session STATIC
  apps/shell/organizer_session.cpp
  apps/shell/organizer_session_entry.cpp
  apps/shell/organizer_session_input.cpp
  platform/windows/organizer/desktop_organizer_source.cpp)
target_include_directories(lume-organizer-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-organizer-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-organizer-session PUBLIC lume-organizer-view lume-widget-window lume-platform-windows PRIVATE shell32 ole32 uuid dwmapi)
lume_enable_native_warnings(lume-organizer-session)
target_include_directories(lume-weather-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-weather-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-weather-session PUBLIC lume-weather-view lume-weather-runtime lume-widget-window lume-platform-windows PRIVATE comctl32 shell32 advapi32)
lume_enable_native_warnings(lume-weather-session)

add_library(lume-spectrum-session STATIC apps/shell/spectrum_session.cpp)
target_include_directories(lume-spectrum-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-spectrum-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-spectrum-session PUBLIC lume-spectrum-view lume-spectrum-runtime lume-widget-window lume-platform-windows PRIVATE gdiplus)
lume_enable_native_warnings(lume-spectrum-session)

add_library(lume-almanac-session STATIC apps/shell/almanac_session.cpp)
target_include_directories(lume-almanac-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-almanac-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-almanac-session PUBLIC lume-almanac-view lume-platform-windows)
lume_enable_native_warnings(lume-almanac-session)
target_include_directories(lume-performance-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-performance-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-performance-session PUBLIC lume-performance-view lume-platform-windows)
lume_enable_native_warnings(lume-performance-session)

add_library(lume-calendar-session STATIC apps/shell/calendar_session.cpp apps/shell/todo_session.cpp apps/shell/todo_board.cpp)
target_include_directories(lume-calendar-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-calendar-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-calendar-session PUBLIC lume-native-calendar lume-platform-windows PRIVATE lume-widget-ui)
lume_enable_native_warnings(lume-calendar-session)

add_library(lume-taskbar-session STATIC apps/shell/taskbar_session.cpp)
target_include_directories(lume-taskbar-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-taskbar-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-taskbar-session PUBLIC lume-taskbar-windows)
lume_enable_native_warnings(lume-taskbar-session)


include(cmake/ApplicationSettings.cmake)

include(cmake/Dock.cmake)

include(cmake/DynamicIsland.cmake)

add_library(lume-material-permission-session STATIC apps/shell/material_capture_permission_session.cpp)
target_include_directories(lume-material-permission-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-material-permission-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-material-permission-session PRIVATE lume-platform-windows runtimeobject user32)
lume_enable_native_warnings(lume-material-permission-session)

add_library(lume-today-todo-session STATIC apps/shell/today_todo_session.cpp platform/windows/today_todo/today_todo_view.cpp)
target_include_directories(lume-today-todo-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-today-todo-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-today-todo-session PUBLIC lume-native-calendar lume-widget-window lume-platform-windows)
lume_enable_native_warnings(lume-today-todo-session)

add_library(lume-desktop-application STATIC
  apps/shell/desktop_application.cpp
  apps/shell/desktop_application_services.cpp
  apps/shell/glass_settings_session.cpp apps/shell/diagnostic_operations.cpp apps/shell/island_adapter.cpp platform/windows/application_tray.cpp
  platform/windows/shell_activation.cpp)

add_library(lume-desktop-service-lifecycle STATIC apps/shell/desktop_service_lifecycle.cpp)
target_include_directories(lume-desktop-service-lifecycle PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(lume-desktop-service-lifecycle PUBLIC cxx_std_17)
lume_enable_native_warnings(lume-desktop-service-lifecycle)

add_library(lume-diagnostic-report STATIC
  apps/shell/diagnostic_report.cpp apps/shell/self_check.cpp apps/shell/resource_snapshot.cpp)
target_include_directories(lume-diagnostic-report PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-diagnostic-report PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-diagnostic-report PRIVATE lume-taskbar-windows lume-platform-windows
  psapi dxgi d3d11 bcrypt shcore wevtapi version shell32 ole32)
lume_enable_native_warnings(lume-diagnostic-report)

add_library(lume-diagnostic-job-session STATIC apps/shell/diagnostic_job_session.cpp)
target_include_directories(lume-diagnostic-job-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-diagnostic-job-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-diagnostic-job-session PRIVATE lume-diagnostic-report user32)
lume_enable_native_warnings(lume-diagnostic-job-session)

target_include_directories(lume-desktop-application PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-desktop-application PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-desktop-application PUBLIC lume-calendar-session lume-today-todo-session lume-performance-session lume-device-battery-session lume-pomodoro-session lume-countdown-session lume-moments-session lume-spectrum-session lume-almanac-session lume-weather-session lume-organizer-session lume-desktop-icons-session lume-taskbar-session lume-native-clock lume-page-window lume-native-reminder lume-application-settings-session lume-external-lyrics lume-dock-session lume-dynamic-island lume-music-desktop-session PRIVATE lume-material-permission-session lume-diagnostic-job-session lume-desktop-service-lifecycle shell32 ole32 bcrypt)
lume_enable_native_warnings(lume-desktop-application)
