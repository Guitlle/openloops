include(CTest)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)

set(LMMS_TESTS
	src/core/ArrayVectorTest.cpp
	src/core/AsyncJobTest.cpp
	src/core/AudioBufferTest.cpp
	src/core/AudioEffectsTest.cpp
	src/core/AudioRecorderTest.cpp
	src/core/AudioToolsTest.cpp
	src/core/AutomatableModelTest.cpp
	src/core/AutomationOpsTest.cpp
	src/core/ClapHostTest.cpp
	src/core/ContentManagerTest.cpp
	src/core/DrumRackTest.cpp
	src/gui/DocsViewerTest.cpp
	src/core/GlobalUndoTest.cpp
	src/core/ProjectScriptsTest.cpp
	src/core/GrooveGeneratorTest.cpp
	src/core/GrooveShaperTest.cpp
	src/core/LoFiColorTest.cpp
	src/core/LoopDeckTest.cpp
	src/core/MathTest.cpp
	src/core/MidiFxTest.cpp
	src/core/MidiRouterTest.cpp
	src/core/MixerPdcTest.cpp
	src/core/ModulatorTest.cpp
	src/core/MultiSamplerTest.cpp
	src/core/ParametricEqTest.cpp
	src/core/PatternEditorTest.cpp
	src/core/PianoRollOpsTest.cpp
	src/core/ProjectVersionTest.cpp
	src/core/RelativePathsTest.cpp
	src/core/RpcServerTest.cpp
	src/core/SlicerTTest.cpp
	src/core/SoftClipperTest.cpp
	src/core/SongEditorOpsTest.cpp
	src/core/StockFxUpgradesTest.cpp
	src/core/TimelineTest.cpp
	src/core/TrackFreezeTest.cpp
	src/core/UiBatchATest.cpp
	src/core/Vst3HostTest.cpp
	src/core/WaveForgeTest.cpp
	src/tracks/AutomationTrackTest.cpp
)

# Spec-compliant CLAP test plugin bundle used by ClapHostTest, RpcServerTest, and ContentManagerTest
add_library(openloops_test_clap MODULE clap_test_plugin/OpenLoopsTestClap.cpp)
target_include_directories(openloops_test_clap PRIVATE "${CMAKE_SOURCE_DIR}/src/3rdparty/clap/include")
target_compile_features(openloops_test_clap PRIVATE cxx_std_20)
set_target_properties(openloops_test_clap PROPERTIES
	PREFIX ""
	SUFFIX ".clap"
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/clap_test_plugins"
)

# Spec-compliant Linux VST3 test plugin bundles (good + intentionally crashing) used by Vst3HostTest
set(OPENLOOPS_VST3_ARCH_DIR "${CMAKE_SYSTEM_PROCESSOR}-linux")
add_library(openloops_test_vst3 MODULE
	vst3_test_plugin/OpenLoopsTestVst3.cpp
	"${CMAKE_SOURCE_DIR}/src/3rdparty/vst3/pluginterfaces/base/funknown.cpp"
)
target_include_directories(openloops_test_vst3 SYSTEM PRIVATE "${CMAKE_SOURCE_DIR}/src/3rdparty/vst3")
target_compile_features(openloops_test_vst3 PRIVATE cxx_std_20)
set_target_properties(openloops_test_vst3 PROPERTIES
	PREFIX ""
	SUFFIX ".so"
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/vst3_test_plugins/openloops_test_vst3.vst3/Contents/${OPENLOOPS_VST3_ARCH_DIR}"
)

add_library(openloops_crash_vst3 MODULE
	vst3_test_plugin/OpenLoopsCrashVst3.cpp
)
target_compile_features(openloops_crash_vst3 PRIVATE cxx_std_20)
set_target_properties(openloops_crash_vst3 PROPERTIES
	PREFIX ""
	SUFFIX ".so"
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/vst3_test_plugins/openloops_crash_vst3.vst3/Contents/${OPENLOOPS_VST3_ARCH_DIR}"
)

foreach(LMMS_TEST_SRC IN LISTS LMMS_TESTS)
	# TODO CMake 3.20: Use cmake_path
	get_filename_component(LMMS_TEST_NAME ${LMMS_TEST_SRC} NAME_WE)

	add_executable(${LMMS_TEST_NAME} ${LMMS_TEST_SRC})
	add_test(NAME ${LMMS_TEST_NAME} COMMAND ${LMMS_TEST_NAME})

	# TODO CMake 3.12: Propagate usage requirements by linking to lmmsobjs
	target_include_directories(${LMMS_TEST_NAME} PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)

	target_static_libraries("${LMMS_TEST_NAME}" PRIVATE lmmsobjs)
	target_link_libraries(${LMMS_TEST_NAME} PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)

	target_compile_features(${LMMS_TEST_NAME} PRIVATE cxx_std_20)
	target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
		LMMS_TESTING
		OPENLOOPS_PYTHON_DIR="${CMAKE_SOURCE_DIR}/python"
		OPENLOOPS_CATALOG_PATH="${CMAKE_SOURCE_DIR}/data/content/catalog.json"
	)
