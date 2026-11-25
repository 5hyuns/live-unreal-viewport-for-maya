add_library(luv_tools_common INTERFACE)
target_include_directories(luv_tools_common INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/common)

add_executable(fake-ue fake-ue/main.cpp)
target_link_libraries(fake-ue PRIVATE luv_protocol luv_tools_common)

add_executable(fake-maya fake-maya/main.cpp)
target_link_libraries(fake-maya PRIVATE luv_protocol luv_tools_common)
