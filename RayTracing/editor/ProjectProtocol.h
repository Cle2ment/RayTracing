#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>

namespace studio::project
{
    inline constexpr std::uint32_t kVersion = 1;

    struct Identity
    {
        std::uint64_t id{}, source{}, parent{};

        bool operator==(const Identity&) const = default;
    };

    // The caller checks the asset hierarchy and collisions with group/camera IDs.
    // Use a single ordered index to bound validation to O(n log n), even for hostile IDs.
    inline bool Accept(std::uint32_t version, std::span<const Identity> imported,
        std::span<const Identity> saved, bool resourcesMatch)
    {
        if (version != kVersion || !resourcesMatch || imported.empty()
            || saved.size() < imported.size())
            return false;

        std::map<std::uint64_t, std::size_t> byId;
        for (std::size_t i = 0; i < imported.size(); ++i)
        {
            const auto& original = imported[i];
            if (original.id == 0 || original.source != original.id || original.parent == original.id
                || saved[i] != original || !byId.emplace(original.id, i).second)
                return false;
        }
        for (std::size_t i = imported.size(); i < saved.size(); ++i)
        {
            const auto& copy = saved[i];
            const auto source = byId.find(copy.source);
            if (copy.id == 0 || copy.parent == copy.id || source == byId.end()
                || source->second >= imported.size() || copy.parent != imported[source->second].parent
                || !byId.emplace(copy.id, i).second)
                return false;
        }
        return true;
    }

    // The record on disk is id, source, then parent, each eight little-endian bytes.
    inline constexpr std::array<std::uint8_t, 24> Encode(Identity value)
    {
        std::array<std::uint8_t, 24> bytes{};
        const std::array fields{value.id, value.source, value.parent};
        for (std::size_t field = 0; field < fields.size(); ++field)
            for (std::size_t byte = 0; byte < 8; ++byte)
                bytes[field * 8 + byte] = static_cast<std::uint8_t>(fields[field] >> (8 * byte));
        return bytes;
    }

    inline constexpr Identity Decode(std::span<const std::uint8_t, 24> bytes)
    {
        std::array<std::uint64_t, 3> fields{};
        for (std::size_t field = 0; field < fields.size(); ++field)
            for (std::size_t byte = 0; byte < 8; ++byte)
                fields[field] |= std::uint64_t{bytes[field * 8 + byte]} << (8 * byte);
        return {fields[0], fields[1], fields[2]};
    }
}
