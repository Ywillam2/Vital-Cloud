cmake_minimum_required(VERSION 3.21)

project(vital-desktop VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 上位机（照护端桌面客户端）：Qt Quick / QML
# 依赖 Qt Quick（qtdeclarative）。Qt 安装器里没勾的话，用 Maintenance Tool 补上 “Qt Quick”。
find_package(Qt6 6.5 REQUIRED COMPONENTS Quick)

qt_standard_project_setup(REQUIRES 6.5)

qt_add_executable(vital-desktop
    main.cpp
)

# Theme.qml 是一个单例（pragma Singleton）。要在 qt_add_qml_module 之前声明。
set_source_files_properties(Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(vital-desktop
    URI VitalDesktop
    VERSION 1.0
    QML_FILES
        Main.qml
        Theme.qml
        AppBar.qml
        HeroBand.qml
        VitalSlot.qml
        TrendChart.qml
        Btn.qml
)

target_link_libraries(vital-desktop PRIVATE
    Qt6::Quick
)

set_target_properties(vital-desktop PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE TRUE
)
