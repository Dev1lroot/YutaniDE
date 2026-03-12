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