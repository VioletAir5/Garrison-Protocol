cmake_minimum_required(VERSION 3.20)
project(GarrisonProtocol LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Boost CONFIG REQUIRED)
find_package(Threads REQUIRED)

add_library(garrison_net STATIC src/net/WebSocketSession.cpp)
target_compile_features(garrison_net PUBLIC cxx_std_20)
target_include_directories(garrison_net PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(garrison_net PUBLIC Boost::headers)

add_executable(room_service src/app/main.cpp)
target_compile_features(room_service PRIVATE cxx_std_20)
target_link_libraries(room_service PRIVATE Boost::headers Threads::Threads garrison_net)


add_executable(demo src/app/demo.cpp)
target_compile_features(demo PRIVATE cxx_std_20)
target_link_libraries(demo PRIVATE Boost::headers Threads::Threads)