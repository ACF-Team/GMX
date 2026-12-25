include(FetchContent)

# The danielga fork runs on Linux and macOS too
FetchContent_Declare(
	minhook
	GIT_REPOSITORY https://github.com/danielga/minhook.git
	GIT_TAG e2a49551a5c8b372cb962720997dc5c43df6b4b9
	SOURCE_SUBDIR do-not-use-upstream-cmake
)
FetchContent_MakeAvailable(minhook)

add_library(minhook STATIC
	${minhook_SOURCE_DIR}/src/hook.c
	${minhook_SOURCE_DIR}/src/trampoline.c
	${minhook_SOURCE_DIR}/src/hde/hde64.c
)
# The fork's Linux buffer.c gives up when both addresses it asks mmap for are taken: GMX's looks for a free page
if(WIN32)
	target_sources(minhook PRIVATE ${minhook_SOURCE_DIR}/src/buffer.c)
else()
	target_sources(minhook PRIVATE ${PROJECT_SOURCE_DIR}/src/gmx/hooking/linux/minhook_buffer.c)
endif()
target_include_directories(minhook PUBLIC ${minhook_SOURCE_DIR}/include)

# Hammer's extension interface, a copy of hammer-retooled's public/hammer/ihammerextension.h
add_library(hammer_extension_interface INTERFACE)
target_include_directories(hammer_extension_interface INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/hammer-retooled/public)
target_include_directories(minhook PRIVATE ${minhook_SOURCE_DIR}/src ${minhook_SOURCE_DIR}/src/hde)

# Mesh simplification for the map tools' LOD. Its sources are built into each target that uses it
FetchContent_Declare(
	meshoptimizer
	GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
	GIT_TAG 6daea4695c48338363b08022d2fb15deaef6ac09
	SOURCE_SUBDIR do-not-use-upstream-cmake
)
FetchContent_MakeAvailable(meshoptimizer)
set(GMX_MESHOPT_DIR ${meshoptimizer_SOURCE_DIR}/src PARENT_SCOPE)

