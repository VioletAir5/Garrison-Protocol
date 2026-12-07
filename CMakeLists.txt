cmake_minimum_required(VERSION 3.20)
project(GarrisonProtocol LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Boost CONFIG REQUIRED)
find_package(Threads REQUIRED)

add_executable(room_service src/app/main.cpp)
target_compile_features(room_service PRIVATE cxx_std_20)
target_link_libraries(room_service PRIVATE Boost::headers Threads::Threads)

add_library(room src/room/Room.cpp src/room/Gameplay.cpp)
target_compile_features(room PUBLIC cxx_std_20)
target_include_directories(room PUBLIC src)
target_include_directories(room SYSTEM PUBLIC vendor)

include(CTest)
if(BUILD_TESTING)
    add_executable(room_tests tests/room.cpp)
    target_link_libraries(room_tests PRIVATE room)
    add_test(NAME room_rules COMMAND room_tests)
endif()

find_package(OpenSSL REQUIRED COMPONENTS Crypto)
target_sources(room_service PRIVATE src/Directory.cpp src/Session.cpp)
target_link_libraries(room_service PRIVATE room OpenSSL::Crypto)
if(BUILD_TESTING)
    add_executable(outbox_tests tests/outbox.cpp)
    target_link_libraries(outbox_tests PRIVATE room)
    add_test(NAME outbox_limits COMMAND outbox_tests)
endif()

configure_file(web/index.html index.html COPYONLY)

target_sources(room_service PRIVATE src/RedisDirectory.cpp)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(HIREDIS QUIET IMPORTED_TARGET hiredis)
    if(HIREDIS_FOUND)
        target_link_libraries(room_service PRIVATE PkgConfig::HIREDIS)
        target_compile_definitions(room_service PRIVATE GP_HAVE_HIREDIS)
    endif()
endif()
