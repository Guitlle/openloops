INCLUDE(BuildPlugin)
BUILD_PLUGIN(softclipper
	SoftClipperDsp.h
	SoftClipperControls.cpp
	SoftClipperEffect.cpp
	SoftClipperView.cpp
	MOCFILES
	SoftClipperControls.h
	SoftClipperView.h
	EMBEDDED_RESOURCES
	logo.png
)
TARGET_LINK_LIBRARIES(softclipper hiir)
