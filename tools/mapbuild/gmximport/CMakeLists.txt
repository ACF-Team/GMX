# The editor's maps, from the editor's own library and in its C++
add_library(gmximport_map STATIC editormap.cpp)
target_include_directories(gmximport_map PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gmximport_map PRIVATE gmx_editor)
gmx_configure_target(gmximport_map)
set_target_properties(gmximport_map PROPERTIES FOLDER mapbuild)

# OpenStreetMap roads and signs into a map's files
add_executable(gmximport gmximport.cpp osm.cpp roadrules.cpp signrules.cpp ${CMAKE_SOURCE_DIR}/src/gmx/world/atmosphere.cpp)
set_target_properties(gmximport PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" FOLDER mapbuild)
target_include_directories(gmximport PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party/hammer-retooled/public ${CMAKE_CURRENT_SOURCE_DIR}/../gmxcordonvmf)
target_link_libraries(gmximport PRIVATE gmximport_map mb_zstd miniz gmx_recipe)
target_compile_options(gmximport PRIVATE /permissive- /utf-8)
