cmake_minimum_required(VERSION 3.16)
project(bridgeburner VERSION 3.6.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt5 5.14 REQUIRED COMPONENTS Widgets)
find_package(Threads REQUIRED)

# LibRaw reads the sensor's own numbers out of RAW files. Its source is in
# third_party/libraw and is compiled in, so every platform has the same one
# and there is nothing more to install or to ship. (Its *_ph.cpp files stand in
# for parts left out of a smaller build: not for this one.)
file(GLOB_RECURSE LIBRAW_SOURCES CONFIGURE_DEPENDS third_party/libraw/src/*.cpp)
list(FILTER LIBRAW_SOURCES EXCLUDE REGEX "_ph\\.cpp$")
add_library(libraw STATIC ${LIBRAW_SOURCES})
set_target_properties(libraw PROPERTIES OUTPUT_NAME raw AUTOMOC OFF AUTORCC OFF)
target_include_directories(libraw SYSTEM PUBLIC third_party/libraw)
target_compile_definitions(libraw PUBLIC LIBRAW_NODLL)
target_compile_options(libraw PRIVATE -w)
target_link_libraries(libraw PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(libraw PUBLIC ws2_32)
endif()

# Everything except main() lives in a library so the tests can link it too.
file(GLOB BB_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(FILTER BB_SOURCES EXCLUDE REGEX "src/main\\.cpp$")
add_library(bbcore STATIC ${BB_SOURCES} data/resources.qrc)
target_include_directories(bbcore PUBLIC src)
target_compile_options(bbcore PRIVATE -Wall -Wextra)
target_compile_definitions(bbcore PUBLIC BB_VERSION="${PROJECT_VERSION}" QT_NO_CAST_FROM_BYTEARRAY)
target_link_libraries(bbcore PUBLIC Qt5::Widgets libraw)
# (control surfaces: MIDI as each system has it built in)
if(APPLE)
  target_link_libraries(bbcore PUBLIC "-framework CoreMIDI" "-framework CoreFoundation")
elseif(WIN32)
  target_link_libraries(bbcore PUBLIC winmm)
endif()

add_executable(bridgeburner src/main.cpp)
target_link_libraries(bridgeburner PRIVATE bbcore)
if(WIN32)
  # A program with an icon and no console window.
  target_sources(bridgeburner PRIVATE packaging/windows/bridgeburner.rc)
  set_target_properties(bridgeburner PROPERTIES WIN32_EXECUTABLE ON)
endif()

add_executable(bridgeburner-tests tests/tests.cpp)
target_link_libraries(bridgeburner-tests PRIVATE bbcore)

# Not built unless asked for: the cleaning and sharpening, stage by stage, against
# the Python they were worked out in (see tools/cleancheck.cpp).
add_executable(bb-cleancheck EXCLUDE_FROM_ALL tools/cleancheck.cpp)
target_link_libraries(bb-cleancheck PRIVATE bbcore)
add_executable(bb-alikecheck EXCLUDE_FROM_ALL tools/alikecheck.cpp)
target_link_libraries(bb-alikecheck PRIVATE bbcore)

install(TARGETS bridgeburner RUNTIME DESTINATION bin)
if(UNIX AND NOT APPLE)
  install(FILES data/bridgeburner.desktop DESTINATION share/applications)
  install(FILES data/icon-512.png DESTINATION share/icons/hicolor/512x512/apps RENAME bridgeburner.png)
  install(FILES THIRD-PARTY.md DESTINATION share/licenses/bridgeburner)
endif()
