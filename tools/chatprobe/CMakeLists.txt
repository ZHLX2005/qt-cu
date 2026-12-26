cmake_minimum_required(VERSION 3.21)
project(ChatProbe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Network)
qt_standard_project_setup()

add_executable(ChatProbe
    main.cpp
    ../../src/OpenAIChatClient.h
    ../../src/OpenAIChatClient.cpp
)
target_include_directories(ChatProbe PRIVATE ../../src)
target_link_libraries(ChatProbe PRIVATE Qt6::Core Qt6::Network)
