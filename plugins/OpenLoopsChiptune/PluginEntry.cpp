/*
 * PluginEntry.cpp - CLAP entry point, 4-plugin factory, and native CLAP_PRESET_DISCOVERY provider
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 * Licensed under GNU GPL v2 or later.
 */

#include <cstring>
#include <vector>

#include <clap/clap.h>

#include "FreeBoySynth.h"
#include "NesSynth.h"
#include "SfxrSynth.h"
#include "SidSynth.h"

namespace
{

using namespace ol::chiptune;

const clap_plugin_descriptor_t* kDescriptors[4] = {
	&NesSynth::descriptorInfo(),
	&FreeBoySynth::descriptorInfo(),
	&SidSynth::descriptorInfo(),
	&SfxrSynth::descriptorInfo()
};

uint32_t factoryGetPluginCount(const clap_plugin_factory_t*)
{
	return 4;
}

const clap_plugin_descriptor_t* factoryGetPluginDescriptor(const clap_plugin_factory_t*, uint32_t index)
{
	return (index < 4) ? kDescriptors[index] : nullptr;
}

const clap_plugin_t* factoryCreatePlugin(const clap_plugin_factory_t*, const clap_host_t* host, const char* pluginId)
{
	if (!pluginId) { return nullptr; }
	if (std::strcmp(pluginId, NesSynth::descriptorInfo().id) == 0)
	{
		return (new NesSynth(&NesSynth::descriptorInfo(), host))->clapPlugin();
	}
	if (std::strcmp(pluginId, FreeBoySynth::descriptorInfo().id) == 0)
	{
		return (new FreeBoySynth(&FreeBoySynth::descriptorInfo(), host))->clapPlugin();
	}
	if (std::strcmp(pluginId, SidSynth::descriptorInfo().id) == 0)
	{
		return (new SidSynth(&SidSynth::descriptorInfo(), host))->clapPlugin();
	}
	if (std::strcmp(pluginId, SfxrSynth::descriptorInfo().id) == 0)
	{
		return (new SfxrSynth(&SfxrSynth::descriptorInfo(), host))->clapPlugin();
	}
	return nullptr;
}

const clap_plugin_factory_t kPluginFactory = {
	factoryGetPluginCount,
	factoryGetPluginDescriptor,
	factoryCreatePlugin
};

// ---- Native CLAP Preset Discovery Provider ----

struct ChiptunePresetProvider
{
	clap_preset_discovery_provider_t provider{};
	const clap_preset_discovery_indexer_t* indexer = nullptr;
};

const clap_preset_discovery_provider_descriptor_t kPresetProviderDesc = {
	CLAP_VERSION,
	"com.openloops.chiptune.presets",
	"OpenLoops Chiptune Factory Presets",
	"OpenLoops Studio"
};

bool providerInit(const clap_preset_discovery_provider_t* p)
{
	auto* self = static_cast<ChiptunePresetProvider*>(p->provider_data);
	if (!self || !self->indexer) { return false; }

	clap_preset_discovery_location_t loc{};
	loc.flags = CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT;
	loc.name = "OpenLoops Chiptune Factory";
	loc.kind = CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN;
	loc.location = nullptr;
	if (self->indexer->declare_location)
	{
		self->indexer->declare_location(self->indexer, &loc);
	}
	return true;
}

void providerDestroy(const clap_preset_discovery_provider_t* p)
{
	delete static_cast<ChiptunePresetProvider*>(p->provider_data);
}

bool providerGetMetadata(const clap_preset_discovery_provider_t*,
	uint32_t locationKind,
	const char* /*location*/,
	const clap_preset_discovery_metadata_receiver_t* receiver)
{
	if (!receiver || !receiver->begin_preset || locationKind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN)
	{
		return false;
	}

	auto emitForPlugin = [&](const char* pluginId, const std::vector<PresetDef>& presets) {
		for (const auto& pr : presets)
		{
			if (!receiver->begin_preset(receiver, pr.name, pr.id)) { continue; }
			if (receiver->add_plugin_id)
			{
				clap_universal_plugin_id_t upid{};
				upid.abi = "clap";
				upid.id = pluginId;
				receiver->add_plugin_id(receiver, &upid);
			}
			if (receiver->set_flags)
			{
				receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
			}
			if (receiver->add_creator)
			{
				receiver->add_creator(receiver, "OpenLoops / LMMS");
			}
			if (receiver->add_feature && pr.category && pr.category[0])
			{
				receiver->add_feature(receiver, pr.category);
			}
		}
	};

	emitForPlugin(NesSynth::descriptorInfo().id, NesSynth::factoryPresets());
	emitForPlugin(FreeBoySynth::descriptorInfo().id, FreeBoySynth::factoryPresets());
	emitForPlugin(SidSynth::descriptorInfo().id, SidSynth::factoryPresets());
	emitForPlugin(SfxrSynth::descriptorInfo().id, SfxrSynth::factoryPresets());
	return true;
}

const void* providerGetExtension(const clap_preset_discovery_provider_t*, const char*)
{
	return nullptr;
}

const clap_preset_discovery_factory_t kPresetDiscoveryFactory = {
	/* count */ [](const clap_preset_discovery_factory_t*) -> uint32_t { return 1; },
	/* get_descriptor */ [](const clap_preset_discovery_factory_t*, uint32_t index) -> const clap_preset_discovery_provider_descriptor_t* {
		return (index == 0) ? &kPresetProviderDesc : nullptr;
	},
	/* create */ [](const clap_preset_discovery_factory_t*, const clap_preset_discovery_indexer_t* indexer, const char* providerId) -> const clap_preset_discovery_provider_t* {
		if (!providerId || std::strcmp(providerId, kPresetProviderDesc.id) != 0) { return nullptr; }
		auto* p = new ChiptunePresetProvider{};
		p->indexer = indexer;
		p->provider.desc = &kPresetProviderDesc;
		p->provider.provider_data = p;
		p->provider.init = providerInit;
		p->provider.destroy = providerDestroy;
		p->provider.get_metadata = providerGetMetadata;
		p->provider.get_extension = providerGetExtension;
		return &p->provider;
	}
};

} // namespace

extern "C"
{

const clap_plugin_entry_t clap_entry = {
	CLAP_VERSION,
	/* init */ [](const char*) -> bool { return true; },
	/* deinit */ []() {},
	/* get_factory */ [](const char* factoryId) -> const void* {
		if (!factoryId) { return nullptr; }
		if (std::strcmp(factoryId, CLAP_PLUGIN_FACTORY_ID) == 0)
		{
			return &kPluginFactory;
		}
		if (std::strcmp(factoryId, CLAP_PRESET_DISCOVERY_FACTORY_ID) == 0
			|| std::strcmp(factoryId, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT) == 0)
		{
			return &kPresetDiscoveryFactory;
		}
		return nullptr;
	}
};

} // extern "C"
