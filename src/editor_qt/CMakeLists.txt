# The editor's window. logic/ has no Qt in it and is always built, for the tests
set(logicSources
	logic/areas.cpp
	logic/camera.cpp
	logic/commands.cpp
	logic/keys.cpp
	logic/menus.cpp
	logic/numbers.cpp
	logic/object_tree.cpp
	logic/pages.cpp
	logic/properties.cpp
	logic/sample.cpp
	logic/editor.cpp
	logic/editor_commands.cpp
	logic/store.cpp
	logic/theme.cpp
)
add_library(gmx_editor_logic STATIC ${logicSources})
target_link_libraries(gmx_editor_logic PUBLIC gmx_editor)
gmx_configure_target(gmx_editor_logic)
