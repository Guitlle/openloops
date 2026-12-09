/*
 * DelayLine.h - Zero-allocation (steady-state) stereo FIFO delay line for DAG PDC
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

#ifndef OPENLOOPS_DELAY_LINE_H
#define OPENLOOPS_DELAY_LINE_H

#include <algorithm>
#include <cmath>
#include <vector>

#include "LmmsTypes.h"
#include "SampleFrame.h"

namespace lmms
{

/**
 * Sample-accurate stereo FIFO delay line used for Automatic Plugin Delay Compensation (PDC).
 *
 * - Fast path when delay == 0 (no ringbuffer touch).
 * - Tracks remaining non-zero tail samples so silent inputs still flush buffered audio.
 */
class DelayLine
{
public:
	DelayLine() = default;

	void setDelay(f_cnt_t delaySamples)
	{
		delaySamples = std::max<f_cnt_t>(0, delaySamples);
		if (delaySamples == m_delay) { return; }

		m_delay = delaySamples;
		if (m_delay == 0)
		{
			m_writePos = 0;
			m_nonZeroRemaining = 0;
			return;
		}

		// Allocate/grow buffer if needed; clear stale samples on latency change
		if (static_cast<f_cnt_t>(m_ring.size()) < m_delay)
		{
			m_ring.assign(static_cast<size_t>(m_delay), SampleFrame{0.0f, 0.0f});
		}
		else
		{
			std::fill(m_ring.begin(), m_ring.begin() + m_delay, SampleFrame{0.0f, 0.0f});
		}
		m_writePos = 0;
		m_nonZeroRemaining = 0;
	}

	f_cnt_t delaySamples() const { return m_delay; }

	bool hasBufferedSignal() const { return m_delay > 0 && m_nonZeroRemaining > 0; }

	void clear()
	{
		std::fill(m_ring.begin(), m_ring.end(), SampleFrame{0.0f, 0.0f});
		m_writePos = 0;
		m_nonZeroRemaining = 0;
	}

	//! Process `frames` stereo frames from `in` to `out` (in-place safe: in == out allowed).
	void process(const SampleFrame* in, SampleFrame* out, f_cnt_t frames)
	{
		if (frames <= 0) { return; }

		if (m_delay == 0)
		{
			if (in != out)
			{
				std::copy_n(in, static_cast<size_t>(frames), out);
			}
			return;
		}

		const size_t ringLen = static_cast<size_t>(m_delay);
		for (f_cnt_t i = 0; i < frames; ++i)
		{
			const SampleFrame incoming = in[i];
			const SampleFrame delayed = m_ring[m_writePos];
			m_ring[m_writePos] = incoming;
			out[i] = delayed;

			if (++m_writePos >= ringLen) { m_writePos = 0; }

			if (incoming[0] != 0.0f || incoming[1] != 0.0f)
			{
				m_nonZeroRemaining = m_delay;
			}
			else if (m_nonZeroRemaining > 0)
			{
				--m_nonZeroRemaining;
			}
		}
	}

private:
	f_cnt_t m_delay = 0;
	size_t m_writePos = 0;
	f_cnt_t m_nonZeroRemaining = 0;
	std::vector<SampleFrame> m_ring;
};

} // namespace lmms

#endif // OPENLOOPS_DELAY_LINE_H
