# Vendored core polling engine & device drivers from Wireless-Device-Battery-Monitor (BatteryHub).
# Compiled with relaxed warnings (/W3, no /WX) so third-party driver code stays isolated from
# Lume SE's strict /W4 /WX targets.

file(GLOB WB_DRIVER_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/drivers/*.cpp")
list(SORT WB_DRIVER_SOURCES)

add_library(lume-wireless-battery-drivers STATIC
  brands.cpp
  devices.cpp
  hid.cpp
  hid_listener.cpp
  ${WB_DRIVER_SOURCES}
)

target_include_directories(lume-wireless-battery-drivers PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(lume-wireless-battery-drivers PUBLIC cxx_std_17)
target_compile_definitions(lume-wireless-battery-drivers PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  _CRT_SECURE_NO_WARNINGS
  _WIN32_WINNT=0x0A00
  WINVER=0x0A00
)

if(MSVC)
  target_compile_options(lume-wireless-battery-drivers PRIVATE /W3 /permissive- /utf-8 /EHsc)
else()
  target_compile_options(lume-wireless-battery-drivers PRIVATE -Wall -Wno-missing-field-initializers)
endif()

target_link_libraries(lume-wireless-battery-drivers PUBLIC
  hid
  setupapi
  cfgmgr32
  bluetoothapis
  ws2_32
  runtimeobject
  ole32
  oleaut32
  advapi32
  user32
)
