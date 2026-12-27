# The editor's window. logic/ has no Qt in it and is always built, for the tests
set(logicSources
	logic/areas.cpp
	logic/browse.cpp
	logic/brush_fields.cpp
	logic/camera.cpp
	logic/commands.cpp
	logic/content.cpp
	logic/edge_operations.cpp
	logic/edited_view.cpp
	logic/entity_info.cpp
	logic/face_operations.cpp
	logic/keys.cpp
	logic/fly.cpp
	logic/gizmo.cpp
	logic/make_block.cpp
	logic/make_clip.cpp
	logic/make_commands.cpp
	logic/make_entity.cpp
	logic/make_measure.cpp
	logic/make_meshes.cpp
	logic/make_paint.cpp
	logic/make_shapes.cpp
	logic/make_view.cpp
	logic/mapping_page.cpp
	logic/menus.cpp
	logic/motion.cpp
	logic/mesh_tool.cpp
	logic/navigate.cpp
	logic/numbers.cpp
	logic/object_tree.cpp
	logic/pages.cpp
	logic/pictures.cpp
	logic/poly_build.cpp
	logic/properties.cpp
	logic/proportional.cpp
	logic/sculpt_mode.cpp
	logic/sample.cpp
	logic/select.cpp
	logic/select_history.cpp
	logic/select_operations.cpp
	logic/select_parts.cpp
	logic/select_view.cpp
	logic/editor.cpp
	logic/editor_commands.cpp
	logic/editor_operations.cpp
	logic/knife_operations.cpp
	logic/live_heights.cpp
	logic/live_meshes.cpp
	logic/settings.cpp
	logic/sky_text.cpp
	logic/store.cpp
	logic/terrain_mode.cpp
	logic/texture_lock.cpp
	logic/theme.cpp
	logic/transform.cpp
	logic/transform_commands.cpp
	logic/transform_frame.cpp
	logic/typed_numbers.cpp
	logic/view_shapes.cpp
)
add_library(gmx_editor_logic STATIC ${logicSources})
target_link_libraries(gmx_editor_logic PUBLIC gmx_editor)
gmx_configure_target(gmx_editor_logic)

if(NOT GMX_BUILD_EDITOR)
	return()
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets GLOBAL)

# Inter, under the SIL Open Font License
include(FetchContent)
FetchContent_Declare(inter_font
	URL https://raw.githubusercontent.com/rsms/inter/v4.1/docs/font-files/InterVariable.ttf
	URL_HASH SHA256=4989b125924991b90d05b2d16e0e388c48f7d5bb8b30539bbf9c755278d0ccaf
	DOWNLOAD_NO_EXTRACT ON
)
FetchContent_Declare(inter_license
	URL https://raw.githubusercontent.com/rsms/inter/v4.1/LICENSE.txt
	URL_HASH SHA256=262481e844521b326f5ecd053e59b98c8b2da78c8ee1bdbb6e8174305e54935a
	DOWNLOAD_NO_EXTRACT ON
)
FetchContent_MakeAvailable(inter_font inter_license)

