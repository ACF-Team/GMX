#include "gmx/mirror/shadow_table.h"

#include "gmx/mirror/mirror.h"

namespace gmx::mirror
{
	void ShadowTable::OnDivergence(DivergenceHandler handler)
	{
		onDivergence_ = std::move(handler);
	}

	void ShadowTable::Track(math::Vector3f* mirror, const Field& field, const void* owner)
	{
		Forget(mirror);
		entries_[mirror] = Entry{.value = Widen(*mirror), .seen = *mirror, .field = &field, .owner = owner};
		byOwner_.emplace(owner, mirror);
	}

	void ShadowTable::Forget(math::Vector3f* mirror)
	{
		auto* entry = entries_.Find(mirror);
		if (!entry)
			return;

		auto [begin, end] = byOwner_.equal_range(entry->owner);
		for (auto it = begin; it != end; ++it)
		{
			if (it->second == mirror)
			{
				byOwner_.erase(it);
				break;
			}
		}
		entries_.Erase(mirror);
	}

	void ShadowTable::ForgetOwner(const void* owner)
	{
		auto [begin, end] = byOwner_.equal_range(owner);
		for (auto it = begin; it != end; ++it)
			entries_.Erase(it->second);
		byOwner_.erase(owner);
	}

	bool ShadowTable::Tracks(const math::Vector3f* mirror) const
	{
		return entries_.Find(mirror) != nullptr;
	}

	math::Vector3d ShadowTable::Read(math::Vector3f* mirror)
	{
		auto* entry = entries_.Find(mirror);
		if (!entry)
			return Widen(*mirror);

		std::size_t diverged = 0;
		Resolve(mirror, *entry, diverged);
		return entry->value;
	}

	void ShadowTable::Write(math::Vector3f* mirror, const math::Vector3d& value)
	{
		auto* entry = entries_.Find(mirror);
		if (!entry)
		{
			*mirror = Narrow(value);
			return;
		}
		Store(entry->value, *mirror, value);
		entry->seen = *mirror;
	}

	void ShadowTable::Accept(math::Vector3f* mirror, const math::Vector3d& value)
	{
		auto* entry = entries_.Find(mirror);
		if (!entry)
			return;
		entry->value = value;
		entry->seen = *mirror;
	}

	void ShadowTable::Expect(math::Vector3f* mirror, const math::Vector3f& written, const math::Vector3d& value)
	{
		auto* entry = entries_.Find(mirror);
		if (!entry)
			return;
		// the write won't change the float
		if (SameBits(written, entry->seen) && SameBits(*mirror, entry->seen))
		{
			entry->value = value;
			entry->expected.reset();
			return;
		}
		entry->expected = std::pair{written, value};
	}

	std::size_t ShadowTable::Sweep()
	{
		std::size_t diverged = 0;
		for (auto& [mirror, entry] : entries_)
			Resolve(static_cast<math::Vector3f*>(const_cast<void*>(mirror)), entry, diverged);
		return diverged;
	}

	void ShadowTable::Resolve(math::Vector3f* mirror, Entry& entry, std::size_t& diverged)
	{
		if (SameBits(*mirror, entry.seen))
			return;

		auto expected = std::exchange(entry.expected, std::nullopt);
		if (expected && SameBits(*mirror, expected->first))
		{
			entry.value = expected->second;
			entry.seen = *mirror;
			return;
		}

		auto before = entry.value;
		entry.value = Widen(*mirror);
		entry.seen = *mirror;

		++diverged;
		if (onDivergence_)
		{
			onDivergence_({.mirror = mirror, .field = entry.field, .owner = entry.owner, .before = before,
				.written = *mirror});
		}
	}
}
