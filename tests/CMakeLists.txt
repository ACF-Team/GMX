include(FetchContent)

set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
	googletest
	URL https://github.com/google/googletest/releases/download/v1.17.0/googletest-1.17.0.tar.gz
)
FetchContent_MakeAvailable(googletest)

# Kept apart so SDK headers and their macros never meet GMX or gtest code
add_library(sdk_reference STATIC math/sdk_reference.cpp)
target_link_libraries(sdk_reference PUBLIC sdk_mathlib)
target_include_directories(sdk_reference PRIVATE ${PROJECT_SOURCE_DIR}/src)

add_executable(gmx_tests
	detour_tests.cpp
	patch_registry_tests.cpp
	signature_tests.cpp
	site_tests.cpp
	level/level_light_tests.cpp
	level/cell_grid_tests.cpp
	engine/ear_checks_tests.cpp
	engine/trace_memo_tests.cpp
	level/level_trace_tests.cpp
	level/liquid_map_tests.cpp
	level/plant_index_tests.cpp
	level/trace_reference_tests.cpp
	level/surface_patches_tests.cpp
	lua/addon_fixes_tests.cpp
	mapbuild/gmxbsp_layout_tests.cpp
	mapbuild/gmxc_map_tests.cpp
	mapbuild/gmxmap_tests.cpp
	mapbuild/gmxrecipes_tests.cpp
	mapbuild/gmxfoliage_tests.cpp
	mapbuild/gmxlights_tests.cpp
	mapbuild/gmxsweep_tests.cpp
	math/agreement_tests.cpp
	math/convention_tests.cpp
	math/precision_tests.cpp
	mirror/mirror_tests.cpp
	partition/spatial_grid_tests.cpp
	recipe/building_tests.cpp
	recipe/recipe_tests.cpp
	recipe/stop_tests.cpp
	recipe/surface_tests.cpp
	recipe/liquid_tests.cpp
	update/update_fuzz_tests.cpp
	update/update_tests.cpp
	server/lua_json_tests.cpp
	vphysics/broadphase_tests.cpp
	vphysics/collide_maker_tests.cpp
	vphysics/constraint_frames_tests.cpp
	vphysics/fast_impact_tests.cpp
	vphysics/placement_cells_tests.cpp
	vphysics/speedup_tests.cpp
	shaderapi/quality_tests.cpp
	${PROJECT_SOURCE_DIR}/src/shaderapi/quality.cpp
	shaderapi/refresh_rate_tests.cpp
	shaderapi/water_places_tests.cpp
	${PROJECT_SOURCE_DIR}/src/shaderapi/waterplaces.cpp
	shaderapi/water_text_tests.cpp
	${PROJECT_SOURCE_DIR}/src/shaderapi/watertext.cpp
	shaderapi/ground_noise_tests.cpp
	${PROJECT_SOURCE_DIR}/src/shaderapi/groundnoise.cpp
	shaderapi/spirv_kills_tests.cpp
	${PROJECT_SOURCE_DIR}/src/shaderapi/spirvkills.cpp
	liquid/area_tests.cpp
	liquid/join_tests.cpp
	liquid/river_tests.cpp
	liquid/surface_tests.cpp
	world/air_light_tests.cpp
	world/atmosphere_tests.cpp
	level/glow_walls_tests.cpp
	world/glow_tests.cpp
	world/ground_look_tests.cpp
	world/heavens_tests.cpp
	world/land_bend_tests.cpp
	world/keyvalue_text_tests.cpp
	world/lamp_light_tests.cpp
	world/mesh_simplify_tests.cpp
	world/model_lighting_tests.cpp
	world/pakfile_tests.cpp
	world/prop_files_tests.cpp
	world/sky_light_tests.cpp
	world/sun_path_tests.cpp
	world/triangle_mesh_tests.cpp
	world/sky_cube_tests.cpp
	world/map_water_tests.cpp
	world/vmt_tests.cpp
	world/vtf_tests.cpp
)