# Zstandard, which GMX map lumps are packed with. Its sources are built into each target that reads or writes maps
FetchContent_Declare(
	zstd
	GIT_REPOSITORY https://github.com/facebook/zstd.git
	GIT_TAG 794ea1b0afca0f020f4e57b6732332231fb23c70
	SOURCE_SUBDIR do-not-use-upstream-cmake
)
FetchContent_MakeAvailable(zstd)
file(GLOB GMX_ZSTD_SOURCES ${zstd_SOURCE_DIR}/lib/common/*.c ${zstd_SOURCE_DIR}/lib/compress/*.c ${zstd_SOURCE_DIR}/lib/decompress/*.c)
set(GMX_ZSTD_SOURCES ${GMX_ZSTD_SOURCES} PARENT_SCOPE)
set(GMX_ZSTD_DIR ${zstd_SOURCE_DIR}/lib PARENT_SCOPE)

# gmxbsp's new and delete. Its one source file includes the rest
FetchContent_Declare(
	mimalloc
	GIT_REPOSITORY https://github.com/microsoft/mimalloc.git
	GIT_TAG 20b6189728baa066d555ab39982275c861b27994
	SOURCE_SUBDIR do-not-use-upstream-cmake
)
FetchContent_MakeAvailable(mimalloc)
set(GMX_MIMALLOC_DIR ${mimalloc_SOURCE_DIR} PARENT_SCOPE)

# Shapes joined, cut and rounded, for recipes (src/recipe)
FetchContent_Declare(
	clipper2
	GIT_REPOSITORY https://github.com/AngusJohnson/Clipper2.git
	GIT_TAG 21ebba05db8894f0c7217ad35ea518080f324946
	SOURCE_SUBDIR do-not-use-upstream-cmake
)
FetchContent_MakeAvailable(clipper2)
set(clipper2Dir ${clipper2_SOURCE_DIR}/CPP/Clipper2Lib)
add_library(clipper2 STATIC
	${clipper2Dir}/src/clipper.engine.cpp
	${clipper2Dir}/src/clipper.offset.cpp
	${clipper2Dir}/src/clipper.rectclip.cpp
	${clipper2Dir}/src/clipper.triangulation.cpp
)
target_include_directories(clipper2 SYSTEM PUBLIC ${clipper2Dir}/include)
if(MSVC)
	target_compile_options(clipper2 PRIVATE /w /EHsc)
else()
	target_compile_options(clipper2 PRIVATE -w -ffp-contract=off)
endif()

# The Lua recipes run in, GMX's own. It builds itself in its source folder
# LUAJIT_ENABLE_CHECKHOOK: a hook another thread sets stops compiled loops too
FetchContent_Declare(
	luajit
	GIT_REPOSITORY https://github.com/LuaJIT/LuaJIT.git
	GIT_TAG b82d612fe6d4d9901e63cb9fb9d7ddd201b03180
	SOURCE_SUBDIR do-not-use-upstream-cmake
)
FetchContent_MakeAvailable(luajit)
set(luajitSource ${luajit_SOURCE_DIR}/src)
if(WIN32)
	set(luajitLibrary ${luajitSource}/lua51.lib)
	add_custom_command(OUTPUT ${luajitLibrary}
		COMMAND ${CMAKE_COMMAND} -E env --unset=NoDefaultCurrentDirectoryInExePath CL=/DLUAJIT_ENABLE_CHECKHOOK
			cmd /c msvcbuild.bat amalg static
		WORKING_DIRECTORY ${luajitSource}
		COMMENT "Building LuaJIT"
		VERBATIM
	)
else()
	set(luajitLibrary ${luajitSource}/libluajit.a)
	add_custom_command(OUTPUT ${luajitLibrary}
		COMMAND make amalg BUILDMODE=static CC=${CMAKE_C_COMPILER} XCFLAGS=-DLUAJIT_ENABLE_CHECKHOOK "CFLAGS=-fPIC -fvisibility=hidden"
		WORKING_DIRECTORY ${luajitSource}
		COMMENT "Building LuaJIT"
		VERBATIM
	)
endif()
add_custom_target(luajit_build DEPENDS ${luajitLibrary})
add_library(luajit INTERFACE)
add_dependencies(luajit luajit_build)
target_include_directories(luajit SYSTEM INTERFACE ${luajitSource})
target_link_libraries(luajit INTERFACE ${luajitLibrary})
if(WIN32)
	target_link_options(luajit INTERFACE $<$<CONFIG:Debug>:/NODEFAULTLIB:libcmt>)
else()
	target_link_libraries(luajit INTERFACE m dl)
endif()

# Zip reading for the updater
FetchContent_Declare(
	miniz
	GIT_REPOSITORY https://github.com/richgel999/miniz.git
	GIT_TAG 293d4db1b7d0ffee9756d035b9ac6f7431ef8492
	SOURCE_SUBDIR do-not-use-upstream-cmake
)
FetchContent_MakeAvailable(miniz)
add_library(miniz STATIC
	${miniz_SOURCE_DIR}/miniz.c
	${miniz_SOURCE_DIR}/miniz_tdef.c
	${miniz_SOURCE_DIR}/miniz_tinfl.c
	${miniz_SOURCE_DIR}/miniz_zip.c
)
# miniz's own CMake writes miniz_export.h; it's static here
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/miniz_export/miniz_export.h "#pragma once\n#define MINIZ_EXPORT\n")
target_include_directories(miniz PUBLIC ${miniz_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/miniz_export)
target_compile_definitions(miniz PUBLIC MINIZ_NO_ZLIB_COMPATIBLE_NAMES)

# Ogg Vorbis sounds for the editor. Public domain or MIT, as it says at its end
FetchContent_Declare(stb_vorbis
	URL https://raw.githubusercontent.com/nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7/stb_vorbis.c
	URL_HASH SHA256=97a8febc738e6a29fafc8d8bc557c7f17ad3db7ba6544485f59395cc6008b764
	DOWNLOAD_NO_EXTRACT ON
)
FetchContent_MakeAvailable(stb_vorbis)
add_library(stb_vorbis STATIC ${stb_vorbis_SOURCE_DIR}/stb_vorbis.c)
target_include_directories(stb_vorbis PUBLIC ${stb_vorbis_SOURCE_DIR})
target_compile_definitions(stb_vorbis PUBLIC STB_VORBIS_NO_STDIO STB_VORBIS_NO_PUSHDATA_API)
if(MSVC)
	target_compile_options(stb_vorbis PRIVATE /w)
else()
	target_compile_options(stb_vorbis PRIVATE -w)
endif()

# The updater's window. Its sources are built here with the backend this platform has: GDI on Windows, X11 on Linux,
# loaded at runtime so the updater still runs where there's no X
FetchContent_Declare(
	milsko
	GIT_REPOSITORY https://github.com/pyrite-dev/milsko.git
	GIT_TAG 9742f4f89616755cc03439148656d02859787205
	SOURCE_SUBDIR do-not-use-upstream-cmake
)
FetchContent_MakeAvailable(milsko)
file(GLOB GMX_MILSKO_SOURCES
	${milsko_SOURCE_DIR}/external/libz/src/*.c
	${milsko_SOURCE_DIR}/src/*.c
	${milsko_SOURCE_DIR}/src/cursor/*.c
	${milsko_SOURCE_DIR}/src/icon/*.c
	${milsko_SOURCE_DIR}/src/widget/*.c
	${milsko_SOURCE_DIR}/src/text/*.c
	${milsko_SOURCE_DIR}/src/text/font/*.c
	${milsko_SOURCE_DIR}/src/dialog/*.c
	${milsko_SOURCE_DIR}/src/abstract/*.c
	${milsko_SOURCE_DIR}/external/*.c
)
list(REMOVE_ITEM GMX_MILSKO_SOURCES ${milsko_SOURCE_DIR}/external/stb_truetype.c)
add_library(milsko STATIC ${GMX_MILSKO_SOURCES})
target_include_directories(milsko PUBLIC ${milsko_SOURCE_DIR}/include)
target_include_directories(milsko PRIVATE ${milsko_SOURCE_DIR}/external/libz/include)
# linked in statically, so its declarations are the library's own on both sides
target_compile_definitions(milsko PUBLIC _MILSKO _MILSKO_BUILD)
target_compile_definitions(milsko PRIVATE USE_STB_IMAGE)
if(WIN32)
	target_sources(milsko PRIVATE ${milsko_SOURCE_DIR}/src/backend/gdi.c)
	target_compile_definitions(milsko PUBLIC USE_GDI PRIVATE USE_GDI_TEXT)
	target_link_libraries(milsko PUBLIC gdi32 ole32 uuid user32 comdlg32 shell32)
	if(MSVC)
		target_compile_options(milsko PRIVATE /w)
	endif()
else()
	# libX11.so only comes with X11's development package, libX11.so.6 is the one everyone has
	file(READ ${milsko_SOURCE_DIR}/src/backend/x11.c milskoX11)
	string(FIND "${milskoX11}" "\"libX11.so\"" milskoX11Name)
	if(milskoX11Name EQUAL -1)
		message(FATAL_ERROR "Milsko's x11.c doesn't load libX11.so")
	endif()
	string(REPLACE "\"libX11.so\"" "\"libX11.so.6\"" milskoX11 "${milskoX11}")
	file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/milsko/x11.c "${milskoX11}")
	target_sources(milsko PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/milsko/x11.c)
	# x11.c includes files by their path from its own folder
	target_include_directories(milsko PRIVATE ${milsko_SOURCE_DIR}/src/backend)
	target_compile_definitions(milsko PRIVATE USE_X11)
	target_link_libraries(milsko PUBLIC dl m)
	target_compile_options(milsko PRIVATE -w)
endif()

if(GMX_BUILD_TESTS OR WIN32)
	add_subdirectory(sourcesdk)
	set(GMX_SOURCESDK_DIR ${GMX_SOURCESDK_DIR} PARENT_SCOPE)
endif()

if(WIN32)
	# Video memory for the Vulkan shader API
	FetchContent_Declare(
		vma
		GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
		GIT_TAG 009ecd192c1289c7529bff248a16cfe896254816
		SOURCE_SUBDIR do-not-use-upstream-cmake
	)
	FetchContent_MakeAvailable(vma)
	set(GMX_VMA_DIR ${vma_SOURCE_DIR}/include PARENT_SCOPE)

	# The shader API reads bzip2-packed shader files
	FetchContent_Declare(
		bzip2
		GIT_REPOSITORY https://github.com/Source-Authors/bzip2.git
		GIT_TAG 7192ccca7e72096cad232c323efdd9b3c357151f
		SOURCE_SUBDIR do-not-use-upstream-cmake
	)
	FetchContent_MakeAvailable(bzip2)
	add_library(bz2 STATIC
		${bzip2_SOURCE_DIR}/blocksort.c
		${bzip2_SOURCE_DIR}/bzlib.c
		${bzip2_SOURCE_DIR}/compress.c
		${bzip2_SOURCE_DIR}/crctable.c
		${bzip2_SOURCE_DIR}/decompress.c
		${bzip2_SOURCE_DIR}/huffman.c
		${bzip2_SOURCE_DIR}/randtable.c
	)
	target_include_directories(bz2 PUBLIC ${bzip2_SOURCE_DIR})
	target_compile_options(bz2 PRIVATE /w)
endif()
