# The editor's core: maps and what's done to them. Nothing of the window, the renderer or the game is in it
add_library(gmx_editor STATIC
	blocks.cpp
	bounds.cpp
	box_tree.cpp
	curve.cpp
	document.cpp
	edge_tools.cpp
	edit_mesh.cpp
	face_cuts.cpp
	face_tools.cpp
	fgd.cpp
	files.cpp
	game_files.cpp
	game_materials.cpp
	game_models.cpp
	game_places.cpp
	game_sounds.cpp
	height_picture.cpp
	heights.cpp
	id.cpp
	import_brush.cpp
	import_map.cpp
	import_shape.cpp
	import_text.cpp
	knife.cpp
	made.cpp
	map_file.cpp
	mapping.cpp
	mesh_bevel.cpp
	mesh_fill.cpp
	mesh_offsets.cpp
	mesh_parts.cpp
	mesh_surface.cpp
	mesh_tree.cpp
	object.cpp
	object_text.cpp
	ogg.cpp
	packing.cpp
	parallel.cpp
	pick.cpp
	region.cpp
	sculpt.cpp
	session.cpp
	shared_text.cpp
	spatial_index.cpp
	subdivide.cpp
	table.cpp
	terrain.cpp
	terrain_brush.cpp
	text.cpp
	unwrap.cpp
	../gmx/world/keyvalue_text.cpp
	../gmx/world/vmt.cpp
	../gmx/world/vtf.cpp
)
target_include_directories(gmx_editor PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_include_directories(gmx_editor SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/third_party/hammer-retooled/public ${GMX_ZSTD_DIR})
# zstd is in it
target_link_libraries(gmx_editor PUBLIC gmx_bsp PRIVATE miniz stb_vorbis)
gmx_configure_target(gmx_editor)
