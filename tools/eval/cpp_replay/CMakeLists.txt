cmake_minimum_required(VERSION 3.21)

project(vital-replay LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# 只需要 Core + Sql（不连 MQTT / 网络）
find_package(Qt6 REQUIRED COMPONENTS Core Sql)

set(VITAL_BACKEND_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../../backend/src)

add_executable(vital-replay
    main.cpp
    stub_database.cpp
    stub_database.h
    ${VITAL_BACKEND_SRC}/alertengine.h
    ${VITAL_BACKEND_SRC}/alertengine.cpp
    ${VITAL_BACKEND_SRC}/alertevent.h
    ${VITAL_BACKEND_SRC}/alertevent.cpp
    ${VITAL_BACKEND_SRC}/appconfig.h
    ${VITAL_BACKEND_SRC}/appconfig.cpp
    ${VITAL_BACKEND_SRC}/baseline.h
    ${VITAL_BACKEND_SRC}/baselineservice.h
    ${VITAL_BACKEND_SRC}/baselineservice.cpp
    ${VITAL_BACKEND_SRC}/vitalrecord.h
    ${VITAL_BACKEND_SRC}/vitalrecord.cpp
)

target_include_directories(vital-replay PRIVATE ${VITAL_BACKEND_SRC} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(vital-replay PRIVATE Qt6::Core Qt6::Sql)