if(WIN32)
	target_sources(gmx_tests PRIVATE
		mirror/divergence_monitor_tests.cpp
		platform/windows/module_tests.cpp
		platform/windows/module_watcher_tests.cpp
		platform/windows/rtti_tests.cpp
		platform/windows/watchpoint_tests.cpp
		client/client_binary_tests.cpp
		client/world_objects_tests.cpp
		engine/partition_binary_tests.cpp
		lua/air_library_tests.cpp
		lua/light_proxy_tests.cpp
		lua/light_sensor_tests.cpp
		lua/liquid_entities_tests.cpp
		lua/editor_play_tests.cpp
		lua/userdata_binary_tests.cpp
		lua/vector_library_tests.cpp
		server/server_binary_tests.cpp
		vphysics/level_physics_tests.cpp
		vphysics/level_physics_workers_tests.cpp
		vphysics/liquid_fluids_tests.cpp
		vphysics/polysoup_tests.cpp
		vphysics/vphysics_binary_tests.cpp
	)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	target_sources(gmx_tests PRIVATE platform/linux/elf_image_tests.cpp)
endif()

# Tests that read the game's binaries skip themselves when they aren't there
if(WIN32)
	set(GMX_GAME_BIN win64)
else()
	set(GMX_GAME_BIN linux64)
