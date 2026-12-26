# The libraries linked into ghostinj64.dll stay out of its exports: preloaded, it comes before the game's own
execute_process(COMMAND ${NM} -D --defined-only ${FILE} OUTPUT_VARIABLE symbols COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCHALL " (lua|ZSTD|mi_|mz_|MH_)[A-Za-z0-9_]+" exported "${symbols}")
if(exported)
	list(LENGTH exported count)
	list(GET exported 0 first)
	message(FATAL_ERROR "${count} exported, the first${first}")
endif()
