# Bundled zero-dependency OpenLoops Chiptune CLAP Pack
# (OpenLoops NES, OpenLoops FreeBoy, OpenLoops SID, OpenLoops Sfxr)

add_library(openloops-chiptune MODULE
	PluginEntry.cpp
	ClapSynthBase.cpp
	NesSynth.cpp
	FreeBoySynth.cpp
	SidSynth.cpp
	SfxrSynth.cpp
)

target_include_directories(openloops-chiptune PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}"
	"${CMAKE_SOURCE_DIR}/src/3rdparty/clap/include"
)

target_compile_options(openloops-chiptune PRIVATE
	-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -fvisibility=hidden -fPIC
)

set_target_properties(openloops-chiptune PROPERTIES
	PREFIX ""
	SUFFIX ".clap"
	OUTPUT_NAME "openloops-chiptune"
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/share/openloops/clap"
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/share/openloops/clap"
)

install(TARGETS openloops-chiptune
	LIBRARY DESTINATION "share/openloops/clap"
	RUNTIME DESTINATION "share/openloops/clap"
)
