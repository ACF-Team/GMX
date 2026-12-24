# gmx_editor_view.dll: the editor's views on the game's material system. The editor loads it once it knows where the game is

# On the Source SDK's headers, apart from GMX's own
add_library(gmx_editor_materials STATIC materials.cpp)
target_link_libraries(gmx_editor_materials PRIVATE shaderapi_tier2 shaderapi_tier1 shaderapi_mathlib)
set_target_properties(gmx_editor_materials PROPERTIES CXX_STANDARD 17 INTERPROCEDURAL_OPTIMIZATION OFF)

# Where the game has its files is the editor's
add_library(gmx_editor_view SHARED view.cpp ../editor/files.cpp ../editor/game_places.cpp)
target_link_libraries(gmx_editor_view PRIVATE gmx_draw gmx_editor_materials)
target_include_directories(gmx_editor_view PRIVATE ${PROJECT_SOURCE_DIR}/src)
gmx_configure_target(gmx_editor_view)
set_target_properties(gmx_editor_view PROPERTIES PREFIX "")
