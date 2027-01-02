cmake_minimum_required(VERSION 3.21)
project(coderterm LANGUAGES CXX)
if(APPLE)
  enable_language(OBJCXX)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
enable_testing()
find_package(Qt6 REQUIRED COMPONENTS Widgets Concurrent Test Svg Network)

# Rust core -> static library driven by cargo
set(TP_CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/core)
if(MSVC)
  set(TP_CORE_LIB ${CMAKE_CURRENT_BINARY_DIR}/cargo/release/coderterm_core.lib)
else()
  set(TP_CORE_LIB ${CMAKE_CURRENT_BINARY_DIR}/cargo/release/libcoderterm_core.a)
endif()
file(GLOB TP_CORE_RS ${TP_CORE_DIR}/src/*.rs
  ${CMAKE_CURRENT_SOURCE_DIR}/engine/pty/src/*.rs ${CMAKE_CURRENT_SOURCE_DIR}/engine/pty/Cargo.toml)
add_custom_command(
  OUTPUT ${TP_CORE_LIB}
  COMMAND cargo build --release --manifest-path ${TP_CORE_DIR}/Cargo.toml --target-dir ${CMAKE_CURRENT_BINARY_DIR}/cargo
  DEPENDS ${TP_CORE_RS} ${TP_CORE_DIR}/Cargo.toml
  COMMENT "Building Rust core")
add_custom_target(coderterm_core_build DEPENDS ${TP_CORE_LIB})
add_library(coderterm_core STATIC IMPORTED GLOBAL)
set_target_properties(coderterm_core PROPERTIES IMPORTED_LOCATION ${TP_CORE_LIB}
  INTERFACE_INCLUDE_DIRECTORIES "${TP_CORE_DIR};${CMAKE_CURRENT_SOURCE_DIR}/engine/pty")
if(WIN32)
  target_link_libraries(coderterm_core INTERFACE ntdll)
endif()
add_dependencies(coderterm_core coderterm_core_build)

add_subdirectory(engine)
target_link_libraries(coderterm_engine PUBLIC coderterm_core)
add_subdirectory(chat-ui)

set(TP_SOURCES
  src/CheckStyle.h
  src/RepoSummary.h
  src/ShiftWheel.h
  src/CoreBridge.h
  src/MenuStyle.cpp src/MenuStyle.h
  src/EngineHost.cpp
  src/CodeSearch.cpp src/CodeSearch.h
  src/FilePreview.cpp src/FilePreview.h
  src/CrashReport.cpp src/CrashReport.h
  src/PluminateLink.cpp src/PluminateLink.h
  src/PaneHeader.cpp src/PaneHeader.h
  src/TerminalPane.cpp src/TerminalPane.h
  src/TabBar.cpp src/TabBar.h
  src/SearchBar.cpp src/SearchBar.h
  src/AskAiBar.cpp src/AskAiBar.h
  src/TaskBar.cpp src/TaskBar.h
  src/TaskOutputDialog.cpp src/TaskOutputDialog.h
  src/DiffViewerDialog.cpp src/DiffViewerDialog.h
  src/CommitDialog.cpp src/CommitDialog.h
  src/SettingsDialog.cpp src/SettingsDialog.h src/ComboBox.h
  src/ChatHost.cpp src/ChatHost.h
  src/ChatView.cpp src/ChatView.h
  src/AutoscrollController.cpp src/AutoscrollController.h
  src/MainWindow.cpp src/MainWindow.h
  src/GlobalHotkey.cpp src/GlobalHotkey.h
  src/LiveVoice.h
)

# Live speech-to-text backend.
if(APPLE)
  list(APPEND TP_SOURCES src/LiveVoice_mac.mm)
  set(TP_LIVEVOICE_LIBS "-framework Speech" "-framework AVFoundation")
else()
  list(APPEND TP_SOURCES src/LiveVoice_none.cpp)
endif()

# Global show/hide hotkey backend.
if(APPLE)
  list(APPEND TP_SOURCES src/GlobalHotkey_mac.mm src/MacWindow_mac.mm)
  set(TP_HOTKEY_LIBS "-framework Carbon" "-framework AppKit")
elseif(UNIX)
  find_package(X11)
  if(X11_FOUND AND X11_Xkb_FOUND)
    list(APPEND TP_SOURCES src/GlobalHotkey_x11.cpp)
    set(TP_HOTKEY_LIBS X11::X11)
  else()
    message(WARNING "libX11 not found: global hotkey disabled (coderterm --toggle still works)")
    list(APPEND TP_SOURCES src/GlobalHotkey_none.cpp)
  endif()
elseif(WIN32)
  list(APPEND TP_SOURCES src/GlobalHotkey_win.cpp)
  set(TP_HOTKEY_LIBS user32)
else()
  list(APPEND TP_SOURCES src/GlobalHotkey_none.cpp)
endif()
qt_add_executable(coderterm WIN32 src/main.cpp ${TP_SOURCES})
qt_add_resources(coderterm "icons" PREFIX "/" FILES resources/pluminate.png)
target_include_directories(coderterm PRIVATE src)
target_link_libraries(coderterm PRIVATE coderterm_engine coderterm_chat_ui coderterm_core Qt6::Widgets Qt6::Concurrent Qt6::Svg Qt6::Network ${TP_HOTKEY_LIBS} ${TP_LIVEVOICE_LIBS})
if(WIN32)
  target_link_libraries(coderterm PRIVATE dwmapi)
  target_sources(coderterm PRIVATE packaging/coderterm.rc)
endif()
if(APPLE)
  target_link_libraries(coderterm PRIVATE "-framework CoreFoundation")
elseif(UNIX)
  add_custom_target(coderterm_copy_icon ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_CURRENT_SOURCE_DIR}/packaging/coderterm-512.png
      $<TARGET_FILE_DIR:coderterm>/icon.png)
  add_dependencies(coderterm coderterm_copy_icon)
endif()

qt_add_executable(corebridge_test tests/corebridge_test.cpp src/CoreBridge.h)
target_include_directories(corebridge_test PRIVATE src)
target_link_libraries(corebridge_test PRIVATE coderterm_core Qt6::Core Qt6::Test)
add_test(NAME corebridge COMMAND corebridge_test)
function(tp_qt_test name)
  qt_add_executable(${name} tests/${name}.cpp src/EngineHost.cpp src/MenuStyle.cpp src/TabBar.cpp)
  target_include_directories(${name} PRIVATE src)
  target_link_libraries(${name} PRIVATE coderterm_engine Qt6::Widgets Qt6::Test Qt6::Svg)
  if(APPLE)
    target_link_libraries(${name} PRIVATE "-framework CoreFoundation")
  endif()
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endfunction()
tp_qt_test(terminal_screen_test)
tp_qt_test(terminalview_test)
qt_add_executable(chatview_test tests/chatview_test.cpp src/ChatView.cpp src/ChatView.h src/ComboBox.h src/MenuStyle.cpp
  src/CodeSearch.cpp src/FilePreview.cpp src/FilePreview.h src/PluminateLink.cpp engine/qt/FileLinks.cpp
  src/AutoscrollController.cpp src/AutoscrollController.h src/ChatHost.cpp src/ChatHost.h
  src/LiveVoice.h)
target_include_directories(chatview_test PRIVATE src engine/qt)
target_link_libraries(chatview_test PRIVATE coderterm_chat_ui Qt6::Widgets Qt6::Network Qt6::Svg Qt6::Test ${TP_LIVEVOICE_LIBS})
if(APPLE)
  target_sources(chatview_test PRIVATE src/LiveVoice_mac.mm)
  target_link_libraries(chatview_test PRIVATE "-framework CoreFoundation")
else()
  target_sources(chatview_test PRIVATE src/LiveVoice_none.cpp)
endif()
add_test(NAME chatview_test COMMAND chatview_test)
set_tests_properties(chatview_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
qt_add_executable(preview_test tests/preview_test.cpp src/CodeSearch.cpp src/FilePreview.cpp src/FilePreview.h
  src/MenuStyle.cpp src/PluminateLink.cpp engine/qt/FileLinks.cpp)
target_include_directories(preview_test PRIVATE src engine/qt)
target_link_libraries(preview_test PRIVATE Qt6::Widgets Qt6::Network Qt6::Svg Qt6::Test)
add_test(NAME preview COMMAND preview_test)
set_tests_properties(preview PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
qt_add_executable(crashreport_test tests/crashreport_test.cpp src/CrashReport.cpp)
target_include_directories(crashreport_test PRIVATE src)
target_link_libraries(crashreport_test PRIVATE Qt6::Widgets Qt6::Test)
add_test(NAME crashreport COMMAND crashreport_test)
set_tests_properties(crashreport PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
qt_add_executable(panesplitter_test tests/panesplitter_test.cpp)
target_link_libraries(panesplitter_test PRIVATE coderterm_engine Qt6::Widgets Qt6::Test)
add_test(NAME panesplitter COMMAND panesplitter_test)
set_tests_properties(panesplitter PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

if(APPLE)
  target_link_options(coderterm PRIVATE "LINKER:-sectcreate,__TEXT,__info_plist,${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos-dev-Info.plist")
endif()

add_test(NAME core_rust COMMAND cargo test --manifest-path ${TP_CORE_DIR}/Cargo.toml)
add_test(NAME engine_rust COMMAND cargo test --manifest-path ${CMAKE_CURRENT_SOURCE_DIR}/engine/pty/Cargo.toml
  --target-dir ${CMAKE_CURRENT_BINARY_DIR}/cargo-engine)
add_test(NAME smoke COMMAND coderterm)
set_tests_properties(smoke PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;TP_HEADLESS_EXIT=1")

# Install + Debian package (cpack -G DEB)
include(GNUInstallDirs)
install(TARGETS coderterm RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(UNIX AND NOT APPLE)
  install(FILES packaging/coderterm.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
  foreach(sz 48 64 128 256 512)
    install(FILES packaging/coderterm-${sz}.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${sz}x${sz}/apps RENAME coderterm.png)
  endforeach()
  install(FILES packaging/io.github.pluminate.coderterm.metainfo.xml
          DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
endif()
set(CPACK_PACKAGE_NAME coderterm)
set(CPACK_PACKAGE_VERSION "$ENV{CODERTERM_VERSION}")
if(NOT CPACK_PACKAGE_VERSION)
  set(CPACK_PACKAGE_VERSION "1.1.0")
endif()
set(CPACK_PACKAGE_CONTACT "Pluminate")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/Pluminate/coderterm")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/Pluminate/coderterm")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "CoderTerm terminal emulator")
set(CPACK_GENERATOR DEB)
set(CPACK_DEBIAN_PACKAGE_SECTION utils)
# Hand-written deps so one build installs on every Ubuntu/Debian release:
# Qt libs were renamed with/without the t64 suffix between releases, which
# auto-generated (shlibdeps) dependencies can't express as alternatives.
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS OFF)
set(CPACK_DEBIAN_PACKAGE_DEPENDS
  "libc6, libstdc++6, libgcc-s1, libgl1, libx11-6, libqt6core6t64 | libqt6core6, libqt6gui6t64 | libqt6gui6, libqt6widgets6t64 | libqt6widgets6, libqt6network6t64 | libqt6network6, libqt6svg6")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)
