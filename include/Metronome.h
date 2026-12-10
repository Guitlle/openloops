/*
 * Metronome.h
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

#ifndef LMMS_METRONOME_H
#define LMMS_METRONOME_H

#include <atomic>
#include <cstddef>
#include <memory>

namespace lmms {
class SampleBuffer;

class Metronome
{
public:
	bool active() const { return m_active.load(std::memory_order_relaxed); }
	void setActive(bool active) { m_active.store(active, std::memory_order_relaxed); }

	//! Pre-load metronome click samples on the main thread so processTick() never does disk I/O on the RT thread.
	void preloadSamples();

	void processTick(int currentTick, int ticksPerBar, int beatsPerBar, size_t bufferOffset, bool forceActive = false);

private:
	std::atomic<bool> m_active{false};
	std::shared_ptr<const SampleBuffer> m_accentBuffer;
	std::shared_ptr<const SampleBuffer> m_beatBuffer;
};
} // namespace lmms

#endif // LMMS_METRONOME_H
