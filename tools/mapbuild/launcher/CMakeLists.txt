# gmxvis.exe and gmxrad.exe load gmxvis_dll.dll and gmxrad_dll.dll, as GMod's vvis.exe and vrad.exe load theirs. Their own
# names keep them apart from GMod's tools in bin/win64
foreach(pair vvis:gmxvis vrad:gmxrad)
	string(REPLACE ":" ";" pair ${pair})
	list(GET pair 0 tool)
	list(GET pair 1 name)
	add_executable(${tool}_launcher ${tool}/${tool}_launcher.cpp ${SDK}/public/tier0/memoverride.cpp)
	mb_sdk2013(${tool}_launcher)
	set_target_properties(${tool}_launcher PROPERTIES OUTPUT_NAME ${name})
	target_compile_definitions(${tool}_launcher PRIVATE EXENAME=${name} LAUNCHED_DLL="${name}_dll.dll")
	target_include_directories(${tool}_launcher PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/${tool})
	target_link_libraries(${tool}_launcher PRIVATE mb_tier1 mb_tier0 mb_vstdlib)
	add_dependencies(${tool}_launcher ${tool}_dll)
endforeach()

# RecursiveLeafFlow frames are bigger with double windings. GMod's vvis.exe reserves 1 MB
target_link_options(vvis_launcher PRIVATE /STACK:0x400000)
