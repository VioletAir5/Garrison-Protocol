cmake_minimum_required(VERSION 3.20)
project(GarrisonProtocol LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Boost CONFIG REQUIRED)
find_package(Threads REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json 3.11 QUIET CONFIG)
if(NOT nlohmann_json_FOUND)
    include(FetchContent)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    FetchContent_Declare(nlohmann_json
        URL https://codeload.github.com/nlohmann/json/tar.gz/refs/tags/v3.11.3
        URL_HASH SHA256=0d8ef5af7f9794e3263480193c491549b2ba6cc74bb018906202ada498a79406
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

add_library(garrison_protocol STATIC src/protocol/MessageDecoder.cpp)
target_compile_features(garrison_protocol PUBLIC cxx_std_20)
target_include_directories(garrison_protocol PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(garrison_protocol PUBLIC nlohmann_json::nlohmann_json)

add_library(garrison_net STATIC src/net/WebSocketSession.cpp)
target_compile_features(garrison_net PUBLIC cxx_std_20)
target_include_directories(garrison_net PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(garrison_net PUBLIC Boost::headers)

add_library(garrison_session STATIC
    src/session/PlayerSession.cpp
    src/session/CommandReceipts.cpp
    src/session/ViewStream.cpp
    src/session/SessionManager.cpp
)
target_compile_features(garrison_session PUBLIC cxx_std_20)
target_include_directories(garrison_session PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_library(garrison_game STATIC src/game/Garrison.cpp)
target_compile_features(garrison_game PUBLIC cxx_std_20)
target_include_directories(garrison_game PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_library(garrison_room STATIC
    src/room/room.cpp
    src/room/RoomManager.cpp
)
target_link_libraries(garrison_room PUBLIC garrison_game)
target_compile_features(garrison_room PUBLIC cxx_std_20)
target_include_directories(garrison_room PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_library(garrison_router STATIC
    src/app/MessageContext.cpp
    src/app/MessageRouter.cpp
    src/app/Routes.cpp
    src/app/Hello.cpp
    src/app/RoomRoutes.cpp
    src/app/RoomState.cpp
    src/app/ViewBuilder.cpp
    src/app/GarrisonViews.cpp
    src/app/GarrisonOrders.cpp
    src/app/RoomBroadcaster.cpp
)
target_link_libraries(garrison_router PUBLIC garrison_protocol garrison_session garrison_room PRIVATE spdlog::spdlog)

add_executable(room_service src/app/main.cpp)
target_compile_features(room_service PRIVATE cxx_std_20)
target_link_libraries(room_service PRIVATE
    Boost::headers Threads::Threads garrison_net garrison_router spdlog::spdlog
)


add_executable(demo src/app/demo.cpp)
target_compile_features(demo PRIVATE cxx_std_20)
target_link_libraries(demo PRIVATE Boost::headers Threads::Threads)

include(CTest)
if(BUILD_TESTING)
    add_executable(garrison_game_test tests/GarrisonTest.cpp)
    target_link_libraries(garrison_game_test PRIVATE garrison_game)
    add_test(NAME garrison_game COMMAND garrison_game_test)

    # Handwritten rules. Run this exercise explicitly until implemented.
    add_executable(counter_game_test EXCLUDE_FROM_ALL
        src/game/CounterGame.cpp
        tests/CounterGameTest.cpp
    )
    target_compile_features(counter_game_test PRIVATE cxx_std_20)
    target_include_directories(counter_game_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

    add_executable(view_test tests/ViewTest.cpp)
    target_link_libraries(view_test PRIVATE garrison_router garrison_net Threads::Threads)
    add_test(NAME view COMMAND view_test)

    add_executable(broadcast_test tests/BroadcastTest.cpp)
    target_link_libraries(broadcast_test PRIVATE
        garrison_router garrison_net Threads::Threads
    )

    add_test(NAME broadcast COMMAND broadcast_test)

    add_executable(room_test tests/RoomTest.cpp)
    target_link_libraries(room_test PRIVATE garrison_room)
    add_test(NAME room COMMAND room_test)

    add_executable(session_test tests/SessionTest.cpp)
    target_link_libraries(session_test PRIVATE garrison_session garrison_net Threads::Threads)
    add_test(NAME session COMMAND session_test)

    add_executable(message_decoder_test tests/MessageDecoderTest.cpp)
    target_link_libraries(message_decoder_test PRIVATE garrison_protocol)
    add_test(NAME message_decoder COMMAND message_decoder_test)

    add_executable(message_router_test tests/MessageRouterTest.cpp)
    target_link_libraries(message_router_test PRIVATE garrison_router garrison_net Threads::Threads)
    add_test(NAME message_router COMMAND message_router_test)
endif()
