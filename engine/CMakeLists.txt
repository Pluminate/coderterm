# Terminal engine, part of PlumTerm: change it only from the PlumTerm repository.
# The Qt half. The Rust half (pty/) is a crate: the host either depends on it from its own Rust library or
# builds it as a static library, and links the result to plumterm_engine.
add_library(plumterm_engine STATIC
  qt/TerminalScreen.cpp qt/TerminalScreen.h
  qt/TerminalView.cpp qt/TerminalView.h qt/InputUndo.h
  qt/FileLinks.cpp qt/FileLinks.h
  qt/PaneSplitter.cpp qt/PaneSplitter.h)
set_target_properties(plumterm_engine PROPERTIES AUTOMOC ON CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
  POSITION_INDEPENDENT_CODE ON)
target_include_directories(plumterm_engine PUBLIC qt pty)
target_link_libraries(plumterm_engine PUBLIC Qt6::Widgets)
