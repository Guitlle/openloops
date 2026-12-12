/*
 * OpenLoopsCrashVst3.cpp - Intentionally crashing VST3 test bundle to verify crash-isolated scanning & blacklisting
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#include <cstdlib>

extern "C"
{

__attribute__((visibility("default"))) bool ModuleEntry(void*) { return true; }
__attribute__((visibility("default"))) bool ModuleExit() { return true; }

__attribute__((visibility("default"))) void* GetPluginFactory()
{
	std::abort();
}

} // extern "C"
