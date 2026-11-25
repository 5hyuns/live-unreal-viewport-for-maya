# Protocol headers shared by the Maya plugin, the UE plugin and the fake peers.
add_library(luv_protocol INTERFACE)
target_include_directories(luv_protocol INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/protocol)

add_library(luv_doctest INTERFACE)
target_include_directories(luv_doctest INTERFACE ${PROJECT_SOURCE_DIR}/third_party/doctest)
# Use the real <ostream> etc.; doctest's own forward declarations break std::string_view output on MSVC.
target_compile_definitions(luv_doctest INTERFACE DOCTEST_CONFIG_USE_STD_HEADERS)

add_subdirectory(tools)
add_subdirectory(protocol/tests)
