add_library(lume-dock-runtime STATIC
  platform/windows/dock/dock_sources.cpp
  platform/windows/dock/dock_notifications.cpp
  platform/windows/dock/dock_desktop_layer.cpp
  platform/windows/dock/dock_window.cpp
  platform/windows/dock/launchpad_window.cpp)
target_include_directories(lume-dock-runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-dock-runtime PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dock-runtime PUBLIC lume-core lume-widget-ui lume-widget-material lume-organizer-view
  PRIVATE user32 gdi32 shell32 ole32 oleaut32 uuid dwmapi version comctl32 shcore imm32 advapi32 iphlpapi wlanapi runtimeobject)
lume_enable_native_warnings(lume-dock-runtime)
add_library(lume-dock-session STATIC
  apps/shell/dock_session.cpp
  apps/shell/dock_session_events.cpp
  apps/shell/dock_session_actions.cpp
  apps/shell/dock_session_apps.cpp
  apps/shell/dock_session_menus.cpp)
target_include_directories(lume-dock-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-dock-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dock-session PUBLIC lume-dock-runtime lume-platform-windows PRIVATE gdiplus shell32 ole32 uuid iphlpapi imm32 windowscodecs)
lume_enable_native_warnings(lume-dock-session)

# Smooth's Rust surface and the Windows services behind the Dock's status island.
add_library(lume-control-center STATIC
  platform/windows/notifications/wpn_db_reader.cpp
  platform/windows/notifications/os_banner_suppressor.cpp
  platform/windows/notifications/notification_router.cpp
  platform/windows/notifications/smooth_toast_window.cpp
  platform/windows/control_center/quick_panel.cpp
  platform/windows/control_center/quick_panel_tray.cpp
  platform/windows/control_center/quick_panel_actions.cpp
  platform/windows/control_center/quick_panel_view.cpp
  platform/windows/control_center/clock_page.cpp
  platform/windows/control_center/panel_devices.cpp
  platform/windows/control_center/panel_brightness.cpp
  platform/windows/control_center/panel_access.cpp
  platform/windows/control_center/panel_actions.cpp
  platform/windows/control_center/panel_hotspot.cpp
  platform/windows/control_center/panel_project.cpp
  platform/windows/control_center/panel_toggles.cpp
  platform/windows/control_center/panel_vpn.cpp
  platform/windows/control_center/panel_outputs.cpp
  platform/windows/control_center/panel_power.cpp
  platform/windows/control_center/panel_accent.cpp
  platform/windows/control_center/panel_feed.cpp
  platform/windows/control_center/panel_start.cpp
  platform/windows/control_center/panel_start_search.cpp
  platform/windows/control_center/start_page.cpp
  platform/windows/control_center/panel_antigravity.cpp
  platform/windows/control_center/panel_usage_process.cpp
  platform/windows/control_center/panel_usage.cpp
  platform/windows/control_center/panel_wireless.cpp
  platform/windows/control_center/panel_picker.cpp
  platform/windows/control_center/panel_shortcut.cpp
  platform/windows/control_center/panel_session_menu.cpp
  platform/windows/control_center/tray_catalog.cpp
  platform/windows/control_center/tray_explorer.cpp
  platform/windows/control_center/system_controls.cpp)
target_include_directories(lume-control-center PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-control-center PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-control-center PRIVATE lume-core lume-platform-windows lume-dock-runtime
  user32 ole32 oleaut32 dwmapi uuid windowscodecs runtimeobject advapi32 propsys wlanapi powrprof wbemuuid rasapi32 imm32 windowsapp CoreMessaging gdi32 comctl32 shell32)
lume_enable_native_warnings(lume-control-center)
include(cmake/QuickPanelRust.cmake)
lume_add_quick_panel_rust(lume-control-center lume-widget-ui)
target_link_libraries(lume-dock-session PRIVATE lume-control-center)
