#pragma once

#include "Project.h"

#include <span>
#include <vector>

namespace studio::project
{
    using Bytes = std::vector<std::uint8_t>;
    inline constexpr std::size_t kMaxBytes = 128u << 20;

    std::string Utf8(const std::filesystem::path& path);
    std::filesystem::path RelativePath(const std::string& text);
    void CheckPath(const std::filesystem::path& root, const std::filesystem::path& relative);
    std::vector<Dependency> ReadDependencies(const std::filesystem::path& path);
    Bytes ReadFileBytes(const std::filesystem::path& path);
    Digest Hash(std::span<const std::uint8_t> bytes);

    struct LockedFile;

    // New resources live in a private directory beside the destination. No file
    // reachable from a previously committed project is ever changed in place.
    class SaveTransaction
    {
    public:
        SaveTransaction(const std::filesystem::path& file, const Sources& sources);
        ~SaveTransaction();
        SaveTransaction(const SaveTransaction&) = delete;
        SaveTransaction& operator=(const SaveTransaction&) = delete;

        Asset Bundle(const Asset& source, const char* kind);
        void Publish(std::span<const std::uint8_t> bytes);
        const std::filesystem::path& File() const { return m_File; }

    private:
        std::filesystem::path m_File, m_Directory;
        std::optional<Digest> m_Expected;
        std::vector<LockedFile> m_Leases;
    };
}
