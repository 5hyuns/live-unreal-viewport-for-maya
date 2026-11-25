function(luv_add_test name)
  add_executable(${name} doctest_main.cpp ${ARGN})
  target_link_libraries(${name} PRIVATE luv_protocol luv_doctest luv_tools_common)
  target_compile_definitions(${name} PRIVATE
    LUV_FAKE_UE_PATH=L"$<TARGET_FILE:fake-ue>"
    LUV_FAKE_MAYA_PATH=L"$<TARGET_FILE:fake-maya>")
  add_dependencies(${name} fake-ue fake-maya)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

luv_add_test(luv_test_records test_records.cpp)
luv_add_test(luv_test_ipc test_ipc.cpp)
luv_add_test(luv_test_events test_events.cpp)
luv_add_test(luv_test_fake_peers test_fake_peers.cpp)
