# liveUnrealViewport.mll - the Maya plug-in, built for one Maya version per
# build folder (Maya 2022, 2024 and 2026 are supported):
#   cmake -S . -B build                                   (Maya 2026)
#   cmake -S . -B build/maya2024 -DLUV_MAYA_VERSION=2024
#   cmake -S . -B build/maya2022 -DMAYA_LOCATION="C:/Program Files/Autodesk/Maya2022"
# The version is read from the Maya headers, so MAYA_LOCATION alone is enough.
set(LUV_MAYA_VERSION "2026" CACHE STRING "Maya version to build the plug-in for (picks the default MAYA_LOCATION)")
set(MAYA_LOCATION "C:/Program Files/Autodesk/Maya${LUV_MAYA_VERSION}" CACHE PATH "Maya install folder (include/ and lib/ are used)")

if(NOT EXISTS "${MAYA_LOCATION}/include/maya/MFnPlugin.h")
  message(WARNING "Maya headers not found under ${MAYA_LOCATION}; the Maya plugin is not built.")
  return()
endif()

file(STRINGS "${MAYA_LOCATION}/include/maya/MTypes.h" _luv_api REGEX "^#define MAYA_API_VERSION [0-9]+")
string(REGEX REPLACE "^#define MAYA_API_VERSION ([0-9][0-9][0-9][0-9]).*" "\\1" LUV_MAYA_HEADER_VERSION "${_luv_api}")
if(NOT LUV_MAYA_HEADER_VERSION MATCHES "^[0-9][0-9][0-9][0-9]$")
  message(FATAL_ERROR "Cannot read MAYA_API_VERSION from ${MAYA_LOCATION}/include/maya/MTypes.h")
endif()
if(LUV_MAYA_HEADER_VERSION LESS 2022)
  message(FATAL_ERROR "Maya ${LUV_MAYA_HEADER_VERSION} is too old; the plug-in needs Maya 2022 or later.")
endif()
message(STATUS "Live Unreal Viewport: Maya plug-in for Maya ${LUV_MAYA_HEADER_VERSION} (${MAYA_LOCATION})")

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

# Maya module layout (cmake --install <build folder> --config Release --prefix dist,
# once for each Maya version's build folder):
#   maya/LiveUnrealViewport.mod (one section per Maya version)
#   maya/LiveUnrealViewport/plug-ins/<Maya version>/liveUnrealViewport.mll and shaders/
#   maya/LiveUnrealViewport/scripts/ (Python, on the module's script path, shared by all versions)
set(LUV_MODULE_DIR "maya/LiveUnrealViewport")
set(LUV_PLUGIN_DIR "${LUV_MODULE_DIR}/plug-ins/${LUV_MAYA_HEADER_VERSION}")
install(TARGETS liveUnrealViewport RUNTIME DESTINATION "${LUV_PLUGIN_DIR}" LIBRARY DESTINATION "${LUV_PLUGIN_DIR}")
install(DIRECTORY shaders/ DESTINATION "${LUV_PLUGIN_DIR}/shaders")
install(FILES python/luv_materials.py python/luv_material_match.py python/luv_material_sync.py python/luv_menu.py python/luv_panel.py DESTINATION "${LUV_MODULE_DIR}/scripts")
install(FILES LiveUnrealViewport.mod DESTINATION "maya")
