cmake_minimum_required(VERSION 3.21)

project(vital-cloud VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 需要 Qt 的 Core / Network / Sql / Mqtt 四个模块
# 其中 Mqtt 是附加模块（Qt Maintenance Tool 里 “Qt MQTT”），没装会在这里报错
# 最低 6.4：云服务器 Ubuntu 24.04 自带 Qt 6.4.2（配源码编译的 Qt MQTT）；Windows 的 Qt 6.10 也满足
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Network Sql Mqtt)

qt_standard_project_setup()

# 两个可执行程序统一输出到 <构建目录>/bin 下
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

add_subdirectory(backend)
add_subdirectory(simulator)
