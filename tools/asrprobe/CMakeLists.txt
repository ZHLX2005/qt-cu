cmake_minimum_required(VERSION 3.21)
project(AsrProbe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Network WebSockets)
qt_standard_project_setup()

add_executable(AsrProbe
    main.cpp
    ../../src/BaiduAsrClient.h
    ../../src/BaiduAsrClient.cpp
)
target_include_directories(AsrProbe PRIVATE ../../src)
target_link_libraries(AsrProbe PRIVATE Qt6::Core Qt6::Network Qt6::WebSockets)
