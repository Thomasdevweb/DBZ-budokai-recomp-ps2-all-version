# FR : DBZ Launcher (DEC-093) : cœur sans interface, interface Qt Widgets, tests.
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# SHA-256 (SHA-NI): the system's own on Windows (DEC-192), OpenSSL elsewhere
if(WIN32)
  set(DBZL_CRYPTO bcrypt)
else()
  find_package(OpenSSL REQUIRED COMPONENTS Crypto)
  set(DBZL_CRYPTO OpenSSL::Crypto)
endif()

# ---- core: no Qt Widgets, testable without a window -------------------------
add_library(dbzlauncher_core STATIC
  core/DataLayout.cpp
  core/JsonFile.cpp
  core/Logger.cpp
  core/SettingsManager.cpp
  core/GameCatalog.cpp
  core/DiscImage.cpp
  core/PlatformDetector.cpp
  core/Sha256Stream.cpp
  core/FileHasher.cpp
  core/IsoManager.cpp
  core/GameManager.cpp
  core/Toolchain.cpp
  core/ProcessRunner.cpp
  core/DecompilePipeline.cpp
  core/GameRunner.cpp
  core/DetachedGame.cpp
  core/VersionInstall.cpp
  core/AssetManager.cpp
  core/ModManager.cpp
  core/TrophyManager.cpp
  core/UpdateManager.cpp
  ${CMAKE_SOURCE_DIR}/launcher/launcher_core.c
  resources/core.qrc
)
target_include_directories(dbzlauncher_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
target_compile_definitions(dbzlauncher_core PRIVATE DBZL_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# launcher_core.c: paths are cut on purpose by snprintf (same as the SDL launcher)
set_source_files_properties(${CMAKE_SOURCE_DIR}/launcher/launcher_core.c PROPERTIES COMPILE_OPTIONS
                            "$<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>")
target_link_libraries(dbzlauncher_core PUBLIC Qt6::Core PRIVATE ps2engine ps2packformats ps2mods ps2texpack ${DBZL_CRYPTO})
if(NOT PS2_VERSION)
  set(PS2_VERSION "dev")
endif()
target_compile_definitions(dbzlauncher_core PUBLIC QT_NO_KEYWORDS DBZL_VERSION="${PS2_VERSION}")

# ---- command line (headless decompile / build, diagnostics, tests) --------
add_executable(dbz-launcher-cli cli/main.cpp)
target_link_libraries(dbz-launcher-cli PRIVATE dbzlauncher_core ps2engine)
# next to ps2-recomp / ps2-vurecomp / ps2-game, as in the packages
set_target_properties(dbz-launcher-cli PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# ---- tests ------------------------------------------------------------------
add_executable(dbzlauncher-core-tests tests/test_core.cpp ${CMAKE_SOURCE_DIR}/tests/iso_builder.cpp)
target_link_libraries(dbzlauncher-core-tests PRIVATE dbzlauncher_core ps2engine Qt6::Test)
add_test(NAME launcher-qt-core COMMAND dbzlauncher-core-tests)
# mods of the launcher (ModManager): import, state, order, conflicts, restore
add_executable(dbzlauncher-mods-tests tests/test_mods.cpp)
target_link_libraries(dbzlauncher-mods-tests PRIVATE dbzlauncher_core ps2packformats Qt6::Test)
add_test(NAME launcher-qt-mods COMMAND dbzlauncher-mods-tests)

# ---- graphical launcher -----------------------------------------------------
# pages and widgets in a library so the UI tests use the real windows
add_library(dbzlauncher_ui STATIC
  ui/AppContext.cpp
  ui/Theme.cpp
  ui/Widgets.cpp
  ui/HomePage.cpp
  ui/GamePage.cpp
  ui/IsoPage.cpp
  ui/ProgressPage.cpp
  ui/LibraryPage.cpp
  ui/SettingsPage.cpp
  ui/ModsPage.cpp
  ui/TrophyPage.cpp
  ui/UpdateBar.cpp
  ui/SecretShortcut.cpp
  ui/GamepadNavigator.cpp
  ui/MainWindow.cpp
  ui/style/ui.qrc
)
target_link_libraries(dbzlauncher_ui PUBLIC dbzlauncher_core ps2engine Qt6::Widgets PRIVATE Qt6::Network)
if(SDL3_FOUND)
  # gamepad navigation (Steam Deck); without SDL3 keyboard and mouse still work
  target_link_libraries(dbzlauncher_ui PRIVATE SDL3::SDL3)
  target_compile_definitions(dbzlauncher_ui PRIVATE DBZL_HAVE_SDL3)
endif()

add_executable(dbz-launcher WIN32 ui/main.cpp)
target_link_libraries(dbz-launcher PRIVATE dbzlauncher_ui)
target_compile_definitions(dbz-launcher PRIVATE DBZL_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
set_target_properties(dbz-launcher PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
ps2_win_app(dbz-launcher) # UTF-8 code page: ps2mods and launcher_core open UTF-8 paths
ps2_win_app(dbz-launcher-cli)
if(WIN32)
  # DEC-192: the OpenDBZDC logo as the icon of the program, and its name
  configure_file(resources/opendbzdc.rc.in ${CMAKE_CURRENT_BINARY_DIR}/opendbzdc.rc @ONLY)
  target_sources(dbz-launcher PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/opendbzdc.rc)
endif()

# UI tests: offscreen platform, real pages, no window on screen
add_executable(dbzlauncher-ui-tests tests/test_ui.cpp)
target_link_libraries(dbzlauncher-ui-tests PRIVATE dbzlauncher_ui Qt6::Test)
target_compile_definitions(dbzlauncher-ui-tests PRIVATE DBZL_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME launcher-qt-ui COMMAND dbzlauncher-ui-tests)
# Mods page (DEC-136): switches, order, conflicts, import, restore
add_executable(dbzlauncher-mods-ui-tests tests/test_mods_ui.cpp)
target_link_libraries(dbzlauncher-mods-ui-tests PRIVATE dbzlauncher_ui Qt6::Test)
add_test(NAME launcher-qt-mods-ui COMMAND dbzlauncher-mods-ui-tests)
set_tests_properties(launcher-qt-ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(launcher-qt-mods-ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
