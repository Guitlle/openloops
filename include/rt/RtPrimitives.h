/*
 * RtPrimitives.h - Shared header-only real-time concurrency primitives for OpenLoops Studio
 *
 * Copyright (c) 2026 OpenLoops Studio
 *
 * Allocation-free, lock-free building blocks for RT audio <-> UI/main thread communication:
 *  - rt::SeqlockRing<T, Capacity>: multi-writer/multi-reader rolling history ring with torn-read protection
 *  - rt::SpscRing<T, Capacity>: single-producer single-consumer bounded lock-free queue
 *  - rt::Snapshot<T>: atomic immutable pointer publish with epoch-based main-thread reclamation
 */

#ifndef OPENLOOPS_RT_PRIMITIVES_H
#define OPENLOOPS_RT_PRIMITIVES_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace lmms::rt
{

/**
 * Lock-free rolling ring buffer with per-slot seqlock protection.
 * Writers never block (RT-safe); readers verify each slot's sequence counter
 * so torn structs/pointers are never observed even under concurrent writes.
 */
template <typename T, size_t Capacity>
class SeqlockRing
{
	static_assert((Capacity & (Capacity - 1)) == 0 && Capacity >= 2,
		"SeqlockRing Capacity must be a power of two >= 2");
	static_assert(std::is_trivially_copyable_v<T>,
		"SeqlockRing element type must be trivially copyable");

public:
	static constexpr size_t kCapacity = Capacity;
	static constexpr uint64_t kMask = static_cast<uint64_t>(Capacity - 1);

	SeqlockRing() noexcept
	{
		for (auto& s : m_seq) { s.store(0, std::memory_order_relaxed); }
	}

	//! RT-safe, wait-free write of the next item into the rolling ring.
	void push(const T& value) noexcept
	{
		const uint64_t w = m_writeCount.fetch_add(1, std::memory_order_acq_rel);
		const size_t idx = static_cast<size_t>(w & kMask);
		const uint64_t prev = m_seq[idx].load(std::memory_order_relaxed);
		m_seq[idx].store(prev | 1ull, std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_release);
		m_slots[idx] = value;
		m_seq[idx].store((prev + 2ull) & ~1ull, std::memory_order_release);
	}

	//! Total monotonic write count published so far.
	uint64_t writeCount() const noexcept
	{
		return m_writeCount.load(std::memory_order_acquire);
	}

	//! Torn-read-free copy of an absolute index in [0, writeCount()).
	//! Returns false if the slot is actively being overwritten.
	bool tryRead(uint64_t absIndex, T& out, int maxAttempts = 3) const noexcept
	{
		const size_t idx = static_cast<size_t>(absIndex & kMask);
		for (int attempt = 0; attempt < maxAttempts; ++attempt)
		{
			const uint64_t s1 = m_seq[idx].load(std::memory_order_acquire);
			if (s1 & 1ull) { continue; }
			const T copy = m_slots[idx];
			std::atomic_thread_fence(std::memory_order_acquire);
			const uint64_t s2 = m_seq[idx].load(std::memory_order_relaxed);
			if (s1 == s2)
			{
				out = copy;
				return true;
			}
		}
		return false;
	}

	//! Main-thread in-place transform across all slots, safely bracketed per-slot.
	template <typename Fn>
	void transformAll(Fn&& fn) noexcept
	{
		for (size_t idx = 0; idx < Capacity; ++idx)
		{
			const uint64_t prev = m_seq[idx].load(std::memory_order_relaxed);
			m_seq[idx].store(prev | 1ull, std::memory_order_relaxed);
			std::atomic_thread_fence(std::memory_order_release);
			fn(m_slots[idx]);
			m_seq[idx].store((prev + 2ull) & ~1ull, std::memory_order_release);
		}
	}

	//! Reset write counter and zero all slots (call from main thread when idle/clearing).
	void clear() noexcept
	{
		m_writeCount.store(0, std::memory_order_release);
		transformAll([](T& slot) { slot = T{}; });
	}

private:
	std::array<T, Capacity> m_slots{};
	std::array<std::atomic<uint64_t>, Capacity> m_seq{};
	alignas(64) std::atomic<uint64_t> m_writeCount{0};
};

/**
 * Single-Producer Single-Consumer bounded lock-free ring buffer.
 * Zero allocations; acquire/release memory ordering.
 */
template <typename T, size_t Capacity>
class SpscRing
{
	static_assert((Capacity & (Capacity - 1)) == 0 && Capacity >= 2,
		"SpscRing Capacity must be a power of two >= 2");

public:
	static constexpr size_t kCapacity = Capacity;
	static constexpr size_t kMask = Capacity - 1;

	bool push(const T& item) noexcept
	{
		const size_t w = m_write.load(std::memory_order_relaxed);
		const size_t next = (w + 1) & kMask;
		if (next == m_read.load(std::memory_order_acquire))
		{
			return false; // Full
		}
		m_buf[w] = item;
		m_write.store(next, std::memory_order_release);
		return true;
	}

	bool pop(T& out) noexcept
	{
		const size_t r = m_read.load(std::memory_order_relaxed);
		if (r == m_write.load(std::memory_order_acquire))
		{
			return false; // Empty
		}
		out = m_buf[r];
		m_read.store((r + 1) & kMask, std::memory_order_release);
		return true;
	}

	bool empty() const noexcept
	{
		return m_read.load(std::memory_order_acquire) == m_write.load(std::memory_order_acquire);
	}

	void clear() noexcept
	{
		m_read.store(m_write.load(std::memory_order_acquire), std::memory_order_release);
	}

private:
	std::array<T, Capacity> m_buf{};
	alignas(64) std::atomic<size_t> m_write{0};
	alignas(64) std::atomic<size_t> m_read{0};
};

/**
 * Atomic immutable snapshot publisher with epoch-based deferred reclamation.
 * Main thread calls publish(std::shared_ptr<const T>) and collect();
 * RT audio thread calls acquireRT() + advanceEpochRT() without locking or allocating.
 */
template <typename T>
class Snapshot
{
public:
	const T* acquireRT() const noexcept
	{
		return m_active.load(std::memory_order_acquire);
	}

	void advanceEpochRT() noexcept
	{
		m_rtEpoch.fetch_add(1, std::memory_order_release);
	}

	void publish(std::shared_ptr<const T> next)
	{
		const T* raw = next.get();
		std::shared_ptr<const T> prev = std::move(m_owned);
		m_owned = std::move(next);
		m_active.store(raw, std::memory_order_release);
		if (prev)
		{
			const uint64_t safeEpoch = m_rtEpoch.load(std::memory_order_acquire) + 2ull;
			m_retired.push_back(Retired{ std::move(prev), safeEpoch });
		}
		collect();
	}

	void collect()
	{
		if (m_retired.empty()) { return; }
		const uint64_t cur = m_rtEpoch.load(std::memory_order_acquire);
		size_t writeIdx = 0;
		for (size_t i = 0; i < m_retired.size(); ++i)
		{
			if (cur < m_retired[i].safeEpoch)
			{
				if (writeIdx != i) { m_retired[writeIdx] = std::move(m_retired[i]); }
				++writeIdx;
			}
		}
		m_retired.resize(writeIdx);
	}

	void clearNow()
	{
		m_active.store(nullptr, std::memory_order_release);
		m_owned.reset();
		m_retired.clear();
	}

	size_t retiredCount() const noexcept { return m_retired.size(); }

private:
	struct Retired
	{
		std::shared_ptr<const T> ptr;
		uint64_t safeEpoch = 0;
	};

	std::atomic<const T*> m_active{nullptr};
	std::atomic<uint64_t> m_rtEpoch{0};
	std::shared_ptr<const T> m_owned;
	std::vector<Retired> m_retired;
};

} // namespace lmms::rt

#endif // OPENLOOPS_RT_PRIMITIVES_H
