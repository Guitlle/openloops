include(BuildPlugin)
build_plugin(drumrack
	DrumRack.cpp
	DrumRack.h
	DrumRackDsp.h
	DrumRackView.cpp
	DrumRackView.h
	MOCFILES DrumRack.h DrumRackView.h
	EMBEDDED_RESOURCES logo.png
)
