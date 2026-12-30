# libFuzzer targets for what GMX reads from what it's handed: maps, the textures, materials, models and detail.vbsp in
# them, the handshake's packets, positions a server sends, recipes' scripts, the updater's files and releases, and
# the VMFs, FGDs and sounds the editor reads. Each takes a corpus folder: fuzz_gmxmap.exe corpus -max_len=1000000
# fuzz_positions fuzzes against the GMX map GMX_FUZZ_MAP names

set(GMX_SOURCE ${PROJECT_SOURCE_DIR}/src)
add_library(gmx_fuzz_readers STATIC
	${GMX_SOURCE}/gmx/log.cpp
	${GMX_SOURCE}/gmx/level/level.cpp
	${GMX_SOURCE}/gmx/level/level_trace.cpp
	${GMX_SOURCE}/gmx/level/recipes.cpp
	${GMX_SOURCE}/gmx/level/sweeps.cpp
	${GMX_SOURCE}/gmx/partition/spatial_grid.cpp
	${GMX_SOURCE}/gmx/platform/windows/process.cpp
	${GMX_SOURCE}/gmx/world/keyvalue_text.cpp
	${GMX_SOURCE}/gmx/world/lamp_light.cpp
	${GMX_SOURCE}/gmx/world/pakfile.cpp
	${GMX_SOURCE}/gmx/world/studio_model.cpp
	${GMX_SOURCE}/gmx/world/vmt.cpp
	${GMX_SOURCE}/gmx/world/vtf.cpp
)
target_include_directories(gmx_fuzz_readers PUBLIC ${GMX_SOURCE})
target_link_libraries(gmx_fuzz_readers PUBLIC gmx_bsp gmx_recipe_build gmx_liquid)
gmx_configure_target(gmx_fuzz_readers)

function(gmx_fuzz_target name source)
	add_executable(${name} ${source})
	target_link_libraries(${name} PRIVATE gmx_fuzz_readers ${ARGN})
	target_compile_options(${name} PRIVATE /fsanitize=fuzzer)
	gmx_configure_target(${name})
endfunction()

gmx_fuzz_target(fuzz_gmxmap gmxmap_fuzz.cpp)
gmx_fuzz_target(fuzz_gmxbsp gmxbsp_fuzz.cpp)
gmx_fuzz_target(fuzz_pakfile pakfile_fuzz.cpp)
gmx_fuzz_target(fuzz_vtf vtf_fuzz.cpp)
gmx_fuzz_target(fuzz_vmt vmt_fuzz.cpp)
gmx_fuzz_target(fuzz_studio_model studio_model_fuzz.cpp)
gmx_fuzz_target(fuzz_keyvalue_tree keyvalue_tree_fuzz.cpp)
gmx_fuzz_target(fuzz_handshake handshake_fuzz.cpp)
gmx_fuzz_target(fuzz_positions positions_fuzz.cpp)
gmx_fuzz_target(fuzz_update update_fuzz.cpp gmx_update)
gmx_fuzz_target(fuzz_editor_import editor_import_fuzz.cpp gmx_editor)
gmx_fuzz_target(fuzz_fgd fgd_fuzz.cpp gmx_editor)
gmx_fuzz_target(fuzz_ogg ogg_fuzz.cpp gmx_editor)
foreach(name script roads shapes build lumps)
	gmx_fuzz_target(fuzz_recipe_${name} recipe_${name}_fuzz.cpp gmx_recipe gmx_recipe_build)
	target_include_directories(fuzz_recipe_${name} PRIVATE ${PROJECT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/tools/mapbuild/gmxcordonvmf)
endforeach()

add_custom_target(gmx_fuzz DEPENDS fuzz_gmxmap fuzz_gmxbsp fuzz_pakfile fuzz_vtf fuzz_vmt fuzz_studio_model fuzz_keyvalue_tree
	fuzz_handshake fuzz_positions fuzz_update fuzz_editor_import fuzz_fgd fuzz_ogg fuzz_recipe_script fuzz_recipe_roads fuzz_recipe_shapes fuzz_recipe_build
	fuzz_recipe_lumps)
