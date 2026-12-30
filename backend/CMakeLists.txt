qt_add_executable(vital-cloud
    src/main.cpp
    src/appconfig.h
    src/appconfig.cpp
    src/vitalrecord.h
    src/vitalrecord.cpp
    src/databasemanager.h
    src/databasemanager.cpp
    src/mqttservice.h
    src/mqttservice.cpp
    src/httpserver.h
    src/httpserver.cpp
    src/ingestservice.h
    src/ingestservice.cpp
    src/baseline.h
    src/baselineservice.h
    src/baselineservice.cpp
    src/alertevent.h
    src/alertevent.cpp
    src/alertengine.h
    src/alertengine.cpp
    src/alertnotifier.h
    src/alertnotifier.cpp
    src/maintenanceservice.h
    src/maintenanceservice.cpp
    src/commandservice.h
    src/commandservice.cpp
    src/watchdogservice.h
    src/watchdogservice.cpp
)

target_link_libraries(vital-cloud PRIVATE
    Qt6::Core
    Qt6::Network
    Qt6::Sql
    Qt6::Mqtt
)

# 开发期方便：exe 同目录没有 config.json 时，回退读源码目录的 backend/config.json
target_compile_definitions(vital-cloud PRIVATE
    VITAL_CLOUD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)

if(MSVC)
    target_compile_options(vital-cloud PRIVATE /utf-8 /W3)
else()
    target_compile_options(vital-cloud PRIVATE -Wall -Wextra)
endif()
