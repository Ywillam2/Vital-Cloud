qt_add_executable(vital-sim
    src/main.cpp
)

target_link_libraries(vital-sim PRIVATE
    Qt6::Core
    Qt6::Mqtt
)

if(MSVC)
    target_compile_options(vital-sim PRIVATE /utf-8 /W3)
else()
    target_compile_options(vital-sim PRIVATE -Wall -Wextra)
endif()
