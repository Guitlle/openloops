/*
 * FolderTrack.cpp - Collapsible Song Editor Folder / Bus Track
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

#include "FolderTrack.h"

#include <QDomElement>
#include <atomic>

#include "Engine.h"
#include "FolderTrackView.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "MixerView.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TrackContainer.h"

namespace lmms
{

namespace
{
std::atomic<int> s_nextFolderId{1};
} // namespace

int FolderTrack::allocateNextFolderId()
{
	return s_nextFolderId.fetch_add(1, std::memory_order_relaxed);
}

QColor FolderTrack::defaultColorForId(int id)
{
	static const QColor kPalette[5] = {
		QColor(56, 189, 248),  // Sky Cyan
		QColor(245, 158, 11),  // Amber
		QColor(16, 185, 129),  // Emerald
		QColor(167, 139, 250), // Violet
		QColor(251, 113, 133)  // Rose
	};
	return kPalette[static_cast<size_t>(std::max(0, id - 1)) % 5];
}

FolderTrack::FolderTrack(TrackContainer* tc)
	: Track(Type::Folder, tc)
	, m_ownFolderId(allocateNextFolderId())
	, m_busChannelModel(0, 0, 256, this, tr("Bus Channel"))
	, m_accentColor(defaultColorForId(m_ownFolderId))
{
	setName(tr("Folder Bus %1").arg(m_ownFolderId));
	connect(&m_busChannelModel, &IntModel::dataChanged, this, &FolderTrack::onBusChannelModelChanged);
	connect(&m_mutedModel, &BoolModel::dataChanged, this, &FolderTrack::onMuteChanged);
	connect(&m_soloModel, &BoolModel::dataChanged, this, &FolderTrack::onSoloChanged);
	connect(this, &Track::nameChanged, this, &FolderTrack::onNameChanged);
}

FolderTrack::~FolderTrack()
{
	ungroupAllChildren();
}

gui::TrackView* FolderTrack::createView(gui::TrackContainerView* tcv)
{
	return new gui::FolderTrackView(this, tcv);
}

void FolderTrack::setExpanded(bool expanded)
{
	if (m_expanded == expanded) { return; }
	m_expanded = expanded;
	emit folderStateChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void FolderTrack::setBusChannel(int channel)
{
	const int maxCh = Engine::mixer() ? std::max(0, Engine::mixer()->numChannels() - 1) : 256;
	m_busChannelModel.setValue(std::clamp(channel, 0, std::max(maxCh, channel)));
}

void FolderTrack::setAccentColor(const QColor& color)
{
	if (!color.isValid() || m_accentColor == color) { return; }
	m_accentColor = color;
	emit folderStateChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

std::vector<Track*> FolderTrack::childTracks() const
{
	std::vector<Track*> children;
	const TrackContainer* tc = trackContainer();
	if (!tc || m_ownFolderId <= 0) { return children; }
	for (Track* t : tc->tracks())
	{
		if (t && t != this && t->folderId() == m_ownFolderId)
		{
			children.push_back(t);
		}
	}
	return children;
}

void FolderTrack::addChildTrack(Track* track, bool routeToBus)
{
	if (!track || track == this || track->type() == Type::Folder) { return; }
	const int prevFolderId = track->folderId();
	if (prevFolderId > 0 && prevFolderId != m_ownFolderId)
	{
		if (auto* prevFolder = findByFolderId(trackContainer(), prevFolderId))
		{
			prevFolder->removeChildTrack(track);
		}
	}
	track->setFolderId(m_ownFolderId);

	const int ch = busChannel();
	if (routeToBus && ch > 0)
	{
		if (auto* it = dynamic_cast<InstrumentTrack*>(track))
		{
			it->mixerChannelModel()->setValue(ch);
		}
		else if (auto* st = dynamic_cast<SampleTrack*>(track))
		{
			st->mixerChannelModel()->setValue(ch);
		}
	}
	emit folderStateChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void FolderTrack::removeChildTrack(Track* track)
{
	if (!track || track->folderId() != m_ownFolderId) { return; }
	track->setFolderId(0);
	emit folderStateChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void FolderTrack::ungroupAllChildren()
{
	bool any = false;
	for (Track* child : childTracks())
	{
		if (child)
		{
			child->setFolderId(0);
			any = true;
		}
	}
	if (any)
	{
		emit folderStateChanged();
	}
}

int FolderTrack::ensureBusChannel()
{
	if (busChannel() > 0) { return busChannel(); }
	Mixer* mixer = Engine::mixer();
	if (!mixer) { return 0; }
	const int chIdx = (gui::getGUI() && gui::getGUI()->mixerView())
		? gui::getGUI()->mixerView()->addNewChannel()
		: mixer->createChannel();
	if (chIdx > 0 && chIdx < mixer->numChannels())
	{
		if (auto* ch = mixer->mixerChannel(chIdx))
		{
			ch->m_name = name();
		}
		if (gui::getGUI() && gui::getGUI()->mixerView())
		{
			gui::getGUI()->mixerView()->refreshDisplay();
		}
		setBusChannel(chIdx);
	}
	return chIdx;
}

FolderTrack* FolderTrack::findByFolderId(const TrackContainer* tc, int folderId)
{
	if (!tc || folderId <= 0) { return nullptr; }
	for (Track* t : tc->tracks())
	{
		if (auto* ft = dynamic_cast<FolderTrack*>(t); ft && ft->ownFolderId() == folderId)
		{
			return ft;
		}
	}
	return nullptr;
}

void FolderTrack::onBusChannelModelChanged()
{
	const int ch = busChannel();
	if (ch > 0 && Engine::mixer() && ch < Engine::mixer()->numChannels())
	{
		if (auto* mc = Engine::mixer()->mixerChannel(ch))
		{
			mc->m_name = name();
		}
	}
	emit busChannelChanged(ch);
	emit folderStateChanged();
}

void FolderTrack::onMuteChanged()
{
	if (m_syncingBus) { return; }
	m_syncingBus = true;
	const bool muted = isMuted();
	const int ch = busChannel();
	if (ch > 0 && Engine::mixer() && ch < Engine::mixer()->numChannels())
	{
		if (auto* mc = Engine::mixer()->mixerChannel(ch))
		{
			mc->m_muteModel.setValue(muted);
		}
	}
	else
	{
		for (Track* child : childTracks())
		{
			if (child) { child->setMuted(muted); }
		}
	}
	m_syncingBus = false;
}

void FolderTrack::onSoloChanged()
{
	if (m_syncingBus) { return; }
	m_syncingBus = true;
	const bool solo = isSolo();
	const int ch = busChannel();
	if (ch > 0 && Engine::mixer() && ch < Engine::mixer()->numChannels())
	{
		if (auto* mc = Engine::mixer()->mixerChannel(ch))
		{
			mc->m_soloModel.setValue(solo);
		}
	}
	m_syncingBus = false;
}

void FolderTrack::onNameChanged()
{
	const int ch = busChannel();
	if (ch > 0 && Engine::mixer() && ch < Engine::mixer()->numChannels())
	{
		if (auto* mc = Engine::mixer()->mixerChannel(ch))
		{
			mc->m_name = name();
		}
	}
}

void FolderTrack::saveTrackSpecificSettings(QDomDocument& /*doc*/, QDomElement& parent, bool /*presetMode*/)
{
	parent.setAttribute(QStringLiteral("own_folder_id"), m_ownFolderId);
	parent.setAttribute(QStringLiteral("folder_expanded"), m_expanded ? 1 : 0);
	parent.setAttribute(QStringLiteral("bus_channel"), busChannel());
	if (m_accentColor.isValid())
	{
		parent.setAttribute(QStringLiteral("folder_color"), m_accentColor.name());
	}
}

void FolderTrack::loadTrackSpecificSettings(const QDomElement& elem)
{
	if (elem.hasAttribute(QStringLiteral("own_folder_id")))
	{
		const int loadedId = elem.attribute(QStringLiteral("own_folder_id")).toInt();
		if (loadedId > 0)
		{
			m_ownFolderId = loadedId;
			int cur = s_nextFolderId.load(std::memory_order_relaxed);
			while (cur <= loadedId && !s_nextFolderId.compare_exchange_weak(cur, loadedId + 1, std::memory_order_relaxed))
			{
			}
		}
	}
	m_expanded = elem.attribute(QStringLiteral("folder_expanded"), QStringLiteral("1")).toInt() != 0;
	m_busChannelModel.setValue(elem.attribute(QStringLiteral("bus_channel"), QStringLiteral("0")).toInt());
	if (const QString colStr = elem.attribute(QStringLiteral("folder_color")); !colStr.isEmpty())
	{
		const QColor c(colStr);
		if (c.isValid()) { m_accentColor = c; }
	}
	emit folderStateChanged();
}

} // namespace lmms