endif()
set(GMX_GAME_BIN_DIR "${GMX_DEDICATED_DIR}/bin/${GMX_GAME_BIN}" CACHE PATH "Game bin folder the binary tests read")
target_compile_definitions(gmx_tests PRIVATE GMX_GAME_BIN_DIR="${GMX_GAME_BIN_DIR}")
target_compile_definitions(gmx_tests PRIVATE GMX_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set(GMX_CLIENT_GAME_BIN_DIR "${GMX_CLIENT_DIR}/garrysmod/bin/win64" CACHE PATH "Client game bin folder the binary tests read")
target_compile_definitions(gmx_tests PRIVATE GMX_CLIENT_GAME_BIN_DIR="${GMX_CLIENT_GAME_BIN_DIR}")

target_include_directories(gmx_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gmx_tests PRIVATE gmx gmx_bsp gmx_editor gmx_recipe gmx_update luajit miniz sdk_reference GTest::gtest_main)
# the map tools' simplifier, which gmx.dll doesn't have
target_sources(gmx_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/gmx/world/mesh_simplify.cpp ${GMX_MESHOPT_DIR}/simplifier.cpp ${GMX_MESHOPT_DIR}/allocator.cpp)
target_include_directories(gmx_tests PRIVATE ${GMX_MESHOPT_DIR})
# gmxbsp's reading of the editor's maps
target_sources(gmx_tests PRIVATE ${PROJECT_SOURCE_DIR}/tools/mapbuild/vbsp/gmxc_map.cpp ${PROJECT_SOURCE_DIR}/tools/mapbuild/vbsp/gmxc_convex.cpp ${PROJECT_SOURCE_DIR}/tools/mapbuild/vbsp/gmxc_lights.cpp)
target_include_directories(gmx_tests PRIVATE ${PROJECT_SOURCE_DIR}/tools/mapbuild/vbsp)
# the mesh file the map tools share with the editor
target_include_directories(gmx_tests SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/hammer-retooled/public ${GMX_ZSTD_DIR})
# the vector hammer/curvegeometry.h works in
target_include_directories(gmx_tests PRIVATE ${PROJECT_SOURCE_DIR}/tools/mapbuild/gmxcordonvmf)
gmx_configure_target(gmx_tests)
# GCC says it of every EXPECT in an if without braces
target_compile_options(gmx_tests PRIVATE $<$<CXX_COMPILER_ID:GNU>:-Wno-dangling-else>)

# Something for the module watcher to see get loaded
add_library(gmx_test_module SHARED fixtures/test_module.cpp)
add_dependencies(gmx_tests gmx_test_module)
target_compile_definitions(gmx_tests PRIVATE GMX_TEST_MODULE_PATH="$<TARGET_FILE:gmx_test_module>")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_library(gmx_test_holes_module SHARED fixtures/holes_module.cpp)
	target_link_options(gmx_test_holes_module PRIVATE LINKER:-z,max-page-size=0x200000 LINKER:-z,noseparate-code)
	add_dependencies(gmx_tests gmx_test_holes_module)
	target_compile_definitions(gmx_tests PRIVATE GMX_TEST_HOLES_MODULE_PATH="$<TARGET_FILE:gmx_test_holes_module>")
endif()

include(GoogleTest)
gtest_discover_tests(gmx_tests)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_test(NAME ServerExports COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DFILE=$<TARGET_FILE:ghostinj>
		-P ${CMAKE_CURRENT_SOURCE_DIR}/platform/linux/exports_test.cmake)
endif()

# The editor, without the rest of GMX
add_executable(gmx_editor_tests
	${PROJECT_SOURCE_DIR}/src/gmx/math/transform.cpp
	${PROJECT_SOURCE_DIR}/src/gmx/world/atmosphere.cpp
	${PROJECT_SOURCE_DIR}/src/gmx/world/heavens.cpp
	editor/content_tests.cpp
	editor/document_tests.cpp
	editor/edge_operations_tests.cpp
	editor/edge_tools_tests.cpp
	editor/edit_mesh_tests.cpp
	editor/bevel_tests.cpp
	editor/editor_speed_tests.cpp
	editor/face_operation_tests.cpp
	editor/face_tools_tests.cpp
	editor/fill_tests.cpp
	editor/fuzz_tests.cpp
	editor/import_tests.cpp
	editor/made_tests.cpp
	editor/make_tests.cpp
	editor/map_file_tests.cpp
	editor/mapping_tests.cpp
	editor/mesh_tree_tests.cpp
	editor/operation_tests.cpp
	editor/packing_tests.cpp
	editor/sculpt_mode_tests.cpp
	editor/sculpt_tests.cpp
	editor/select_tests.cpp
	editor/session_tests.cpp
	editor/shared_text_tests.cpp
	editor/sky_text_tests.cpp
	editor/spatial_index_tests.cpp
	editor/spatial_speed_tests.cpp
	editor/subdivide_tests.cpp
	editor/terrain_mode_tests.cpp
	editor/terrain_tests.cpp
	editor/text_tests.cpp
	editor/transform_tests.cpp
	editor/window_logic_tests.cpp
)
target_compile_definitions(gmx_editor_tests PRIVATE GMX_EDITOR_THEMES_DIR="${PROJECT_SOURCE_DIR}/src/editor_qt/themes"
	GMX_EDITOR_FILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/editor/files")
target_link_libraries(gmx_editor_tests PRIVATE gmx_editor_logic GTest::gtest_main)
gmx_configure_target(gmx_editor_tests)
target_compile_options(gmx_editor_tests PRIVATE $<$<CXX_COMPILER_ID:GNU>:-Wno-dangling-else>)
gtest_discover_tests(gmx_editor_tests DISCOVERY_TIMEOUT 60)

# The editor's window, on its own: Qt has another C++ runtime than gtest here
if(GMX_BUILD_EDITOR)
	find_package(Qt6 REQUIRED COMPONENTS Gui OPTIONAL_COMPONENTS GuiPrivate)
	add_executable(gmx_editor_window_tests editor/window_tests.cpp editor/window_fuzz.cpp)
	target_link_libraries(gmx_editor_window_tests PRIVATE gmx_editor_window Qt6::GuiPrivate)
	gmx_configure_target(gmx_editor_window_tests)
	set_target_properties(gmx_editor_window_tests PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL" INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF)
	add_test(NAME EditorWindow COMMAND gmx_editor_window_tests)
	add_test(NAME EditorWindowFuzz COMMAND gmx_editor_window_tests -fuzz)
	set_tests_properties(EditorWindow EditorWindowFuzz PROPERTIES TIMEOUT 300 ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endif()

# With gmx_draw alone, which has to link without the game's half of GMX
if(WIN32)
	add_executable(gmx_draw_tests client/entity_lists_tests.cpp client/exposure_tests.cpp client/level_view_tests.cpp client/light_switches_tests.cpp client/near_lamps_tests.cpp client/sun_cascades_tests.cpp)
	target_link_libraries(gmx_draw_tests PRIVATE gmx_draw GTest::gtest_main)
	target_include_directories(gmx_draw_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
	gmx_configure_target(gmx_draw_tests)
	gtest_discover_tests(gmx_draw_tests)
endif()
