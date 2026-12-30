set(VBSP_SOURCES
	boundbox.cpp brushbsp.cpp csg.cpp cubemap.cpp detail.cpp detailobjects.cpp disp_ivp.cpp disp_vbsp.cpp
	faces.cpp glfile.cpp gmx.cpp ivp.cpp leakfile.cpp manifest.cpp map.cpp materialpatch.cpp materialsub.cpp
	nodraw.cpp normals.cpp overlay.cpp portals.cpp prtfile.cpp staticprop.cpp textures.cpp tree.cpp
	vbsp.cpp worldvertextransitionfixup.cpp writebsp.cpp
	${MB_COMMON_SOURCES}
	${MB}/common/gmxbsplib.cpp
	${MB}/common/map_shared.cpp
	${MB}/common/mstristrip.cpp
	${MB}/common/physdll.cpp
	${MB}/common/polylib.cpp
	${MB}/common/scratchpad_helpers.cpp
	${MB}/common/utilmatlib.cpp
	${MB}/common/public/builddisp.cpp
	${MB}/common/public/chunkfile.cpp
	${MB}/common/public/disp_common.cpp
	${MB}/common/public/disp_powerinfo.cpp
	${MB}/common/public/map_utils.cpp
)
add_executable(vbsp ${VBSP_SOURCES})
mb_tool(vbsp)
target_compile_definitions(vbsp PRIVATE MACRO_MATHLIB EXENAME=vbsp)
target_link_libraries(vbsp PRIVATE mb_fgdlib mb_vtf mb_bitmap odbc32 odbccp32)
# Built as written: /fp:fast in MSVC 19.5x rewrites x*(1/y) as x/y, which moves vbsp off GMod's output
target_compile_options(vbsp PRIVATE /fp:precise)
target_compile_definitions(vbsp PRIVATE POLYLIB_NO_FLOAT_BRIDGE)

# The far LOD simplifier for gmxbsp, from GMX's own sources and in its C++ (gmxc_triangles.h)
set(GMX_SRC ${MB}/../../src)
add_library(gmxc_triangles STATIC
	gmxc_triangles.cpp
	${GMX_SRC}/gmx/partition/spatial_grid.cpp
	${GMX_SRC}/gmx/world/mesh_simplify.cpp
	${GMX_MESHOPT_DIR}/simplifier.cpp
	${GMX_MESHOPT_DIR}/allocator.cpp
	${GMX_SRC}/gmx/world/triangle_mesh.cpp
)
set_target_properties(gmxc_triangles PROPERTIES
	CXX_STANDARD 23
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
	MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
	FOLDER mapbuild
)
target_include_directories(gmxc_triangles PRIVATE ${GMX_SRC} ${GMX_MESHOPT_DIR})
target_compile_definitions(gmxc_triangles PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(gmxc_triangles PRIVATE /permissive- /utf-8 /Zc:__cplusplus)

# The editor's maps for gmxbsp, from the editor's own library and in its C++ (gmxc_map.h)
add_library(gmxc_map STATIC gmxc_map.cpp gmxc_convex.cpp)
target_include_directories(gmxc_map PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gmxc_map PUBLIC gmx_editor)
gmx_configure_target(gmxc_map)
set_target_properties(gmxc_map PROPERTIES FOLDER mapbuild)

add_library(mb_mimalloc STATIC ${GMX_MIMALLOC_DIR}/src/static.c)
set_target_properties(mb_mimalloc PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" FOLDER mapbuild)
target_include_directories(mb_mimalloc PUBLIC ${GMX_MIMALLOC_DIR}/include)
target_compile_definitions(mb_mimalloc PUBLIC MI_STATIC_LIB)
target_link_libraries(mb_mimalloc PUBLIC psapi shell32 user32 advapi32 bcrypt)

# vbsp's .vmf handling writing a GMX map (gmxc.cpp)
add_executable(gmxbsp ${VBSP_SOURCES} gmxc.cpp gmxc_heightmaps.cpp gmxc_buildings.cpp gmxc_curves.cpp gmxc_lights.cpp gmxc_liquids.cpp gmxc_source.cpp gmxc_surfaces.cpp gmxc_sweeps.cpp gmxc_new.cpp ${MB}/common/gmxmaplib.cpp)
mb_tool(gmxbsp)
target_compile_definitions(gmxbsp PRIVATE MACRO_MATHLIB EXENAME=gmxbsp GMXC NO_MEMOVERRIDE_NEW_DELETE)
target_link_libraries(gmxbsp PRIVATE mb_fgdlib mb_vtf mb_bitmap odbc32 odbccp32 gmxc_map gmxc_triangles gmx_recipe gmx_recipe_build gmx_liquid mb_zstd mb_mimalloc)
target_compile_options(gmxbsp PRIVATE /fp:precise)
# Hammer's .meshes files (hammer/hammermesh.h)
target_include_directories(gmxbsp PRIVATE ${CMAKE_SOURCE_DIR}/third_party/hammer-retooled/public)
target_compile_definitions(gmxbsp PRIVATE POLYLIB_NO_FLOAT_BRIDGE)
