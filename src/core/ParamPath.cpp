/*
 * ParamPath.cpp - Stable hierarchical parameter addressing & resolution for OpenLoops Studio
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#include "ParamPath.h"

#include <QDomDocument>
#include <QSet>
#include <QStringList>
#include <QVariant>

#include <algorithm>

#include "AudioBusHandle.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentSoundShaping.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "PatternStore.h"
#include "SampleTrack.h"
#include "Song.h"
#include "Track.h"

namespace lmms
{

namespace
{

QString normalizeToken(const QString& s)
{
	QString out;
	out.reserve(s.size());
	for (const QChar ch : s)
	{
		if (ch.isLetterOrNumber())
		{
			out.append(ch.toLower());
		}
	}
	return out;
}

bool isInternalOrUiModel(const AutomatableModel* m)
{
	if (!m || m->isDefaultConstructed()) { return true; }
	const QObject* p = m->parent();
	while (p)
	{
		if (p->isWidgetType()) { return true; }
		p = p->parent();
	}
	return false;
}

//! Computes leaf key for `m` relative to `scopeRoot`, prepending named intermediate Model sub-containers (e.g. "elcut.att").
QString scopedLeafKey(const QObject* scopeRoot, const AutomatableModel* m)
{
	if (!m) { return QString(); }
	QString leaf = m->paramKey();
	if (leaf.isEmpty()) { return QString(); }

	QStringList prefixes;
	const QObject* cur = m->parent();
	while (cur && cur != scopeRoot)
	{
		const QString subName = cur->objectName().trimmed();
		if (!subName.isEmpty() && !cur->isWidgetType())
		{
			prefixes.prepend(subName);
		}
		cur = cur->parent();
	}
	if (prefixes.isEmpty())
	{
		return leaf;
	}
	prefixes.append(leaf);
	return prefixes.join(QLatin1Char('.'));
}

EffectChain* trackEffectChain(Track* track)
{
	if (auto* it = dynamic_cast<InstrumentTrack*>(track))
	{
		return it->audioBusHandle() ? it->audioBusHandle()->effects() : nullptr;
	}
	if (auto* st = dynamic_cast<SampleTrack*>(track))
	{
		return st->audioBusHandle() ? st->audioBusHandle()->effects() : nullptr;
	}
	return nullptr;
}

const EffectChain* trackEffectChainConst(const Track* track)
{
	return trackEffectChain(const_cast<Track*>(track));
}

AutomatableModel* matchModelInSubtree(
	QObject* scopeRoot,
	const QString& targetKey,
	bool allowDisplayNameFallback)
{
	if (!scopeRoot || targetKey.isEmpty()) { return nullptr; }
	ParamPath::ensurePluginKeysDiscovered(scopeRoot);

	const QString lowerKey = targetKey.trimmed().toLower();
	const auto models = scopeRoot->findChildren<AutomatableModel*>();

	// 1. Exact scoped key match (e.g. "elcut.att" or "filter_cutoff")
	for (AutomatableModel* m : models)
	{
		if (isInternalOrUiModel(m)) { continue; }
		const QString sk = scopedLeafKey(scopeRoot, m);
		if (!sk.isEmpty() && sk.toLower() == lowerKey)
		{
			return m;
		}
	}

	// 2. Exact leaf paramKey match
	for (AutomatableModel* m : models)
	{
		if (isInternalOrUiModel(m)) { continue; }
		const QString pk = m->paramKey();
		if (!pk.isEmpty() && pk.toLower() == lowerKey)
		{
			return m;
		}
	}

	if (!allowDisplayNameFallback)
	{
		return nullptr;
	}

	// 3. Normalized displayName / fullDisplayName fallback (backward compatibility with legacy routes & scripts)
	const QString normNeedle = normalizeToken(targetKey);
	if (normNeedle.isEmpty()) { return nullptr; }
	for (AutomatableModel* m : models)
	{
		if (isInternalOrUiModel(m)) { continue; }
		if (normalizeToken(m->displayName()) == normNeedle
			|| normalizeToken(m->fullDisplayName()) == normNeedle)
		{
			return m;
		}
	}
	return nullptr;
}

AutomatableModel* resolveInEffectChain(EffectChain* chain, const QString& afterFxPrefix)
{
	if (!chain || afterFxPrefix.isEmpty()) { return nullptr; }
	// Expected format: "<slot>.<plugin>.<key...>" or "<slot>.<key...>"
	const int firstDot = afterFxPrefix.indexOf(QLatin1Char('.'));
	if (firstDot <= 0) { return nullptr; }

	bool slotOk = false;
	const int slot = afterFxPrefix.left(firstDot).toInt(&slotOk);
	if (!slotOk || slot < 0) { return nullptr; }

	const auto& fxList = chain->effects();
	if (static_cast<size_t>(slot) >= fxList.size()) { return nullptr; }
	Effect* fx = fxList[static_cast<size_t>(slot)];
	if (!fx) { return nullptr; }

	ParamPath::ensurePluginKeysDiscovered(fx);
	const QString rest = afterFxPrefix.mid(firstDot + 1);
	const QString slug = ParamPath::effectSlug(fx);

	// Check if `rest` starts with `<slug>.`
	QString paramKeyPart = rest;
	if (!slug.isEmpty() && rest.startsWith(slug + QLatin1Char('.'), Qt::CaseInsensitive))
	{
		paramKeyPart = rest.mid(slug.size() + 1);
	}
	else
	{
		// If a specific different plugin slug was encoded in `fx.<slot>.<otherPlugin>.<key>`,
		// verify whether `rest` itself matches a direct model on `fx` before rejecting.
		if (auto* direct = matchModelInSubtree(fx, rest, false))
		{
			return direct;
		}
		const int secondDot = rest.indexOf(QLatin1Char('.'));
		if (secondDot > 0)
		{
			const QString candidatePlugin = rest.left(secondDot).toLower();
			if (candidatePlugin != slug)
			{
				return nullptr;
			}
			paramKeyPart = rest.mid(secondDot + 1);
		}
	}

	if (fx->controls())
	{
		if (auto* m = matchModelInSubtree(fx->controls(), paramKeyPart, true))
		{
			return m;
		}
	}
	return matchModelInSubtree(fx, paramKeyPart, true);
}

int findMixerChannelIndexForModel(const AutomatableModel* model, const MixerChannel** outChannel)
{
	if (outChannel) { *outChannel = nullptr; }
	Mixer* mixer = Engine::mixer();
	if (!mixer || !model) { return -1; }

	const int numCh = mixer->numChannels();
	for (int i = 0; i < numCh; ++i)
	{
		const MixerChannel* ch = mixer->mixerChannel(i);
		if (!ch) { continue; }
		if (model == &ch->m_volumeModel || model == &ch->m_panModel
			|| model == &ch->m_stereoWidthModel || model == &ch->m_invertPhaseModel
			|| model == &ch->m_swapStereoModel || model == &ch->m_muteModel
			|| model == &ch->m_soloModel)
		{
			if (outChannel) { *outChannel = ch; }
			return i;
		}
		const QObject* cur = model;
		while (cur)
		{
			if (cur == &ch->m_fxChain)
			{
				if (outChannel) { *outChannel = ch; }
				return i;
			}
			cur = cur->parent();
		}
	}
	return -1;
}

} // namespace

namespace ParamPath
{

void ensurePluginKeysDiscovered(QObject* pluginOrControls)
{
	if (!pluginOrControls) { return; }
	static constexpr const char* kDiscoveredProp = "_ol_param_keys_discovered";
	if (pluginOrControls->property(kDiscoveredProp).toBool())
	{
		return;
	}

	const auto models = pluginOrControls->findChildren<AutomatableModel*>();
	bool hasUnnamed = false;
	for (const AutomatableModel* m : models)
	{
		if (!isInternalOrUiModel(m) && m->paramKey().isEmpty())
		{
			hasUnnamed = true;
			break;
		}
	}

	pluginOrControls->setProperty(kDiscoveredProp, true);
	if (!hasUnnamed)
	{
		return;
	}

	if (auto* inst = dynamic_cast<Instrument*>(pluginOrControls))
	{
		const QString slug = instrumentSlug(inst);
		if (slug != QLatin1String("clapinstrument") && slug != QLatin1String("vst3instrument"))
		{
			QDomDocument scratch;
			QDomElement root = scratch.createElement(QStringLiteral("scratch"));
			inst->saveState(scratch, root);
		}
	}
	else if (auto* fx = dynamic_cast<Effect*>(pluginOrControls))
	{
		const QString slug = effectSlug(fx);
		if (fx->controls()
			&& slug != QLatin1String("clapeffect")
			&& slug != QLatin1String("vst3effect"))
		{
			ensurePluginKeysDiscovered(fx->controls());
		}
	}
	else if (auto* ctrl = dynamic_cast<EffectControls*>(pluginOrControls))
	{
		QDomDocument scratch;
		QDomElement root = scratch.createElement(QStringLiteral("scratch"));
		ctrl->saveState(scratch, root);
	}
}

QString instrumentSlug(const Instrument* inst)
{
	if (!inst) { return QString(); }
	if (inst->descriptor() && inst->descriptor()->name && inst->descriptor()->name[0] != '\0')
	{
		return QString::fromUtf8(inst->descriptor()->name).trimmed().toLower();
	}
	return inst->nodeName().trimmed().toLower();
}

QString effectSlug(const Effect* fx)
{
	if (!fx) { return QString(); }
	if (fx->descriptor() && fx->descriptor()->name && fx->descriptor()->name[0] != '\0')
	{
		return QString::fromUtf8(fx->descriptor()->name).trimmed().toLower();
	}
	if (const_cast<Effect*>(fx)->controls())
	{
		return const_cast<Effect*>(fx)->controls()->nodeName().trimmed().toLower();
	}
	return fx->nodeName().trimmed().toLower();
}

QString relativeToTrack(const Track* track, const AutomatableModel* model)
{
	if (!track || !model || isInternalOrUiModel(model)) { return QString(); }

	// 1. Check if model belongs to an Effect inside this track's EffectChain
	if (const EffectChain* chain = trackEffectChainConst(track))
	{
		const auto& fxList = chain->effects();
		for (size_t slot = 0; slot < fxList.size(); ++slot)
		{
			Effect* fx = fxList[slot];
			if (!fx) { continue; }
			const QObject* cur = model;
			while (cur)
			{
				if (cur == fx)
				{
					ensurePluginKeysDiscovered(fx);
					const QObject* scopeRoot = (fx->controls() && model->parent() != fx)
						? static_cast<const QObject*>(fx->controls())
						: static_cast<const QObject*>(fx);
					const QString key = scopedLeafKey(scopeRoot, model);
					if (key.isEmpty()) { return QString(); }
					return QStringLiteral("fx.%1.%2.%3").arg(slot).arg(effectSlug(fx), key);
				}
				cur = cur->parent();
			}
		}
	}

	// 2. InstrumentTrack-specific scopes: Instrument vs InstrumentSoundShaping vs direct track models
	if (const auto* it = dynamic_cast<const InstrumentTrack*>(track))
	{
		if (Instrument* inst = const_cast<InstrumentTrack*>(it)->instrument())
		{
			const QObject* cur = model;
			while (cur)
			{
				if (cur == inst)
				{
					ensurePluginKeysDiscovered(inst);
					const QString key = scopedLeafKey(inst, model);
					if (key.isEmpty()) { return QString(); }
					return QStringLiteral("inst.%1.%2").arg(instrumentSlug(inst), key);
				}
				cur = cur->parent();
			}
		}

		if (const auto* shaping = const_cast<InstrumentTrack*>(it)->soundShaping())
		{
			const QObject* cur = model;
			while (cur)
			{
				if (cur == shaping)
				{
					const QString key = scopedLeafKey(shaping, model);
					if (key.isEmpty()) { return QString(); }
					return QStringLiteral("shaping.%1").arg(key);
				}
				cur = cur->parent();
			}
		}
	}

	// 3. Direct Track-level model (vol, pan, pitch, pitchrange, basenote, muted, solo, etc.)
	{
		const QObject* cur = model;
		while (cur)
		{
			if (cur == track)
			{
				const QString key = scopedLeafKey(track, model);
				if (key.isEmpty()) { return QString(); }
				return QStringLiteral("track.%1").arg(key);
			}
			cur = cur->parent();
		}
	}

	return QString();
}

QString relativeToMixerChannel(const MixerChannel* channel, const AutomatableModel* model)
{
	if (!channel || !model) { return QString(); }
	if (model == &channel->m_volumeModel || model == &channel->m_panModel
		|| model == &channel->m_stereoWidthModel || model == &channel->m_invertPhaseModel
		|| model == &channel->m_swapStereoModel || model == &channel->m_muteModel
		|| model == &channel->m_soloModel)
	{
		return model->paramKey();
	}

	const auto& fxList = channel->m_fxChain.effects();
	for (size_t slot = 0; slot < fxList.size(); ++slot)
	{
		Effect* fx = fxList[slot];
		if (!fx) { continue; }
		const QObject* cur = model;
		while (cur)
		{
			if (cur == fx)
			{
				ensurePluginKeysDiscovered(fx);
				const QObject* scopeRoot = (fx->controls() && model->parent() != fx)
					? static_cast<const QObject*>(fx->controls())
					: static_cast<const QObject*>(fx);
				const QString key = scopedLeafKey(scopeRoot, model);
				if (key.isEmpty()) { return QString(); }
				return QStringLiteral("fx.%1.%2.%3").arg(slot).arg(effectSlug(fx), key);
			}
			cur = cur->parent();
		}
	}
	return QString();
}

QString canonicalPath(const AutomatableModel* model)
{
	if (!model || isInternalOrUiModel(model)) { return QString(); }

	// 1. Track-owned parameter (Song or PatternStore)
	if (Track* owner = AutomationClip::findOwnerTrackForModel(model))
	{
		const QString rel = relativeToTrack(owner, model);
		if (!rel.isEmpty() && !owner->uid().isEmpty())
		{
			return QStringLiteral("@track:%1/%2").arg(owner->uid(), rel);
		}
	}

	// 2. Mixer channel parameter or mixer effect parameter
	const MixerChannel* ch = nullptr;
	const int chIdx = findMixerChannelIndexForModel(model, &ch);
	if (chIdx >= 0 && ch)
	{
		const QString rel = relativeToMixerChannel(ch, model);
		if (!rel.isEmpty())
		{
			return QStringLiteral("@mixer:%1/%2").arg(chIdx).arg(rel);
		}
	}

	// 3. Global Song parameter (bpm, mastervol, masterpitch)
	if (Song* song = Engine::getSong())
	{
		if (model->parent() == song)
		{
			const QString key = model->paramKey();
			if (!key.isEmpty())
			{
				return QStringLiteral("@song/%1").arg(key);
			}
		}
	}

	return QString();
}

Track* findTrackByUid(const QString& uid)
{
	const QString needle = uid.trimmed();
	if (needle.isEmpty()) { return nullptr; }

	auto search = [&needle](TrackContainer* tc) -> Track* {
		if (!tc) { return nullptr; }
		for (Track* t : tc->tracks())
		{
			if (t && t->uid() == needle)
			{
				return t;
			}
		}
		return nullptr;
	};
	if (Track* t = search(Engine::getSong())) { return t; }
	return search(Engine::patternStore());
}

Track* findTrackByName(const QString& name)
{
	const QString needle = name.trimmed();
	if (needle.isEmpty()) { return nullptr; }

	auto search = [&needle](TrackContainer* tc, Qt::CaseSensitivity cs) -> Track* {
		if (!tc) { return nullptr; }
		for (Track* t : tc->tracks())
		{
			if (t && t->name().compare(needle, cs) == 0)
			{
				return t;
			}
		}
		return nullptr;
	};
	if (Track* t = search(Engine::getSong(), Qt::CaseSensitive)) { return t; }
	if (Track* t = search(Engine::patternStore(), Qt::CaseSensitive)) { return t; }
	if (Track* t = search(Engine::getSong(), Qt::CaseInsensitive)) { return t; }
	return search(Engine::patternStore(), Qt::CaseInsensitive);
}

AutomatableModel* resolveRelativeToTrack(
	Track* track,
	const QString& relPathOrLegacyKey,
	bool allowCrossInstrumentKeyMatch)
{
	if (!track) { return nullptr; }
	const QString path = relPathOrLegacyKey.trimmed();
	if (path.isEmpty()) { return nullptr; }

	// 1. Hierarchical `fx.<slot>.<plugin>.<key>`
	if (path.startsWith(QLatin1String("fx."), Qt::CaseInsensitive))
	{
		return resolveInEffectChain(trackEffectChain(track), path.mid(3));
	}

	// 2. Hierarchical `inst.<plugin>.<key>` or `inst.<key>`
	if (path.startsWith(QLatin1String("inst."), Qt::CaseInsensitive))
	{
		auto* it = dynamic_cast<InstrumentTrack*>(track);
		Instrument* inst = it ? it->instrument() : nullptr;
		if (!inst) { return nullptr; }
		ensurePluginKeysDiscovered(inst);

		const QString rest = path.mid(5);
		const QString slug = instrumentSlug(inst);
		if (!slug.isEmpty() && rest.startsWith(slug + QLatin1Char('.'), Qt::CaseInsensitive))
		{
			return matchModelInSubtree(inst, rest.mid(slug.size() + 1), true);
		}
		if (rest.startsWith(QLatin1String("*."), Qt::CaseInsensitive))
		{
			return matchModelInSubtree(inst, rest.mid(2), true);
		}

		const int dotIdx = rest.indexOf(QLatin1Char('.'));
		if (dotIdx > 0)
		{
			// If `rest` itself matches a sub-scoped key on `inst`, return it
			if (auto* direct = matchModelInSubtree(inst, rest, false))
			{
				return direct;
			}
			const QString encodedSlug = rest.left(dotIdx).toLower();
			if (encodedSlug != slug)
			{
				if (!allowCrossInstrumentKeyMatch)
				{
					return nullptr;
				}
				return matchModelInSubtree(inst, rest.mid(dotIdx + 1), true);
			}
			return matchModelInSubtree(inst, rest.mid(dotIdx + 1), true);
		}

		// Shorthand `inst.<key>` (e.g. "inst.filter_cutoff")
		return matchModelInSubtree(inst, rest, true);
	}

	// 3. Hierarchical `shaping.<key>`
	if (path.startsWith(QLatin1String("shaping."), Qt::CaseInsensitive))
	{
		auto* it = dynamic_cast<InstrumentTrack*>(track);
		if (!it || !it->soundShaping()) { return nullptr; }
		return matchModelInSubtree(it->soundShaping(), path.mid(8), true);
	}

	// 4. Hierarchical `track.<key>`
	if (path.startsWith(QLatin1String("track."), Qt::CaseInsensitive))
	{
		const QString key = path.mid(6).toLower();
		const auto children = track->children();
		for (QObject* child : children)
		{
			auto* m = qobject_cast<AutomatableModel*>(child);
			if (!m || isInternalOrUiModel(m)) { continue; }
			if (m->paramKey().toLower() == key || normalizeToken(m->displayName()) == normalizeToken(key))
			{
				return m;
			}
		}
		return nullptr;
	}

	// 5. Legacy flat parameter key or display label fallback (e.g. "filter_cutoff", "Delay: Feedback", "vol")
	if (auto* it = dynamic_cast<InstrumentTrack*>(track))
	{
		if (Instrument* inst = it->instrument())
		{
			if (auto* m = matchModelInSubtree(inst, path, false)) { return m; }
		}
	}
	if (EffectChain* chain = trackEffectChain(track))
	{
		for (Effect* fx : chain->effects())
		{
			if (!fx) { continue; }
			if (fx->controls())
			{
				if (auto* m = matchModelInSubtree(fx->controls(), path, false)) { return m; }
			}
			if (auto* m = matchModelInSubtree(fx, path, false)) { return m; }
		}
	}
	// Check direct track models by exact paramKey before fuzzy displayName
	for (QObject* child : track->children())
	{
		auto* m = qobject_cast<AutomatableModel*>(child);
		if (!m || isInternalOrUiModel(m)) { continue; }
		if (m->paramKey().compare(path, Qt::CaseInsensitive) == 0) { return m; }
	}
	if (auto* it = dynamic_cast<InstrumentTrack*>(track))
	{
		if (it->soundShaping())
		{
			if (auto* m = matchModelInSubtree(it->soundShaping(), path, false)) { return m; }
		}
		if (Instrument* inst = it->instrument())
		{
			if (auto* m = matchModelInSubtree(inst, path, true)) { return m; }
		}
	}
	if (EffectChain* chain = trackEffectChain(track))
	{
		for (Effect* fx : chain->effects())
		{
			if (!fx) { continue; }
			// Support legacy "PluginName: ParamName" labels saved by ModulatorRack
			const int colonIdx = path.indexOf(QLatin1Char(':'));
			if (colonIdx > 0)
			{
				const QString lhs = path.left(colonIdx).trimmed();
				const QString rhs = path.mid(colonIdx + 1).trimmed();
				if (fx->displayName().compare(lhs, Qt::CaseInsensitive) == 0
					|| effectSlug(fx).compare(lhs, Qt::CaseInsensitive) == 0)
				{
					if (fx->controls())
					{
						if (auto* m = matchModelInSubtree(fx->controls(), rhs, true)) { return m; }
					}
					if (auto* m = matchModelInSubtree(fx, rhs, true)) { return m; }
				}
			}
			if (fx->controls())
			{
				if (auto* m = matchModelInSubtree(fx->controls(), path, true)) { return m; }
			}
			if (auto* m = matchModelInSubtree(fx, path, true)) { return m; }
		}
	}
	return matchModelInSubtree(track, path, true);
}

AutomatableModel* resolveRelativeToMixerChannel(
	MixerChannel* channel,
	const QString& relPathOrKey)
{
	if (!channel) { return nullptr; }
	const QString path = relPathOrKey.trimmed();
	if (path.isEmpty()) { return nullptr; }

	if (path.startsWith(QLatin1String("fx."), Qt::CaseInsensitive))
	{
		return resolveInEffectChain(&channel->m_fxChain, path.mid(3));
	}

	AutomatableModel* stripModels[] = {
		&channel->m_volumeModel,
		&channel->m_panModel,
		&channel->m_stereoWidthModel,
		&channel->m_invertPhaseModel,
		&channel->m_swapStereoModel,
		&channel->m_muteModel,
		&channel->m_soloModel
	};
	const QString lower = path.toLower();
	if (lower == QLatin1String("vol")) { return &channel->m_volumeModel; }
	for (AutomatableModel* m : stripModels)
	{
		if (m->paramKey().toLower() == lower) { return m; }
	}
	const QString norm = normalizeToken(path);
	for (AutomatableModel* m : stripModels)
	{
		if (!norm.isEmpty() && normalizeToken(m->displayName()) == norm) { return m; }
	}
	return nullptr;
}

AutomatableModel* resolve(const QString& pathOrAlias)
{
	const QString raw = pathOrAlias.trimmed();
	if (raw.isEmpty()) { return nullptr; }

	// 1. Canonical `@track:<uid>/<relPath>`
	if (raw.startsWith(QLatin1String("@track:"), Qt::CaseInsensitive))
	{
		const int slashIdx = raw.indexOf(QLatin1Char('/'));
		if (slashIdx <= 7) { return nullptr; }
		const QString uid = raw.mid(7, slashIdx - 7);
		const QString rel = raw.mid(slashIdx + 1);
		Track* track = findTrackByUid(uid);
		return track ? resolveRelativeToTrack(track, rel, false) : nullptr;
	}

	// 2. Canonical `@mixer:<ch>/<relPath>`
	if (raw.startsWith(QLatin1String("@mixer:"), Qt::CaseInsensitive))
	{
		const int slashIdx = raw.indexOf(QLatin1Char('/'));
		if (slashIdx <= 7) { return nullptr; }
		bool ok = false;
		const int chIdx = raw.mid(7, slashIdx - 7).toInt(&ok);
		if (!ok || chIdx < 0) { return nullptr; }
		Mixer* mixer = Engine::mixer();
		if (!mixer || chIdx >= mixer->numChannels()) { return nullptr; }
		return resolveRelativeToMixerChannel(mixer->mixerChannel(chIdx), raw.mid(slashIdx + 1));
	}

	// 3. Canonical `@song/<key>`
	if (raw.startsWith(QLatin1String("@song/"), Qt::CaseInsensitive))
	{
		Song* song = Engine::getSong();
		if (!song) { return nullptr; }
		QString key = raw.mid(6).trimmed().toLower();
		if (key == QLatin1String("tempo")) { key = QStringLiteral("bpm"); }
		else if (key == QLatin1String("master_volume")) { key = QStringLiteral("mastervol"); }
		else if (key == QLatin1String("master_pitch")) { key = QStringLiteral("masterpitch"); }
		return matchModelInSubtree(song, key, true);
	}

	// 4. Human script alias: `"TrackName/relOrKey"` or `"TrackName:relOrKey"`
	int sepIdx = raw.indexOf(QLatin1Char('/'));
	if (sepIdx <= 0)
	{
		sepIdx = raw.indexOf(QLatin1Char(':'));
	}
	if (sepIdx > 0)
	{
		const QString lhs = raw.left(sepIdx).trimmed();
		const QString rhs = raw.mid(sepIdx + 1).trimmed();
		if (Track* track = findTrackByName(lhs))
		{
			return resolveRelativeToTrack(track, rhs, true);
		}
		if (Track* trackByUid = findTrackByUid(lhs))
		{
			return resolveRelativeToTrack(trackByUid, rhs, true);
		}
	}

	return nullptr;
}

std::vector<ParamEntry> listTrackParameters(Track* track, bool instrumentOnly)
{
	std::vector<ParamEntry> out;
	if (!track) { return out; }

	QSet<QString> seenRel;
	auto appendModel = [&](AutomatableModel* m, const QObject* scopeRoot) {
		if (!m || isInternalOrUiModel(m)) { return; }
		const QString rel = relativeToTrack(track, m);
		if (rel.isEmpty() || seenRel.contains(rel)) { return; }
		seenRel.insert(rel);

		ParamEntry entry;
		entry.relativePath = rel;
		entry.canonicalPath = !track->uid().isEmpty()
			? QStringLiteral("@track:%1/%2").arg(track->uid(), rel)
			: QString();
		entry.key = scopedLeafKey(scopeRoot, m);
		entry.model = m;
		out.push_back(std::move(entry));
	};

	if (auto* it = dynamic_cast<InstrumentTrack*>(track))
	{
		if (Instrument* inst = it->instrument())
		{
			ensurePluginKeysDiscovered(inst);
			for (AutomatableModel* m : inst->findChildren<AutomatableModel*>())
			{
				appendModel(m, inst);
			}
		}
		if (instrumentOnly)
		{
			std::sort(out.begin(), out.end(), [](const ParamEntry& a, const ParamEntry& b) {
				return a.key < b.key;
			});
			return out;
		}
		if (it->soundShaping())
		{
			for (AutomatableModel* m : it->soundShaping()->findChildren<AutomatableModel*>())
			{
				appendModel(m, it->soundShaping());
			}
		}
	}
	else if (instrumentOnly)
	{
		return out;
	}

	for (QObject* child : track->children())
	{
		if (auto* m = qobject_cast<AutomatableModel*>(child))
		{
			appendModel(m, track);
		}
	}

	if (EffectChain* chain = trackEffectChain(track))
	{
		for (Effect* fx : chain->effects())
		{
			if (!fx) { continue; }
			ensurePluginKeysDiscovered(fx);
			const QObject* scopeRoot = fx->controls()
				? static_cast<const QObject*>(fx->controls())
				: static_cast<const QObject*>(fx);
			for (AutomatableModel* m : fx->findChildren<AutomatableModel*>())
			{
				appendModel(m, (m->parent() == fx) ? static_cast<const QObject*>(fx) : scopeRoot);
			}
		}
	}

	return out;
}

} // namespace ParamPath

} // namespace lmms
