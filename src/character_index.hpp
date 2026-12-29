#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Geometry/AABox.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

namespace simplegl::detail {

// A broad phase for Jolt virtual characters. X and Z each use a strip of
// repeating buckets. Intersecting their masks finds nearby slots, and an
// exact box test rejects aliases and characters on other floors. Querying
// the masks in slot order preserves Jolt's contact order across platforms.
class CharacterIndex {
    using Mask = std::uint64_t;
    static constexpr unsigned slots = 64;
    static constexpr unsigned buckets = 128;
    using Axis = std::array<Mask, buckets>;

    struct Span {
        int first = 0, last = -1;
        bool operator==(const Span&) const = default;

        static Span cover(float low, float high) {
            // Keep float-to-int conversions bounded even for huge worlds.
            // A full period, or an extreme coordinate, visits every bucket.
            if (!(low > -1e9f && high < 1e9f)) return {0, buckets - 1};
            const int begin = int(std::floor(low * .25f));
            const int end = int(std::floor(high * .25f));
            return {begin, std::min(end, begin + int(buckets) - 1)};
        }

        void toggle(Axis& axis, Mask bit) const {
            for (int i = first; i <= last; ++i) axis[unsigned(i) % buckets] ^= bit;
        }

        Mask query(const Axis& axis) const {
            Mask found = axis[unsigned(first) % buckets];
            for (int i = first + 1; i <= last; ++i) found |= axis[unsigned(i) % buckets];
            return found;
        }
    };

    struct Page { Axis x{}, z{}; };
    struct Entry {
        JPH::AABox box;
        Span x, z;

        Entry() = default;
        explicit Entry(const JPH::AABox& b)
            : box(b), x(Span::cover(b.mMin.GetX(), b.mMax.GetX())),
              z(Span::cover(b.mMin.GetZ(), b.mMax.GetZ())) {}
    };

    std::vector<Entry> entries;
    std::vector<Page> pages;

    void replace(std::size_t slot, const Entry& next) {
        auto& entry = entries[slot];
        auto& page = pages[slot / slots];
        const auto bit = Mask{1} << (slot % slots);
        // Most steps change only the precise bounds, leaving both masks intact.
        if (entry.x != next.x) {
            entry.x.toggle(page.x, bit);
            next.x.toggle(page.x, bit);
        }
        if (entry.z != next.z) {
            entry.z.toggle(page.z, bit);
            next.z.toggle(page.z, bit);
        }
        entry = next;
    }

public:
    void add() {
        if (entries.size() / slots == pages.size()) pages.emplace_back();
        entries.emplace_back();
    }

    const JPH::AABox& bounds(std::size_t slot) const { return entries[slot].box; }

    void update(std::size_t slot, const JPH::AABox& bounds) {
        replace(slot, Entry(bounds));
    }

    void remove(std::size_t slot) {
        for (auto i = slot; i + 1 < entries.size(); ++i) replace(i, entries[i + 1]);
        replace(entries.size() - 1, {});
        entries.pop_back();
        if (entries.size() % slots == 0) pages.pop_back();
    }

    template<class Visit>
    void overlaps(const JPH::AABox& bounds, Visit visit) const {
        const Entry sweep(bounds);
        std::size_t base = 0;
        for (const auto& page : pages) {
            Mask mask = sweep.x.query(page.x) & sweep.z.query(page.z);
            while (mask) {
                const auto slot = base + unsigned(std::countr_zero(mask));
                if (entries[slot].box.Overlaps(bounds)) visit(slot);
                mask &= mask - 1;
            }
            base += slots;
        }
    }
};

} // namespace simplegl::detail
