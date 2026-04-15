cmake_minimum_required(VERSION 3.10)
project(yutani)

set(CMAKE_CXX_STANDARD 17)
find_package(X11 REQUIRED)

add_executable(yutani
    main.cpp
    wm.cpp
    taskbar.cpp
    hotkeys.cpp
)

target_link_libraries(yutani PRIVATE X11)

# ── Testing ────────────────────────────────────────────────────────────────────
option(YUTANI_TESTS "Enable Xephyr integration tests" OFF)

if(YUTANI_TESTS)
    enable_testing()
    add_test(
        NAME xephyr_integration
        COMMAND ${CMAKE_SOURCE_DIR}/test_xephyr.sh
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    # Let the test script handle its own timeout; CTest gets 120 s
    set_tests_properties(xephyr_integration PROPERTIES TIMEOUT 120)
endif()
