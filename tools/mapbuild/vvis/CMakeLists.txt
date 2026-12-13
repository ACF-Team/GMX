add_library(vvis_dll SHARED
	flow.cpp vvis.cpp WaterDist.cpp
	${MB_COMMON_SOURCES}
	${MB}/common/scratchpad_helpers.cpp
	${MB}/common/gmxbsplib.cpp
)
mb_tool(vvis_dll)
set_target_properties(vvis_dll PROPERTIES OUTPUT_NAME gmxvis_dll)
target_compile_definitions(vvis_dll PRIVATE DLLNAME=vvis_dll _USRDLL)
