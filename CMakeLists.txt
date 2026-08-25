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
  src/platform.cpp
  src/gui/theme.cpp
  src/gui/app.cpp
)

target_include_directories(TicketApp PRIVATE
  src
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

# ---- No console window on Windows -------------------------------------------
# Without this, CMake links TicketApp as a "Console subsystem" binary by
# default, so Windows spawns a CMD-style console window alongside the actual
# GLFW/ImGui window every time you launch it (both showing as "TicketApp" —
# that's what you're seeing). WIN32_EXECUTABLE switches the PE header to the
# "Windows (GUI)" subsystem instead, which stops Windows from allocating one.
#
# MSVC additionally needs /ENTRY:mainCRTStartup: switching to the GUI
# subsystem normally means the linker expects a WinMain() entry point, but
# our code (and GLFW) uses a plain main() — this flag tells the linker to
# keep using the regular C-runtime startup that calls main(), while still
# reporting the GUI subsystem to Windows. MinGW doesn't need this: its
# runtime calls main() either way, regardless of subsystem.
if(WIN32)
  set_target_properties(TicketApp PROPERTIES WIN32_EXECUTABLE TRUE)
  if(MSVC)
    set_target_properties(TicketApp PROPERTIES LINK_FLAGS "/ENTRY:mainCRTStartup")
  endif()
endif()

# Ship our own CA bundle and a Unicode-capable font next to the executable.
# CA bundle: see slack_client.cpp — some libcurl builds (notably MSYS2/MinGW
# ones) are compiled with a hardcoded default CA-bundle path from the build
# machine that doesn't exist once the .exe is copied elsewhere, causing
# CURLE_SSL_CACERT_BADFILE. Font: Dear ImGui's built-in font is Basic-Latin
# only, so without a real TTF, accented text (Romanian ă/â/î/ș/ț, etc.)
# renders as "?" — see main.cpp.
add_custom_command(TARGET TicketApp POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${CMAKE_SOURCE_DIR}/resources/cacert.pem
          $<TARGET_FILE_DIR:TicketApp>/cacert.pem
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${CMAKE_SOURCE_DIR}/resources/Roboto-Medium.ttf
          $<TARGET_FILE_DIR:TicketApp>/Roboto-Medium.ttf
  COMMENT "Copying cacert.pem and Roboto-Medium.ttf next to the TicketApp executable"
)

message(STATUS "TicketApp will be built with: ${CMAKE_CXX_FLAGS_RELEASE}")
