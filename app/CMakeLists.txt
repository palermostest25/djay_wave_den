# djay Wave, in C++ with Qt 6: Rekordbox Wave's deck screen and browser, fed by djay Pro's OSC and library.
# See app/README.md.
cmake_minimum_required(VERSION 3.21)
project(DjayWave VERSION 1.7.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(VCPKG_TARGET_TRIPLET MATCHES "windows-wave")
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")  # the static CRT, as the static Qt is built with
endif()
if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
  add_compile_definitions(_USE_MATH_DEFINES NOMINMAX)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Network Concurrent Test)

# The core: djay's OSC and library, Wave's own audio analysis, and the waveform pictures. No widgets.
add_library(wavecore STATIC
  src/core/anlz.cpp
  src/core/analyse.cpp
  src/core/audio.cpp
  src/core/djaylib.cpp
  src/core/djaymeta.cpp
  src/core/djaywave.cpp
  src/core/rekordbox.cpp
  src/core/osc.cpp
  src/core/tsaf.cpp
  src/core/waveform.cpp
  src/core/timeline.cpp
  src/core/settings.cpp
  src/core/keys.cpp
  src/core/wifi.cpp
)
target_include_directories(wavecore PUBLIC src)
target_link_libraries(wavecore PUBLIC Qt6::Core Qt6::Gui)

# SQLite (SQLCipher's amalgamation, as Rekordbox Wave builds it, used without a key): djay's library is plain SQLite.
enable_language(C)
add_library(sqlcipher STATIC third_party/sqlcipher/sqlite3.c third_party/sqlcipher/crypto_cng.c)
target_include_directories(sqlcipher PUBLIC third_party/sqlcipher)
target_compile_definitions(sqlcipher PUBLIC SQLITE_HAS_CODEC SQLITE_TEMP_STORE=2 SQLITE_THREADSAFE=1
  SQLITE_OMIT_LOAD_EXTENSION SQLITE_OMIT_DEPRECATED SQLITE_DEFAULT_MEMSTATUS=0)
if(MSVC)
  target_compile_options(sqlcipher PRIVATE /W0)
else()
  target_compile_options(sqlcipher PRIVATE -w)
endif()
if(WIN32)
  target_compile_definitions(sqlcipher PRIVATE SQLCIPHER_CRYPTO_CUSTOM)
  target_link_libraries(sqlcipher PRIVATE bcrypt)
elseif(APPLE)
  target_compile_definitions(sqlcipher PRIVATE SQLCIPHER_CRYPTO_CC)
  target_link_libraries(sqlcipher PRIVATE "-framework Security" "-framework CoreFoundation")
else()
  find_package(OpenSSL REQUIRED)
  target_compile_definitions(sqlcipher PRIVATE SQLCIPHER_CRYPTO_OPENSSL)
  target_link_libraries(sqlcipher PRIVATE OpenSSL::Crypto)
  find_package(Threads REQUIRED)
  target_link_libraries(sqlcipher PRIVATE Threads::Threads ${CMAKE_DL_LIBS} m)
endif()
target_link_libraries(wavecore PUBLIC sqlcipher)
if(WIN32)
  target_link_libraries(wavecore PUBLIC mfplat mfreadwrite mfuuid ole32 propsys)
elseif(APPLE)
  target_link_libraries(wavecore PUBLIC "-framework AudioToolbox" "-framework CoreFoundation")
endif()

# Wave itself: djay host, OSC receiver, session and the windows.
file(GLOB WAVE_APP_SOURCES CONFIGURE_DEPENDS src/host/*.cpp src/app/*.cpp src/ui/*.cpp)
list(FILTER WAVE_APP_SOURCES EXCLUDE REGEX "/main\\.cpp$")
add_library(waveapp STATIC ${WAVE_APP_SOURCES})
target_link_libraries(waveapp PUBLIC wavecore Qt6::Widgets Qt6::Network Qt6::Concurrent)
target_compile_definitions(waveapp PUBLIC WAVE_VERSION="${PROJECT_VERSION}")
option(WAVE_PACKAGED "A release build: it updates and installs itself" OFF)
if(WAVE_PACKAGED)
  target_compile_definitions(waveapp PUBLIC WAVE_PACKAGED)
endif()
if(WIN32)
  target_link_libraries(waveapp PUBLIC user32 advapi32 shell32 ole32 oleaut32 uuid winmm dwmapi powrprof dxva2 wlanapi wbemuuid)
elseif(APPLE)
  target_link_libraries(waveapp PUBLIC "-framework ApplicationServices" "-framework CoreMIDI" "-framework CoreFoundation"
                                       "-framework IOKit")
endif()

set(WAVE_RESOURCES resources/resources.qrc)

# The djay bridge: a DLL Wave loads into djay Pro on Windows. It travels inside Wave's exe (one file, nothing to install).
if(WIN32)
  add_library(djay_bridge SHARED ../native/djay_bridge/bridge.cpp)
  target_link_libraries(djay_bridge PRIVATE user32)
  set_target_properties(djay_bridge PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bridge-dll")
  target_compile_options(djay_bridge PRIVATE /EHa)
endif()

qt_add_executable(DjayWave WIN32 MACOSX_BUNDLE src/main.cpp ${WAVE_RESOURCES})
target_link_libraries(DjayWave PRIVATE waveapp)
set_target_properties(DjayWave PROPERTIES OUTPUT_NAME "djay Wave")
if(WIN32)
  add_dependencies(DjayWave djay_bridge)
  # rcc reads the DLL when Wave links, so it is copied to where the resource file names it
  add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/bridge/djay_bridge.dll" COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:djay_bridge> "${CMAKE_BINARY_DIR}/bridge/djay_bridge.dll" DEPENDS djay_bridge)
  file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/bridge")
  qt_add_resources(DjayWave bridge_resources PREFIX "/bridge" BASE "${CMAKE_BINARY_DIR}/bridge" FILES "${CMAKE_BINARY_DIR}/bridge/djay_bridge.dll")
endif()
if(WIN32)
  configure_file(resources/wave.rc.in "${CMAKE_CURRENT_BINARY_DIR}/wave.rc" @ONLY)
  target_sources(DjayWave PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/wave.rc")
  target_link_options(DjayWave PRIVATE /MANIFEST:NO)  # ours is in wave.rc
elseif(APPLE)
  set_source_files_properties(resources/icon.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_sources(DjayWave PRIVATE resources/icon.icns)
  set_target_properties(DjayWave PROPERTIES
    MACOSX_BUNDLE_GUI_IDENTIFIER io.github.palermostest25.djay-wave
    MACOSX_BUNDLE_BUNDLE_NAME "djay Wave"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_ICON_FILE icon.icns
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/Info.plist.in")
endif()

enable_testing()
add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests PRIVATE wavecore Qt6::Test)
target_compile_definitions(core_tests PRIVATE WAVE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
add_test(NAME core_tests COMMAND core_tests)

add_executable(app_tests tests/app_tests.cpp)
target_link_libraries(app_tests PRIVATE waveapp Qt6::Test)
target_compile_definitions(app_tests PRIVATE WAVE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
add_test(NAME app_tests COMMAND app_tests)
# Off screen where Qt has that platform; a static Windows Qt has only the desktop one, which CI's runner has.
if(NOT WIN32)
  set_tests_properties(app_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
set_tests_properties(core_tests app_tests PROPERTIES TIMEOUT 300)
