# gmx_stdshader.dll: the shaders gmx_shaderapi draws with, Slang ports of Valve's and Garry's Mod's .fxc shaders.
# tools/stdshader/nativeshaders.py compiles them into a table, one compile per shader with its combos as specialization
# constants
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_program(SLANGC slangc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
find_program(SPIRV_VAL spirv-val HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
find_program(SPIRV_CROSS spirv-cross HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)

# spirv, glsl330, metal
set(GMX_STDSHADER_TARGETS "spirv" CACHE STRING "Which backends gmx_stdshader carries code for")

file(GLOB STDSHADER_SLANG CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.slang)
set(STDSHADER_GEN ${CMAKE_CURRENT_BINARY_DIR}/nativeshaders.cpp)
set(STDSHADER_TOOLS ${PROJECT_SOURCE_DIR}/tools/stdshader)

# On Windows the code is a resource and the C++ only the table: a C++ array of it takes minutes to compile and link
set(STDSHADER_OUTPUTS ${STDSHADER_GEN})
set(STDSHADER_BLOB_ARGS)
set(STDSHADER_SOURCES stdshader.cpp ${STDSHADER_GEN})
if(WIN32)
	set(STDSHADER_BLOB ${CMAKE_CURRENT_BINARY_DIR}/nativeshaders.bin)
	set(STDSHADER_RC ${CMAKE_CURRENT_BINARY_DIR}/nativeshaders.rc)
	file(WRITE ${STDSHADER_RC} "GMX_NATIVE_SHADERS RCDATA \"${STDSHADER_BLOB}\"\n")
	list(APPEND STDSHADER_OUTPUTS ${STDSHADER_BLOB})
	set(STDSHADER_BLOB_ARGS --blob ${STDSHADER_BLOB})
	list(APPEND STDSHADER_SOURCES ${STDSHADER_RC})
	set_source_files_properties(${STDSHADER_RC} PROPERTIES OBJECT_DEPENDS ${STDSHADER_BLOB})
endif()

add_custom_command(OUTPUT ${STDSHADER_OUTPUTS}
	COMMAND Python3::Interpreter ${STDSHADER_TOOLS}/nativeshaders.py
		--shaders ${CMAKE_CURRENT_SOURCE_DIR}/shaders
		--out ${STDSHADER_GEN}
		--work ${CMAKE_CURRENT_BINARY_DIR}/nativeshaders
		${STDSHADER_BLOB_ARGS}
		--targets ${GMX_STDSHADER_TARGETS}
		--slangc ${SLANGC} --spirv-val ${SPIRV_VAL} --spirv-cross ${SPIRV_CROSS}
	DEPENDS ${STDSHADER_SLANG} ${STDSHADER_TOOLS}/nativeshaders.py ${STDSHADER_TOOLS}/fxccombos.py
	COMMENT "Compiling gmx_stdshader's shaders"
	VERBATIM)

add_library(gmx_stdshader SHARED ${STDSHADER_SOURCES})
if(WIN32)
	target_compile_definitions(gmx_stdshader PRIVATE GMX_STDSHADER_BLOB)
endif()
target_include_directories(gmx_stdshader PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../shaderapi)
set_target_properties(gmx_stdshader PROPERTIES PREFIX "" CXX_STANDARD 17 INTERPROCEDURAL_OPTIMIZATION OFF)
