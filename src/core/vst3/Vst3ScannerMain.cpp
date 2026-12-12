/*
 * Vst3ScannerMain.cpp - Crash-isolated subprocess VST3 bundle scanner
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

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"

#include "Vst3LibraryHandle.h"

namespace
{

std::string jsonEscape(const std::string& in)
{
	std::string out;
	out.reserve(in.size() + 8);
	for (unsigned char c : in)
	{
		switch (c)
		{
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\b': out += "\\b"; break;
		case '\f': out += "\\f"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		default:
			if (c < 0x20)
			{
				char buf[8];
				std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
				out += buf;
			}
			else
			{
				out.push_back(static_cast<char>(c));
			}
			break;
		}
	}
	return out;
}

std::string u16ToUtf8(const Steinberg::char16* src, size_t maxLen)
{
	if (!src) { return {}; }
	std::string out;
	for (size_t i = 0; i < maxLen && src[i] != 0; ++i)
	{
		uint32_t cp = static_cast<uint16_t>(src[i]);
		if (cp >= 0xD800 && cp <= 0xDBFF && (i + 1) < maxLen)
		{
			const uint32_t low = static_cast<uint16_t>(src[i + 1]);
			if (low >= 0xDC00 && low <= 0xDFFF)
			{
				cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
				++i;
			}
		}
		if (cp < 0x80)
		{
			out.push_back(static_cast<char>(cp));
		}
		else if (cp < 0x800)
		{
			out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
			out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
		}
		else if (cp < 0x10000)
		{
			out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
			out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
			out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
		}
		else
		{
			out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
			out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
			out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
			out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
		}
	}
	return out;
}

struct ScannedClass
{
	std::string cid;
	std::string name;
	std::string vendor;
	std::string version;
	std::string subCategories;
	std::string url;
};

} // namespace

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::fprintf(stderr, "Usage: openloops-vst3-scanner <bundle-path>\n");
		return 2;
	}

	const std::string bundlePath = argv[1];
	lmms::Vst3LibraryHandle lib;
	std::string err;
	if (!lib.load(bundlePath, &err))
	{
		std::printf("{\"error\":\"%s\",\"plugins\":[]}\n", jsonEscape(err).c_str());
		return 1;
	}

	auto* factory = lib.factory;
	Steinberg::PFactoryInfo factoryInfo{};
	const bool hasFactoryInfo = (factory->getFactoryInfo(&factoryInfo) == Steinberg::kResultOk);

	Steinberg::IPluginFactory2* factory2 = nullptr;
	factory->queryInterface(Steinberg::IPluginFactory2::iid, reinterpret_cast<void**>(&factory2));

	Steinberg::IPluginFactory3* factory3 = nullptr;
	factory->queryInterface(Steinberg::IPluginFactory3::iid, reinterpret_cast<void**>(&factory3));

	const Steinberg::int32 classCount = factory->countClasses();
	std::vector<ScannedClass> classes;
	classes.reserve(classCount > 0 ? static_cast<size_t>(classCount) : 0);

	for (Steinberg::int32 i = 0; i < classCount; ++i)
	{
		ScannedClass sc;
		std::string category;
		Steinberg::TUID cid{};

		if (factory3)
		{
			Steinberg::PClassInfoW info{};
			if (factory3->getClassInfoUnicode(i, &info) != Steinberg::kResultOk) { continue; }
			category = info.category;
			std::memcpy(cid, info.cid, sizeof(cid));
			sc.name = u16ToUtf8(info.name, std::size(info.name));
			sc.vendor = u16ToUtf8(info.vendor, std::size(info.vendor));
			sc.version = u16ToUtf8(info.version, std::size(info.version));
			sc.subCategories = info.subCategories;
		}
		else if (factory2)
		{
			Steinberg::PClassInfo2 info{};
			if (factory2->getClassInfo2(i, &info) != Steinberg::kResultOk) { continue; }
			category = info.category;
			std::memcpy(cid, info.cid, sizeof(cid));
			sc.name = info.name;
			sc.vendor = info.vendor;
			sc.version = info.version;
			sc.subCategories = info.subCategories;
		}
		else
		{
			Steinberg::PClassInfo info{};
			if (factory->getClassInfo(i, &info) != Steinberg::kResultOk) { continue; }
			category = info.category;
			std::memcpy(cid, info.cid, sizeof(cid));
			sc.name = info.name;
		}

		if (category != kVstAudioEffectClass)
		{
			continue;
		}

		if (sc.vendor.empty() && hasFactoryInfo)
		{
			sc.vendor = factoryInfo.vendor;
		}
		if (hasFactoryInfo)
		{
			sc.url = factoryInfo.url;
		}

		Steinberg::FUID fuid = Steinberg::FUID::fromTUID(cid);
		Steinberg::char8 cidStr[33] = {};
		fuid.toString(cidStr);
		sc.cid = cidStr;

		classes.push_back(std::move(sc));
	}

	if (factory3) { factory3->release(); }
	if (factory2) { factory2->release(); }

	std::printf("{\"binaryPath\":\"%s\",\"plugins\":[", jsonEscape(lib.binaryPath).c_str());
	for (size_t i = 0; i < classes.size(); ++i)
	{
		const auto& c = classes[i];
		if (i > 0) { std::printf(","); }
		std::printf(
			"{\"id\":\"%s\",\"name\":\"%s\",\"vendor\":\"%s\",\"version\":\"%s\",\"subCategories\":\"%s\",\"url\":\"%s\"}",
			jsonEscape(c.cid).c_str(),
			jsonEscape(c.name).c_str(),
			jsonEscape(c.vendor).c_str(),
			jsonEscape(c.version).c_str(),
			jsonEscape(c.subCategories).c_str(),
			jsonEscape(c.url).c_str());
	}
	std::printf("]}\n");
	std::fflush(stdout);

	lib.unload();
	return 0;
}
