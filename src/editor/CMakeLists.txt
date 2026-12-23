# The editor's core: maps and what's done to them. Nothing of the window, the renderer or the game is in it
add_library(gmx_editor STATIC
	document.cpp
	id.cpp
	object.cpp
	table.cpp
)
target_include_directories(gmx_editor PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_include_directories(gmx_editor SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/third_party/hammer-retooled/public ${GMX_ZSTD_DIR})
gmx_configure_target(gmx_editor)
