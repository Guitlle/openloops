/*
 * Vst3LibraryHandle.h - RAII Linux dynamic library & VST3 bundle loader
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

#ifndef OPENLOOPS_VST3_LIBRARY_HANDLE_H
#define OPENLOOPS_VST3_LIBRARY_HANDLE_H

#include <dlfcn.h>
#include <filesystem>
#include <string>

#include "pluginterfaces/base/ipluginbase.h"

namespace lmms
{

using Vst3GetFactoryFn = Steinberg::IPluginFactory* (PLUGIN_API*)();
using Vst3ModuleEntryFn = bool (*)(void*);
using Vst3ModuleExitFn = bool (*)();

inline const char* vst3LinuxArchDir()
{
#if defined(__x86_64__) || defined(_M_X64)
	return "x86_64-linux";
#elif defined(__aarch64__) || defined(_M_ARM64)
	return "aarch64-linux";
#elif defined(__arm__)
	return "armv7l-linux";
#elif defined(__i386__)
	return "i386-linux";
#elif defined(__riscv) && (__riscv_xlen == 64)
	return "riscv64-linux";
#else
	return "x86_64-linux";
#endif
}

//! Resolves a Linux .vst3 bundle directory (or direct .so path) to its executable .so binary.
inline std::string resolveVst3LinuxBinary(const std::string& bundlePath)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	fs::path p(bundlePath);
	if (!fs::exists(p, ec))
	{
		return {};
	}

	if (fs::is_regular_file(p, ec))
	{
		return p.string();
	}

	if (!fs::is_directory(p, ec))
	{
		return {};
	}

	const fs::path archDir = p / "Contents" / vst3LinuxArchDir();
	if (!fs::is_directory(archDir, ec))
	{
		return {};
	}

	// Prefer <bundle-stem>.so per VST3 bundle convention
	const fs::path preferred = archDir / (p.stem().string() + ".so");
	if (fs::is_regular_file(preferred, ec))
	{
		return preferred.string();
	}

	// Fall back to first *.so in Contents/<arch>-linux/
	for (const auto& entry : fs::directory_iterator(archDir, ec))
	{
		if (ec) { break; }
		if (entry.is_regular_file(ec) && entry.path().extension() == ".so")
		{
			return entry.path().string();
		}
	}

	return {};
}

struct Vst3LibraryHandle
{
	void* dlHandle = nullptr;
	Steinberg::IPluginFactory* factory = nullptr;
	Vst3ModuleExitFn moduleExitFn = nullptr;
	bool moduleEntered = false;
	std::string bundlePath;
	std::string binaryPath;

	Vst3LibraryHandle() = default;
	~Vst3LibraryHandle()
	{
		unload();
	}

	Vst3LibraryHandle(const Vst3LibraryHandle&) = delete;
	Vst3LibraryHandle& operator=(const Vst3LibraryHandle&) = delete;

	bool load(const std::string& inBundlePath, std::string* errorOut = nullptr)
	{
		unload();
		bundlePath = inBundlePath;
		binaryPath = resolveVst3LinuxBinary(inBundlePath);
		if (binaryPath.empty())
		{
			if (errorOut) { *errorOut = "No compatible Linux VST3 binary found in bundle"; }
			return false;
		}

		dlHandle = dlopen(binaryPath.c_str(), RTLD_LOCAL | RTLD_LAZY);
		if (!dlHandle)
		{
			const char* err = dlerror();
			if (errorOut) { *errorOut = err ? err : "dlopen failed"; }
			return false;
		}

		auto entryFn = reinterpret_cast<Vst3ModuleEntryFn>(dlsym(dlHandle, "ModuleEntry"));
		moduleExitFn = reinterpret_cast<Vst3ModuleExitFn>(dlsym(dlHandle, "ModuleExit"));
		if (entryFn)
		{
			if (!entryFn(dlHandle))
			{
				if (errorOut) { *errorOut = "ModuleEntry() returned false"; }
				unload();
				return false;
			}
			moduleEntered = true;
		}

		auto getFactoryFn = reinterpret_cast<Vst3GetFactoryFn>(dlsym(dlHandle, "GetPluginFactory"));
		if (!getFactoryFn)
		{
			if (errorOut) { *errorOut = "Missing GetPluginFactory symbol"; }
			unload();
			return false;
		}

		factory = getFactoryFn();
		if (!factory)
		{
			if (errorOut) { *errorOut = "GetPluginFactory() returned nullptr"; }
			unload();
			return false;
		}

		return true;
	}

	void unload()
	{
		if (factory)
		{
			factory->release();
			factory = nullptr;
		}
		if (moduleEntered && moduleExitFn)
		{
			moduleExitFn();
		}
		moduleEntered = false;
		moduleExitFn = nullptr;
		if (dlHandle)
		{
			// Intentionally skip dlclose() — JUCE/OpenGL/X11 VST3 plugins register
			// global thread/UI hooks that segfault if the .so is unmapped before exit.
			dlHandle = nullptr;
		}
	}
};

} // namespace lmms

#endif // OPENLOOPS_VST3_LIBRARY_HANDLE_H