# Qt's libraries come with the C++ runtime as DLLs and everything else has it built in, so on Windows the window has
# the core built its way
if(WIN32)
	function(gmx_add_runtime_dll_copy target)
		get_target_property(sources ${target} SOURCES)
		get_target_property(folder ${target} SOURCE_DIR)
		get_target_property(libraries ${target} LINK_LIBRARIES)
		list(TRANSFORM sources PREPEND ${folder}/ REGEX "^[^:]*$")
		add_library(${target}_dll STATIC ${sources})
		foreach(kind INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS)
			foreach(scope "" INTERFACE_)
				get_target_property(value ${target} ${scope}${kind})
				if(value)
					set_property(TARGET ${target}_dll PROPERTY ${scope}${kind} "${value}")
				endif()
			endforeach()
		endforeach()
		get_target_property(system ${target} INTERFACE_SYSTEM_INCLUDE_DIRECTORIES)
		if(system)
			target_include_directories(${target}_dll SYSTEM PUBLIC ${system})
		endif()
		foreach(library IN LISTS libraries)
			if(TARGET ${library}_dll)
				target_link_libraries(${target}_dll PUBLIC ${library}_dll)
			endif()
		endforeach()
		set_target_properties(${target}_dll PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL" INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF)
	endfunction()
	gmx_add_runtime_dll_copy(miniz)
	gmx_add_runtime_dll_copy(stb_vorbis)
	gmx_add_runtime_dll_copy(gmx_bsp)
	gmx_add_runtime_dll_copy(gmx_editor)
	gmx_add_runtime_dll_copy(gmx_editor_logic)
	set(logic gmx_editor_logic_dll)
else()
	set(logic gmx_editor_logic)
endif()

# The core turns boxes with it
add_library(gmx_editor_math STATIC ../gmx/math/transform.cpp)
target_include_directories(gmx_editor_math PRIVATE ${PROJECT_SOURCE_DIR}/src)
gmx_configure_target(gmx_editor_math)

# Everything but main, for the program and its tests
add_library(gmx_editor_window STATIC
	application.cpp
	area_host.cpp
	browser.cpp
	browser_panel.cpp
	choice_list.cpp
	drag.cpp
	game_player.cpp
	game_views.cpp
	level_maker.cpp
	look.cpp
	object_panel.cpp
	panel.cpp
	preferences.cpp
	properties_panel.cpp
	property_view.cpp
	sound_player.cpp
	swatch.cpp
	view_panel.cpp
	widgets.cpp
	windows.cpp
)
target_link_libraries(gmx_editor_window PUBLIC ${logic} gmx_editor_math Qt6::Core Qt6::Gui Qt6::Widgets)
gmx_configure_target(gmx_editor_window)

add_executable(gmx_editor_qt main.cpp)
target_link_libraries(gmx_editor_qt PRIVATE gmx_editor_window)
gmx_configure_target(gmx_editor_qt)
set_target_properties(gmx_editor_qt PROPERTIES OUTPUT_NAME gmx_editor WIN32_EXECUTABLE TRUE)

set_target_properties(gmx_editor_math gmx_editor_window gmx_editor_qt PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL" INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF)

# Icons, themes, the font and GMX's entities, in the library
file(GLOB icons CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} icons/*.svg)
qt_add_resources(gmx_editor_window editor_fgd PREFIX /editor BASE ../hammer FILES ../hammer/gmx.fgd)
qt_add_resources(gmx_editor_window editor_looks PREFIX /editor FILES ${icons} themes/light.theme themes/dark.theme)
set_source_files_properties(${inter_font_SOURCE_DIR}/InterVariable.ttf PROPERTIES QT_RESOURCE_ALIAS InterVariable.ttf)
set_source_files_properties(${inter_license_SOURCE_DIR}/LICENSE.txt PROPERTIES QT_RESOURCE_ALIAS LICENSE.txt)
qt_add_resources(gmx_editor_window editor_font PREFIX /editor/fonts FILES ${inter_font_SOURCE_DIR}/InterVariable.ttf ${inter_license_SOURCE_DIR}/LICENSE.txt)

# The program with the Qt it needs beside it
if(WIN32)
	set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
	include(InstallRequiredSystemLibraries)
	# makes what the views show of a map that isn't compiled
	set(mapCompiler)
	set(mapCompilerTarget)
	if(GMX_BUILD_MAP_TOOLS)
		set(mapCompiler COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:gmxbsp> ${CMAKE_BINARY_DIR}/editor)
		set(mapCompilerTarget gmxbsp)
	endif()
	# windeployqt only knows the option when Qt has the module
	find_package(Qt6 QUIET OPTIONAL_COMPONENTS Svg)
	set(noSvg)
	if(TARGET Qt6::Svg)
		set(noSvg --no-svg)
	endif()
	add_custom_target(gmx_editor_folder
		COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/editor
		COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:gmx_editor_qt> ${CMAKE_BINARY_DIR}/editor
		COMMAND ${CMAKE_COMMAND} -E copy_if_different ${inter_license_SOURCE_DIR}/LICENSE.txt ${CMAKE_BINARY_DIR}/editor/Inter-LICENSE.txt
		COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${CMAKE_CURRENT_SOURCE_DIR}/licenses ${CMAKE_BINARY_DIR}/editor/licenses
		COMMAND Qt6::windeployqt --no-translations --no-compiler-runtime --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw ${noSvg} --no-network
			--skip-plugin-types imageformats,iconengines,generic,networkinformation,tls,styles ${CMAKE_BINARY_DIR}/editor/gmx_editor.exe
		# Windows has its own
		COMMAND ${CMAKE_COMMAND} -E rm -f ${CMAKE_BINARY_DIR}/editor/icuuc.dll
		COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} ${CMAKE_BINARY_DIR}/editor
		# what draws the views, with the game's shader API and shaders on Vulkan
		${mapCompiler}
		COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:gmx_editor_view> $<TARGET_FILE:gmx_shaderapi> $<TARGET_FILE:gmx_stdshader> ${GMX_SHADERC_DLL} ${CMAKE_BINARY_DIR}/editor
		DEPENDS gmx_editor_qt ${mapCompilerTarget} gmx_editor_view gmx_shaderapi gmx_stdshader
		VERBATIM
	)
endif()
