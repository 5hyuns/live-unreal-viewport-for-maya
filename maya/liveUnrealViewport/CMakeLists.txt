# liveUnrealViewport.mll - the Maya 2026 plugin.
set(MAYA_LOCATION "C:/Program Files/Autodesk/Maya2026" CACHE PATH "Maya 2026 install folder (include/ and lib/ are used)")

if(NOT EXISTS "${MAYA_LOCATION}/include/maya/MFnPlugin.h")
  message(WARNING "Maya headers not found under ${MAYA_LOCATION}; the Maya plugin is not built.")
  return()
endif()

add_library(liveUnrealViewport SHARED
  src/plugin.cpp
  src/LuvCommand.cpp
  src/LuvCameraPull.cpp
  src/LuvAssetPick.cpp
  src/LuvConnection.cpp
  src/LuvRenderOverride.cpp
  src/LuvViewWriter.cpp
  src/LuvGeometry.cpp
  src/LuvSceneTracker.cpp
  src/LuvNotSent.cpp
  src/LuvMaterialAttrs.cpp
  src/LuvLights.cpp
  src/LuvEngineActorNode.cpp
  src/LuvLevelActorNode.cpp
  src/LuvLevelPick.cpp
  src/LuvLevelSave.cpp
  src/LuvRequestBuilder.cpp
  src/LuvSettings.cpp
  src/LuvSettingsNode.cpp
  src/LuvGpuReceive.cpp
)
set_target_properties(liveUnrealViewport PROPERTIES PREFIX "" SUFFIX ".mll")
target_include_directories(liveUnrealViewport SYSTEM PRIVATE "${MAYA_LOCATION}/include")
target_include_directories(liveUnrealViewport PRIVATE src "${PROJECT_SOURCE_DIR}/third_party/xxhash" "${PROJECT_SOURCE_DIR}/shared/tools/common")
target_link_directories(liveUnrealViewport PRIVATE "${MAYA_LOCATION}/lib")
target_link_libraries(liveUnrealViewport PRIVATE luv_protocol OpenMaya OpenMayaUI OpenMayaRender OpenMayaAnim Foundation d3d11 dxgi)
target_compile_definitions(liveUnrealViewport PRIVATE NT_PLUGIN REQUIRE_IOSTREAM _BOOL)
target_link_options(liveUnrealViewport PRIVATE /export:initializePlugin /export:uninitializePlugin)

# The render override loads its effect files from <plug-in folder>/shaders.
add_custom_command(TARGET liveUnrealViewport POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/shaders" "$<TARGET_FILE_DIR:liveUnrealViewport>/shaders")

# Maya module layout (cmake --install build --config Release --prefix dist):
#   maya/LiveUnrealViewport.mod
#   maya/LiveUnrealViewport/plug-ins/liveUnrealViewport.mll and shaders/
#   maya/LiveUnrealViewport/scripts/ (Python, on the module's script path)
set(LUV_MODULE_DIR "maya/LiveUnrealViewport")
install(TARGETS liveUnrealViewport RUNTIME DESTINATION "${LUV_MODULE_DIR}/plug-ins" LIBRARY DESTINATION "${LUV_MODULE_DIR}/plug-ins")
install(DIRECTORY shaders/ DESTINATION "${LUV_MODULE_DIR}/plug-ins/shaders")
install(FILES python/luv_materials.py python/luv_material_match.py python/luv_material_sync.py python/luv_menu.py python/luv_panel.py DESTINATION "${LUV_MODULE_DIR}/scripts")
install(FILES LiveUnrealViewport.mod DESTINATION "maya")
