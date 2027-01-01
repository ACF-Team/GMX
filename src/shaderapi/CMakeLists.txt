# gmx_shaderapi.dll: the game's shader API on Vulkan 1.3, which GMX hands the material system in place of shaderapidx9.
# Valve's shaderapidx9 with Garry's Mod's changes, its D3D9 calls carried out by vkdevice. Built as Valve builds it:
# C++17, the static CRT, against the game's tier0 and vstdlib
find_package(Vulkan REQUIRED)

set(SDK ${GMX_SOURCESDK_DIR})

add_library(shaderapi_sdk INTERFACE)
target_include_directories(shaderapi_sdk SYSTEM INTERFACE
	${SDK}/public
	${SDK}/public/tier0
	${SDK}/public/tier1
	${SDK}/public/mathlib
	${SDK}/common)
target_compile_definitions(shaderapi_sdk INTERFACE
	WIN32 _WIN32 _WINDOWS COMPILER_MSVC COMPILER_MSVC64 PLATFORM_64BITS WIN64 _WIN64
	RAD_TELEMETRY_DISABLED NO_STEAM BUILD_GMOD
	_DLL_EXT=.dll
	_CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE _ALLOW_RUNTIME_LIBRARY_MISMATCH _ALLOW_ITERATOR_DEBUG_LEVEL_MISMATCH
	$<$<CONFIG:Debug>:DEBUG _DEBUG>
	$<$<NOT:$<CONFIG:Debug>>:NDEBUG>)
target_compile_options(shaderapi_sdk INTERFACE
	/MP /permissive- /Zc:__cplusplus /utf-8 /W3 /wd4324 /wd4996 /wd4005 /GR /EHsc /fp:fast)
target_link_libraries(shaderapi_sdk INTERFACE ${SDK}/lib/public/x64/tier0.lib ${SDK}/lib/public/x64/vstdlib.lib)

