# Shared chat UI, part of CoderTerm: change it only from the CoderTerm repository.
# Pure Qt Widgets chat components with no IDE-specific or CoreBridge dependencies.
add_library(coderterm_chat_ui INTERFACE)
target_include_directories(coderterm_chat_ui INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(coderterm_chat_ui INTERFACE Qt6::Widgets Qt6::Svg)
target_compile_features(coderterm_chat_ui INTERFACE cxx_std_20)

# Reusable ChatView + ChatHost library for embedding askagents's native chat UI
# inside any host (CoderTerm or Pluminate's terminal panel). Hosts provide MenuStyle and AutoscrollController.
if(TARGET coderterm_engine)
  add_library(coderterm_chat_view STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ChatHost.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ChatHost.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ChatView.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ChatView.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/CodeSearch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/CodeSearch.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/FilePreview.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/FilePreview.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PluminateLink.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PluminateLink.h)
  target_include_directories(coderterm_chat_view PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)
  target_link_libraries(coderterm_chat_view PUBLIC
    coderterm_chat_ui
    coderterm_engine
    Qt6::Network)
  target_compile_features(coderterm_chat_view PUBLIC cxx_std_20)
endif()
