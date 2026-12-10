/*
 * Metronome.cpp
 *
 * Copyright (c) 2024 saker
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "Metronome.h"

#include "Engine.h"
#include "Sample.h"
#include "SampleBuffer.h"
#include "SamplePlayHandle.h"

namespace lmms {

void Metronome::preloadSamples()
{
	if (!m_accentBuffer)
	{
		m_accentBuffer = SampleBuffer::fromFile("misc/metronome02.ogg");
	}
	if (!m_beatBuffer)
	{
		m_beatBuffer = SampleBuffer::fromFile("misc/metronome01.ogg");
	}
}

void Metronome::processTick(int currentTick, int ticksPerBar, int beatsPerBar, size_t bufferOffset, bool forceActive)
{
	if (beatsPerBar <= 0) { return; }
	const auto ticksPerBeat = ticksPerBar / beatsPerBar;
	if (ticksPerBeat <= 0 || currentTick % ticksPerBeat != 0 || (!m_active.load(std::memory_order_relaxed) && !forceActive)) { return; }

	const bool isAccent = (currentTick % ticksPerBar == 0);
	const auto& cachedBuf = isAccent ? m_accentBuffer : m_beatBuffer;
	SamplePlayHandle* handle = cachedBuf
		? new SamplePlayHandle(new Sample(cachedBuf), true)
		: new SamplePlayHandle(isAccent ? "misc/metronome02.ogg" : "misc/metronome01.ogg");
	handle->setOffset(bufferOffset);
	Engine::audioEngine()->addPlayHandle(handle);
}

} // namespace lmms