file(GLOB SHADERAPI_LZMA_SOURCES ${SDK}/utils/lzma/C/*.c)
add_library(shaderapi_lzma STATIC ${SHADERAPI_LZMA_SOURCES})
target_compile_definitions(shaderapi_lzma PRIVATE _7ZIP_ST)
target_include_directories(shaderapi_lzma PUBLIC ${SDK}/utils/lzma/C)

add_library(shaderapi_tier1 STATIC
	${SDK}/tier1/bitbuf.cpp
	${SDK}/tier1/byteswap.cpp
	${SDK}/tier1/characterset.cpp
	${SDK}/tier1/checksum_crc.cpp
	${SDK}/tier1/checksum_md5.cpp
	${SDK}/tier1/checksum_sha1.cpp
	${SDK}/tier1/commandbuffer.cpp
	${SDK}/tier1/convar.cpp
	${SDK}/tier1/datamanager.cpp
	${SDK}/tier1/diff.cpp
	${SDK}/tier1/generichash.cpp
	${SDK}/tier1/ilocalize.cpp
	${SDK}/tier1/interface.cpp
	${SDK}/tier1/keyvalues.cpp
	${SDK}/tier1/kvpacker.cpp
	${SDK}/tier1/mempool.cpp
	${SDK}/tier1/memstack.cpp
	${SDK}/tier1/NetAdr.cpp
	${SDK}/tier1/splitstring.cpp
	${SDK}/tier1/rangecheckedvar.cpp
	${SDK}/tier1/reliabletimer.cpp
	${SDK}/tier1/stringpool.cpp
	${SDK}/tier1/strtools.cpp
	${SDK}/tier1/strtools_unicode.cpp
	${SDK}/tier1/tier1.cpp
	${SDK}/tier1/tokenreader.cpp
	${SDK}/tier1/sparsematrix.cpp
	${SDK}/tier1/uniqueid.cpp
	${SDK}/tier1/utlbuffer.cpp
	${SDK}/tier1/utlbufferutil.cpp
	${SDK}/tier1/utlstring.cpp
	${SDK}/tier1/utlsymbol.cpp
	${SDK}/tier1/utlbinaryblock.cpp
	${SDK}/tier1/processor_detect.cpp
	${SDK}/tier1/lzmaDecoder.cpp)
target_compile_definitions(shaderapi_tier1 PRIVATE TIER1_STATIC_LIB)
target_link_libraries(shaderapi_tier1 PUBLIC shaderapi_sdk shaderapi_lzma)

add_library(shaderapi_mathlib STATIC
	${SDK}/mathlib/color_conversion.cpp
	${SDK}/mathlib/halton.cpp
	${SDK}/mathlib/lightdesc.cpp
	${SDK}/mathlib/mathlib_base.cpp
	${SDK}/mathlib/powsse.cpp
	${SDK}/mathlib/sparse_convolution_noise.cpp
	${SDK}/mathlib/sseconst.cpp
	${SDK}/mathlib/sse.cpp
	${SDK}/mathlib/ssenoise.cpp
	${SDK}/mathlib/anorms.cpp
	${SDK}/mathlib/bumpvects.cpp
	${SDK}/mathlib/IceKey.cpp
	${SDK}/mathlib/imagequant.cpp
	${SDK}/mathlib/polyhedron.cpp
	${SDK}/mathlib/quantize.cpp
	${SDK}/mathlib/randsse.cpp
	${SDK}/mathlib/spherical.cpp
	${SDK}/mathlib/simdvectormatrix.cpp
	${SDK}/mathlib/vector.cpp
	${SDK}/mathlib/vmatrix.cpp
	${SDK}/mathlib/almostequal.cpp
	${SDK}/mathlib/3dnow.cpp)
target_compile_definitions(shaderapi_mathlib PRIVATE MATHLIB_LIB)
target_link_libraries(shaderapi_mathlib PUBLIC shaderapi_sdk)

# the prebuilt x64 tier2.lib wants LoggingSystem_LogAssert, which the game's tier0 doesn't export
add_library(shaderapi_tier2 STATIC ${SDK}/tier2/tier2.cpp ${SDK}/tier2/meshutils.cpp)
target_compile_definitions(shaderapi_tier2 PRIVATE TIER2_STATIC_LIB)
target_include_directories(shaderapi_tier2 PRIVATE ${SDK}/public/tier2)
target_link_libraries(shaderapi_tier2 PUBLIC shaderapi_tier1)

# the SDK has no bitmap sources, only the two the shader API uses are here
add_library(shaderapi_bitmap STATIC bitmap/imageformat.cpp bitmap/tgawriter.cpp)
target_link_libraries(shaderapi_bitmap PUBLIC shaderapi_tier1 shaderapi_mathlib)

add_library(gmx_shaderapi SHARED
	colorformatdx8.cpp
	cvballoctracker.cpp
	meshdx8.cpp
	shaderapidx8.cpp
	shaderdevicedx8.cpp
	shadershadowdx8.cpp
	texturedx8.cpp
	TransitionTable.cpp
	vertexdecl.cpp
	vertexshaderdx8.cpp
	d3dxmath.cpp
	vkadapters.cpp
	vkdraw.cpp
	vkpresent.cpp
	vkrefresh.cpp
	quality.cpp
	vkstretch.cpp
	vkquery.cpp
	vklamps.cpp
	vkmarks.cpp
	vkworld.cpp
	vklost.cpp
	vkcull.cpp
	vkplants.cpp
	vkair.cpp
	vkclouds.cpp
	vkwater.cpp
	vkwatershader.cpp
	waterplaces.cpp
	watertext.cpp
	vkcache.cpp
	groundnoise.cpp
	spirvkills.cpp
	vkleaves.cpp
	vknative.cpp
	vkdxso.cpp
	vkshaderc.cpp
	vkdevice.cpp
	vkformats.cpp
	vkresources.cpp
	hardwareconfig.cpp
	meshbase.cpp
	shaderapibase.cpp
	shaderdevicebase.cpp
	wmi.cpp
	gmx_shaderapi.cpp
	${SDK}/public/filesystem_helpers.cpp
	${SDK}/public/tier0/memoverride.cpp)

target_include_directories(gmx_shaderapi PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}
	${GMX_VMA_DIR}
	${SDK}/materialsystem
	${SDK}/materialsystem/shaderapidx9)

target_compile_definitions(gmx_shaderapi PRIVATE
	VK_USE_PLATFORM_WIN32_KHR
	SHADERAPIDX9 SHADERAPIVK13 SHADER_DLL_EXPORT PROTECTED_THINGS_ENABLE USE_ACTUAL_DX
	VPROF_ENABLED
	DLLNAME=gmx_shaderapi
	strncpy=use_Q_strncpy_instead _snprintf=use_Q_snprintf_instead)

target_link_libraries(gmx_shaderapi PRIVATE
	shaderapi_tier2 shaderapi_tier1 shaderapi_mathlib shaderapi_bitmap bz2
	Vulkan::Vulkan dxgi)

# the present pass that applies the gamma ramp
find_program(GLSLANG glslangValidator HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
set(SHADERAPI_GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
foreach(stage vert frag)
	set(name g_GammaVS)
	if(stage STREQUAL "frag")
		set(name g_GammaPS)
	endif()
	add_custom_command(OUTPUT ${SHADERAPI_GEN}/gamma_${stage}.h
		COMMAND ${GLSLANG} -V --target-env vulkan1.3 --vn ${name} -o ${SHADERAPI_GEN}/gamma_${stage}.h ${CMAKE_CURRENT_SOURCE_DIR}/shaders/gamma.${stage}
		DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/gamma.${stage}
		VERBATIM)
	target_sources(gmx_shaderapi PRIVATE ${SHADERAPI_GEN}/gamma_${stage}.h)
endforeach()

# what leaves out hidden pieces of world meshes, what places plants, and what draws surfaces plain
function(shaderapi_compute name shader variable)
	add_custom_command(OUTPUT ${SHADERAPI_GEN}/${name}.h
		COMMAND ${GLSLANG} -V --target-env vulkan1.3 ${ARGN} --vn ${variable} -o ${SHADERAPI_GEN}/${name}.h ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}
		DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader} ${AIR_PARTS}
		VERBATIM)
	target_sources(gmx_shaderapi PRIVATE ${SHADERAPI_GEN}/${name}.h)
endfunction()
shaderapi_compute(cull_comp cull.comp g_CullCS)
shaderapi_compute(cull_water_comp cull.comp g_CullWaterCS -DWATER)
shaderapi_compute(plants_comp plants.comp g_PlantsCS)
shaderapi_compute(pyramid_comp pyramid.comp g_PyramidCS)
shaderapi_compute(pyramid_samples_comp pyramid.comp g_PyramidSamplesCS -DFROM_SAMPLES)
shaderapi_compute(plain_frag plain.frag g_PlainPS)
shaderapi_compute(copy_frag copy.frag g_CopyPS)
set(AIR_PARTS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/air.glsl ${CMAKE_CURRENT_SOURCE_DIR}/shaders/air_march.glsl
	${CMAKE_CURRENT_SOURCE_DIR}/shaders/random.glsl ${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds.glsl)
shaderapi_compute(air_through_comp air_tables.comp g_AirThroughCS -DTHROUGH)
shaderapi_compute(air_again_comp air_tables.comp g_AirAgainCS -DAGAIN)
shaderapi_compute(air_skylight_comp air_tables.comp g_AirSkylightCS -DSKYLIGHT)
shaderapi_compute(air_sky_comp air_view.comp g_AirSkyCS -DSKY)
shaderapi_compute(air_volume_comp air_view.comp g_AirVolumeCS -DVOLUME)
shaderapi_compute(space_comp space.comp g_SpaceCS)
shaderapi_compute(sky_vert sky.vert g_SkyVS)
shaderapi_compute(sky_frag sky.frag g_SkyPS)
shaderapi_compute(cloud_shapes_comp cloud_noise.comp g_CloudShapesCS -DSHAPES)
shaderapi_compute(cloud_edges_comp cloud_noise.comp g_CloudEdgesCS)
shaderapi_compute(clouds_comp clouds.comp g_CloudsCS)
shaderapi_compute(clouds_samples_comp clouds.comp g_CloudsSamplesCS -DSAMPLES)
shaderapi_compute(clouds_around_comp clouds.comp g_CloudsAroundCS -DAROUND)
shaderapi_compute(clouds_keep_comp clouds_keep.comp g_CloudsKeepCS)
shaderapi_compute(clouds_keep_samples_comp clouds_keep.comp g_CloudsKeepSamplesCS -DSAMPLES)
shaderapi_compute(clouds_shadow_comp clouds_shadow.comp g_CloudsShadowCS)
shaderapi_compute(clouds_frag clouds.frag g_CloudsPS)
shaderapi_compute(clouds_samples_frag clouds.frag g_CloudsSamplesPS -DSAMPLES)
shaderapi_compute(lamps_vert lamps.vert g_LampsVS)
shaderapi_compute(lamps_frag lamps.frag g_LampsPS)
add_custom_command(OUTPUT ${SHADERAPI_GEN}/lamps_vert.h APPEND DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/lamps.glsl)
add_custom_command(OUTPUT ${SHADERAPI_GEN}/lamps_frag.h APPEND DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/lamps.glsl)
shaderapi_compute(leaves_vert leaves.vert g_LeavesVS)
shaderapi_compute(leaves_frag leaves.frag g_LeavesPS)
foreach(stage vert frag)
	add_custom_command(OUTPUT ${SHADERAPI_GEN}/leaves_${stage}.h APPEND DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/leaves.glsl)
endforeach()
shaderapi_compute(lamps_keep_comp lamps_keep.comp g_LampsKeepCS)
shaderapi_compute(lamp_shadow_comp lamp_shadow.comp g_LampShadowCS)
shaderapi_compute(glow_walls_vert glow_walls.vert g_GlowWallsVS)
shaderapi_compute(glow_walls_frag glow_walls.frag g_GlowWallsPS)
add_custom_command(OUTPUT ${SHADERAPI_GEN}/glow_walls_vert.h APPEND DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/glow_walls.glsl)
add_custom_command(OUTPUT ${SHADERAPI_GEN}/glow_walls_frag.h APPEND DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/glow_walls.glsl)
# HLSL, and its text for the looks artists make
add_custom_command(OUTPUT ${SHADERAPI_GEN}/water_text.h
	COMMAND ${CMAKE_COMMAND} "-DOUT=${SHADERAPI_GEN}/water_text.h" "-DFILES=${CMAKE_CURRENT_SOURCE_DIR}/shaders/water.hlsl" -DNAMESPACE=gmx::water -P ${PROJECT_SOURCE_DIR}/cmake/Embed.cmake
	DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/water.hlsl ${PROJECT_SOURCE_DIR}/cmake/Embed.cmake
	VERBATIM)
target_sources(gmx_shaderapi PRIVATE ${SHADERAPI_GEN}/water_text.h)
function(shaderapi_water name stage variable)
	set(shader ${CMAKE_CURRENT_SOURCE_DIR}/shaders/water.hlsl)
	add_custom_command(OUTPUT ${SHADERAPI_GEN}/${name}.h
		COMMAND ${GLSLANG} -D -V --target-env vulkan1.3 -S ${stage} -e main ${ARGN} --vn ${variable} -o ${SHADERAPI_GEN}/${name}.h ${shader}
		DEPENDS ${shader}
		VERBATIM)
	target_sources(gmx_shaderapi PRIVATE ${SHADERAPI_GEN}/${name}.h)
endfunction()
shaderapi_water(water_vert vert g_WaterVS -DVERTEX)
shaderapi_water(water_mesh_vert vert g_WaterMeshVS -DVERTEX -DMESH)
shaderapi_water(water_frag frag g_WaterPS)
shaderapi_water(water_samples_frag frag g_WaterSamplesPS -DSAMPLES)
shaderapi_water(water_mirror_comp comp g_WaterMirrorCS -DMIRROR)
shaderapi_water(water_mirror_samples_comp comp g_WaterMirrorSamplesCS -DMIRROR -DSAMPLES)
shaderapi_water(water_foam_comp comp g_WaterFoamCS -DFOAM)
shaderapi_water(water_mirror_less_comp comp g_WaterMirrorLessCS -DMIRROR_LESS)
foreach(kind FACES LINES DOTS)
	shaderapi_compute(marks_${kind}_vert marks.vert g_Marks${kind}VS -D${kind})
	shaderapi_compute(marks_${kind}_frag marks.frag g_Marks${kind}PS -D${kind})
endforeach()

target_include_directories(gmx_shaderapi PRIVATE ${SHADERAPI_GEN})

target_link_options(gmx_shaderapi PRIVATE /MAP)
target_compile_options(gmx_shaderapi PRIVATE /w34244 /w34267)

# the D3DX clones are only bit exact if the compiler keeps their op order
set_source_files_properties(d3dxmath.cpp PROPERTIES COMPILE_OPTIONS "/fp:precise")

foreach(target shaderapi_tier1 shaderapi_mathlib shaderapi_tier2 shaderapi_bitmap gmx_shaderapi)
	set_target_properties(${target} PROPERTIES CXX_STANDARD 17 INTERPROCEDURAL_OPTIMIZATION OFF)
endforeach()
set_target_properties(gmx_shaderapi PROPERTIES PREFIX "")

# translated shaders compile through this at run time, it goes beside the DLL
find_file(SHADERC_DLL shaderc_shared.dll PATHS "$ENV{VULKAN_SDK}/Bin" NO_DEFAULT_PATH REQUIRED)
set(GMX_SHADERC_DLL ${SHADERC_DLL} PARENT_SCOPE)
add_custom_command(TARGET gmx_shaderapi POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SHADERC_DLL} $<TARGET_FILE_DIR:gmx_shaderapi>)
