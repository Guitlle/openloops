/*
 * ClapLibraryHandle.h - Ref-counted RAII wrapper around a loaded .clap module
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef OPENLOOPS_CLAP_LIBRARY_HANDLE_H
#define OPENLOOPS_CLAP_LIBRARY_HANDLE_H

#include <memory>
#include <string>

#include <QLibrary>
#include <clap/clap.h>

namespace lmms
{

struct ClapLibraryHandle
{
	std::unique_ptr<QLibrary> library;
	const clap_plugin_entry_t* entry = nullptr;
	const clap_plugin_factory_t* factory = nullptr;
	std::string path;
	bool initialized = false;

	~ClapLibraryHandle()
	{
		if (initialized && entry && entry->deinit)
		{
			entry->deinit();
		}
		// Intentionally do NOT call library->unload() (dlclose): JUCE/OpenGL/fontconfig
		// CLAP binaries (e.g. OB-Xf, Odin 2) register global/thread-local/X11 state that
		// crashes if unmapped and re-dlopen'd in the same process.
	}
};

} // namespace lmms

#endif // OPENLOOPS_CLAP_LIBRARY_HANDLE_H
