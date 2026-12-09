INCLUDE(BuildPlugin)
BUILD_PLUGIN(limiter
	LimiterDsp.h
	LimiterControls.cpp
	LimiterEffect.cpp
	LimiterView.cpp
	MOCFILES
	LimiterControls.h
	LimiterView.h
	EMBEDDED_RESOURCES
	logo.png
)
TARGET_LINK_LIBRARIES(limiter hiir)