endforeach()

add_dependencies(AudioEffectsTest limiter stereoutility autofilter chorusflanger noisegate transientshaper tuner deesser vocoder)
target_link_libraries(AudioEffectsTest PRIVATE hiir)
set_target_properties(AudioEffectsTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(AutomationOpsTest openloops_test_clap)
add_dependencies(ClapHostTest openloops_test_clap)
add_dependencies(ContentManagerTest openloops_test_clap openloops_test_vst3 openloops-vst3-scanner)
add_dependencies(DrumRackTest drumrack)
set_target_properties(DrumRackTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(WaveForgeTest waveforge reverbsc delay chorusflanger softclipper vocoder parametriceq autofilter loficolor)
set_target_properties(WaveForgeTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(GlobalUndoTest tripleoscillator)
set_target_properties(GlobalUndoTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(GrooveGeneratorTest audiofileprocessor)
set_target_properties(GrooveGeneratorTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(GrooveShaperTest grooveshaper)
set_target_properties(GrooveShaperTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(LoFiColorTest loficolor)
set_target_properties(LoFiColorTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(LoopDeckTest tripleoscillator)
set_target_properties(LoopDeckTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(MidiFxTest tripleoscillator)
set_target_properties(MidiFxTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(MidiRouterTest tripleoscillator)
set_target_properties(MidiRouterTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(MixerPdcTest openloops_test_clap clapeffect clapinstrument)
set_target_properties(MixerPdcTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(ModulatorTest tripleoscillator waveforge drumrack delay openloops_test_clap clapinstrument)
set_target_properties(ModulatorTest PROPERTIES ENABLE_EXPORTS ON)
target_sources(MultiSamplerTest PRIVATE ../plugins/MultiSampler/SfzParser.cpp)
add_dependencies(MultiSamplerTest multisampler)
set_target_properties(MultiSamplerTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(ParametricEqTest parametriceq)
set_target_properties(ParametricEqTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(PatternEditorTest kicker)
set_target_properties(PatternEditorTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(PianoRollOpsTest tripleoscillator)
set_target_properties(PianoRollOpsTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(RpcServerTest openloops_test_clap clapinstrument clapeffect compressor tripleoscillator)
set_target_properties(RpcServerTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(SoftClipperTest softclipper)
target_link_libraries(SoftClipperTest PRIVATE hiir)
set_target_properties(SoftClipperTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(StockFxUpgradesTest delay reverbsc compressor)
set_target_properties(StockFxUpgradesTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(SlicerTTest slicert)
set_target_properties(SlicerTTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(TrackFreezeTest openloops_test_clap clapinstrument)
set_target_properties(TrackFreezeTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(UiBatchATest drumrack loficolor)
set_target_properties(UiBatchATest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(Vst3HostTest openloops-vst3-scanner openloops_test_vst3 openloops_crash_vst3 vst3instrument vst3effect)
set_target_properties(Vst3HostTest PROPERTIES ENABLE_EXPORTS ON)

# Lightweight real-time safety DSP test (links only QtTest + hiir; runs under Clang 20 -DWANT_RTSAN=ON in CI)
add_executable(RtsanDspTest src/core/RtsanDspTest.cpp ../src/core/RealtimeStretcher.cpp)
target_include_directories(RtsanDspTest PRIVATE
	"${CMAKE_SOURCE_DIR}"
	"${CMAKE_SOURCE_DIR}/include"
	"${CMAKE_BINARY_DIR}"
	"${CMAKE_BINARY_DIR}/include"
	"${CMAKE_BINARY_DIR}/src"
)
target_link_libraries(RtsanDspTest PRIVATE hiir ${QT_QTTEST_LIBRARY} Qt${QT_VERSION_MAJOR}::Core)
target_compile_features(RtsanDspTest PRIVATE cxx_std_20)
add_test(NAME RtsanDspTest COMMAND RtsanDspTest)

# On-demand live network E2E test (excluded from default build and CTest suite)
add_executable(ContentManagerLiveE2ETest EXCLUDE_FROM_ALL e2e/ContentManagerLiveE2ETest.cpp)
target_include_directories(ContentManagerLiveE2ETest PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
target_static_libraries(ContentManagerLiveE2ETest PRIVATE lmmsobjs)
target_link_libraries(ContentManagerLiveE2ETest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
target_compile_features(ContentManagerLiveE2ETest PRIVATE cxx_std_20)
target_compile_definitions(ContentManagerLiveE2ETest PRIVATE
	LMMS_TESTING
	OPENLOOPS_CATALOG_PATH="${CMAKE_SOURCE_DIR}/data/content/catalog.json"
)
