cmake_minimum_required(VERSION 3.16)
project(bridgeburner VERSION 3.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt5 5.14 REQUIRED COMPONENTS Widgets)

# Everything except main() lives in a library so the tests can link it too.
file(GLOB BB_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(FILTER BB_SOURCES EXCLUDE REGEX "src/main\\.cpp$")
add_library(bbcore STATIC ${BB_SOURCES} data/resources.qrc)
target_include_directories(bbcore PUBLIC src)
target_compile_options(bbcore PRIVATE -Wall -Wextra)
target_compile_definitions(bbcore PUBLIC BB_VERSION="${PROJECT_VERSION}" QT_NO_CAST_FROM_BYTEARRAY)
target_link_libraries(bbcore PUBLIC Qt5::Widgets)

add_executable(bridgeburner src/main.cpp)
target_link_libraries(bridgeburner PRIVATE bbcore)
if(WIN32)
  # A program with an icon and no console window.
  target_sources(bridgeburner PRIVATE packaging/windows/bridgeburner.rc)
  set_target_properties(bridgeburner PROPERTIES WIN32_EXECUTABLE ON)
endif()

add_executable(bridgeburner-tests tests/tests.cpp)
target_link_libraries(bridgeburner-tests PRIVATE bbcore)

install(TARGETS bridgeburner RUNTIME DESTINATION bin)
if(UNIX AND NOT APPLE)
  install(FILES data/bridgeburner.desktop DESTINATION share/applications)
  install(FILES data/icon-512.png DESTINATION share/icons/hicolor/512x512/apps RENAME bridgeburner.png)
  install(FILES THIRD-PARTY.md DESTINATION share/licenses/bridgeburner)
endif()
