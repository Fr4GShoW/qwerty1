cmake_minimum_required(VERSION 3.15)
project(TicketApp LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# ---- Aggressive optimization flags for Release builds ----------------------
if(MSVC)
  add_compile_options($<$<CONFIG:Release>:/O2> $<$<CONFIG:Release>:/GL>)
else()
  add_compile_options($<$<CONFIG:Release>:-O3> $<$<CONFIG:Release>:-flto>)
  add_link_options($<$<CONFIG:Release>:-flto>)
endif()

# -march=native is opt-in only: it tunes for the exact CPU doing the build,
# which is correct for "build it and run it on this machine" but produces a
# binary that can crash with "illegal instruction" on any other CPU — never
# safe for a binary built by CI and downloaded elsewhere.
option(TICKETAPP_NATIVE_ARCH "Optimize for the build machine's exact CPU (unsafe to redistribute)" OFF)
if(TICKETAPP_NATIVE_ARCH AND NOT MSVC)
  add_compile_options($<$<CONFIG:Release>:-march=native>)
endif()

find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(CURL REQUIRED)
find_package(OpenGL REQUIRED)

# GLFW: prefer the system package (pkg-config), fall back to find_package
find_package(PkgConfig REQUIRED)
pkg_check_modules(GLFW REQUIRED glfw3)

# ---- Vendored dependencies (header-only / small, no network needed at build time) ----
set(IMGUI_DIR    ${CMAKE_SOURCE_DIR}/third_party/imgui)
set(HTTPLIB_DIR  ${CMAKE_SOURCE_DIR}/third_party/httplib)
set(JSON_DIR     ${CMAKE_SOURCE_DIR}/third_party/json)
set(TFD_DIR      ${CMAKE_SOURCE_DIR}/third_party/tinyfiledialogs)
set(STB_DIR      ${CMAKE_SOURCE_DIR}/third_party/stb)

add_library(imgui STATIC
  ${IMGUI_DIR}/imgui.cpp
  ${IMGUI_DIR}/imgui_draw.cpp
  ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp
  ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
  ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends ${GLFW_INCLUDE_DIRS})
target_compile_definitions(imgui PUBLIC IMGUI_IMPL_OPENGL_LOADER_GL3W=0)

add_library(tinyfiledialogs STATIC ${TFD_DIR}/tinyfiledialogs.c)
target_include_directories(tinyfiledialogs PUBLIC ${TFD_DIR})

# ---- Main executable --------------------------------------------------------
add_executable(TicketApp
  src/main.cpp
  src/common.cpp
  src/util.cpp
  src/config.cpp
  src/db.cpp
  src/slack_client.cpp
  src/pdf_writer.cpp
  src/web_server.cpp
  src/platform.cpp
  src/gui/theme.cpp
  src/gui/app.cpp
)

target_include_directories(TicketApp PRIVATE
  src
  ${HTTPLIB_DIR}
  ${JSON_DIR}
  ${STB_DIR}
  ${SQLite3_INCLUDE_DIRS}
  ${CURL_INCLUDE_DIRS}
)

target_link_libraries(TicketApp PRIVATE
  imgui
  tinyfiledialogs
  ${GLFW_LIBRARIES}
  OpenGL::GL
  ${SQLite3_LIBRARIES}
  ${CURL_LIBRARIES}
  Threads::Threads
)
target_link_directories(TicketApp PRIVATE ${GLFW_LIBRARY_DIRS})

if(WIN32)
  target_link_libraries(TicketApp PRIVATE ws2_32 wsock32 wininet advapi32 shell32)
  target_compile_definitions(TicketApp PRIVATE CURL_STATICLIB)
endif()

if(APPLE)
  target_link_libraries(TicketApp PRIVATE "-framework Cocoa" "-framework IOKit")
endif()

message(STATUS "TicketApp will be built with: ${CMAKE_CXX_FLAGS_RELEASE}")
