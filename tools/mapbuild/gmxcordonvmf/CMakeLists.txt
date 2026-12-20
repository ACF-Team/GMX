# A box of a Hammer map cut out into a map of its own
add_executable(gmxcordonvmf gmxcordonvmf.cpp)
set_target_properties(gmxcordonvmf PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" FOLDER mapbuild)
target_include_directories(gmxcordonvmf PRIVATE ${CMAKE_SOURCE_DIR}/third_party/hammer-retooled/public)
target_link_libraries(gmxcordonvmf PRIVATE mb_zstd mb_clipper2)
target_compile_options(gmxcordonvmf PRIVATE /permissive- /utf-8)
