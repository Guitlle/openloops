/*
 * LockFreeRingQueue.h - Bounded lock-free MPSC ring queue for RT audio threads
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

#ifndef OPENLOOPS_LOCK_FREE_RING_QUEUE_H
#define OPENLOOPS_LOCK_FREE_RING_QUEUE_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace lmms
{

/**
 * Bounded lock-free multi-producer, single-consumer (MPSC) ring queue
 * (Vyukov sequence-numbered slot algorithm).
 *
 * - Zero heap allocations after construction.
 * - tryPush(): lock-free, safe from multiple concurrent producer threads.
 * - tryPop(): wait-free, single-consumer (safe on real-time audio threads).
 */
template <typename T, size_t Capacity>
class LockFreeRingQueue
{
	static_assert((Capacity & (Capacity - 1)) == 0 && Capacity >= 2,
		"LockFreeRingQueue Capacity must be a power of 2 >= 2");

public:
	LockFreeRingQueue() noexcept
	{
		for (size_t i = 0; i < Capacity; ++i)
		{
			m_slots[i].sequence.store(i, std::memory_order_relaxed);
		}
	}

	LockFreeRingQueue(const LockFreeRingQueue&) = delete;
	LockFreeRingQueue& operator=(const LockFreeRingQueue&) = delete;

	//! Lock-free push (multi-producer safe). Returns false if the queue is full.
	bool tryPush(const T& item) noexcept
	{
		size_t pos = m_writePos.load(std::memory_order_relaxed);
		for (;;)
		{
			Slot& slot = m_slots[pos & kMask];
			const size_t seq = slot.sequence.load(std::memory_order_acquire);
			const intptr_t diff = static_cast<intptr_t>(seq) - static_cast<intptr_t>(pos);
			if (diff == 0)
			{
				if (m_writePos.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed))
				{
					slot.data = item;
					slot.sequence.store(pos + 1, std::memory_order_release);
					return true;
				}
			}
			else if (diff < 0)
			{
				return false;
			}
			else
			{
				pos = m_writePos.load(std::memory_order_relaxed);
			}
		}
	}

	//! Wait-free pop (single-consumer safe; never blocks or allocates).
	bool tryPop(T& out) noexcept
	{
		const size_t pos = m_readPos.load(std::memory_order_relaxed);
		Slot& slot = m_slots[pos & kMask];
		const size_t seq = slot.sequence.load(std::memory_order_acquire);
		const intptr_t diff = static_cast<intptr_t>(seq) - static_cast<intptr_t>(pos + 1);
		if (diff < 0)
		{
			return false;
		}
		out = slot.data;
		m_readPos.store(pos + 1, std::memory_order_relaxed);
		slot.sequence.store(pos + Capacity, std::memory_order_release);
		return true;
	}

	static constexpr size_t capacity() noexcept { return Capacity; }

private:
	static constexpr size_t kMask = Capacity - 1;

	struct Slot
	{
		std::atomic<size_t> sequence{0};
		T data{};
	};

	alignas(64) std::atomic<size_t> m_writePos{0};
	alignas(64) std::atomic<size_t> m_readPos{0};
	std::array<Slot, Capacity> m_slots{};
};

} // namespace lmms

#endif // OPENLOOPS_LOCK_FREE_RING_QUEUE_H
