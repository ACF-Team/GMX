# Recipes: Lua that makes things of curves, meshes and points. The scripts in lua/ are built into the library
set(embedded ${CMAKE_CURRENT_BINARY_DIR}/generated/recipe/embedded.h)
set(scripts core decide junctions merges crossings build building surface panel liquid)
set(scriptFiles)
foreach(script IN LISTS scripts)
	list(APPEND scriptFiles ${CMAKE_CURRENT_SOURCE_DIR}/lua/${script}.lua)
endforeach()
add_custom_command(OUTPUT ${embedded}
	COMMAND ${CMAKE_COMMAND} "-DOUT=${embedded}" "-DFILES=${scriptFiles}" -DNAMESPACE=gmx::recipe::embedded -P ${PROJECT_SOURCE_DIR}/cmake/Embed.cmake
	DEPENDS ${scriptFiles} ${PROJECT_SOURCE_DIR}/cmake/Embed.cmake
	VERBATIM
)

# What both halves of recipes run on, and the recipes GMX comes with
add_library(gmx_recipe_core STATIC
	builtin.cpp
	in_hook.c
	kit.cpp
	list.cpp
	state.cpp
	stop.cpp
	${embedded}
)
target_include_directories(gmx_recipe_core PUBLIC ${PROJECT_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_include_directories(gmx_recipe_core SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/tools/mapbuild/common ${GMX_ZSTD_DIR})
target_link_libraries(gmx_recipe_core PRIVATE luajit)
if(NOT WIN32)
	target_link_libraries(gmx_recipe_core PUBLIC pthread)
endif()
# lists end where nothing can be read: LuaJIT's own code isn't under AddressSanitizer
if(GMX_FUZZ)
	target_compile_definitions(gmx_recipe_core PRIVATE GMX_RECIPE_GUARDED)
endif()
gmx_configure_target(gmx_recipe_core)

# The half that decides, for tools
# The dvector.h hammer/curvegeometry.h asks for. gmxbsp has its own with the same layout
set(GMX_VECTOR_DIR ${PROJECT_SOURCE_DIR}/tools/mapbuild/gmxcordonvmf)
add_library(gmx_recipe STATIC
	curves.cpp
	list_steps.cpp
	road_steps.cpp
	sandbox.cpp
	shape_steps.cpp
	squares.cpp
	steps.cpp
	triangles.cpp
)
target_include_directories(gmx_recipe PRIVATE ${GMX_VECTOR_DIR})
target_include_directories(gmx_recipe SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/third_party/hammer-retooled/public ${GMX_ZSTD_DIR})
target_link_libraries(gmx_recipe PUBLIC gmx_recipe_core clipper2 PRIVATE luajit)
gmx_configure_target(gmx_recipe)

# The half that builds, for the game
add_library(gmx_recipe_build STATIC
	build.cpp
	build_steps.cpp
)
target_link_libraries(gmx_recipe_build PUBLIC gmx_recipe_core PRIVATE luajit)
gmx_configure_target(gmx_recipe_build)
