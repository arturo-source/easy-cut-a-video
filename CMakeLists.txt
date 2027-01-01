cmake_minimum_required(VERSION 3.22)
project(easycut LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Svg)
find_package(Threads REQUIRED)
find_path(MPV_INCLUDE mpv/render.h REQUIRED)
find_library(MPV_LIBRARY mpv REQUIRED)

# Everything but main(), so that the tests can use it too.
add_library(core STATIC
  src/edit.cpp src/media.cpp src/mp4.cpp src/plan.cpp src/player.cpp src/project.cpp src/source.cpp
  src/timeline.cpp src/window.cpp src/player.h src/timeline.h src/window.h)
target_include_directories(core PUBLIC src ${MPV_INCLUDE})
target_link_libraries(core PUBLIC Qt6::Widgets Qt6::Svg ${MPV_LIBRARY} Threads::Threads)
target_compile_options(core PUBLIC -Wall -Wextra)

add_executable(easycut WIN32 MACOSX_BUNDLE src/main.cpp)
target_link_libraries(easycut PRIVATE core)
qt_add_resources(easycut assets PREFIX "/" BASE assets FILES assets/icon.svg assets/style.qss)

if(WIN32)
  enable_language(RC)
  target_sources(easycut PRIVATE assets/easycut.rc)
elseif(APPLE)
  target_sources(easycut PRIVATE assets/icon.icns)
  set_source_files_properties(assets/icon.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_target_properties(easycut PROPERTIES
    OUTPUT_NAME "Easy Cut"
    MACOSX_BUNDLE_BUNDLE_NAME "Easy Cut"
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.arturo-source.easycut"
    MACOSX_BUNDLE_ICON_FILE icon.icns
    MACOSX_BUNDLE_SHORT_VERSION_STRING 0.2.0
    MACOSX_BUNDLE_BUNDLE_VERSION 0.2.0)
else()
  find_package(Qt6 REQUIRED COMPONENTS DBus)
  target_link_libraries(easycut PRIVATE Qt6::DBus)
  include(GNUInstallDirs)
  install(TARGETS easycut)
  install(FILES assets/easycut.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
  install(FILES assets/icon.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME easycut.svg)
endif()

include(CTest)
if(BUILD_TESTING)
  find_package(Qt6 REQUIRED COMPONENTS Test)
  foreach(name logic window)
    add_executable(test_${name} tests/${name}.cpp)
    target_link_libraries(test_${name} PRIVATE core Qt6::Test)
    add_test(NAME ${name} COMMAND test_${name})
  endforeach()
endif()
