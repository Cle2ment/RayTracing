#include "ProjectFiles.h"
#include "Import.h"

#include <windows.h>
#include <bcrypt.h>

#include <fstream>
#include <future>
#include <numbers>
#include <random>
#include <system_error>
#include <utility>

namespace studio
{
namespace fs = std::filesystem;

namespace
{
    [[noreturn]] void FileError(const char* message, const fs::path& file)
    {
        const auto error = static_cast<int>(GetLastError());
        throw std::system_error(error, std::system_category(), message + std::string(": ") + project::Utf8(file));
    }

    struct Handle
    {
        HANDLE value;
        explicit Handle(HANDLE handle) : value(handle) {}
        ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
        Handle(Handle&& other) noexcept : value(std::exchange(other.value, INVALID_HANDLE_VALUE)) {}
        Handle(const Handle&) = delete;
        Handle& operator=(const Handle&) = delete;
    };

    void CheckHash(NTSTATUS result)
    {
        if (result < 0)
            throw std::runtime_error("SHA-256 failed (NTSTATUS " + std::to_string(result) + ")");
    }

    struct Provider
    {
        BCRYPT_ALG_HANDLE handle{};
        Provider() { CheckHash(BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0)); }
        ~Provider() { BCryptCloseAlgorithmProvider(handle, 0); }
        Provider(const Provider&) = delete;
        Provider& operator=(const Provider&) = delete;
    };

    class Sha256
    {
        BCRYPT_HASH_HANDLE m_Hash{};

    public:
        Sha256()
        {
            static const Provider provider;
            CheckHash(BCryptCreateHash(provider.handle, &m_Hash, nullptr, 0, nullptr, 0, 0));
        }
        ~Sha256() { BCryptDestroyHash(m_Hash); }
        Sha256(const Sha256&) = delete;
        Sha256& operator=(const Sha256&) = delete;

        void Append(std::span<const std::uint8_t> bytes)
        {
            CheckHash(BCryptHashData(m_Hash, const_cast<PUCHAR>(bytes.data()), static_cast<ULONG>(bytes.size()), 0));
        }

        Digest Finish()
        {
            Digest digest{};
            CheckHash(BCryptFinishHash(m_Hash, digest.data(), static_cast<ULONG>(digest.size()), 0));
            return digest;
        }
    };
}

namespace project
{
    // Keep the source read-only until both the digest and the decoder/copy have
    // consumed it. glTF instead reports the bytes the asset compiler actually read.
    struct LockedFile
    {
    private:
        Handle m_File;
        bool m_DigestRead = false;

    public:
        explicit LockedFile(const fs::path& path)
            : m_File(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_SEQUENTIAL_SCAN, nullptr))
        {
            if (m_File.value == INVALID_HANDLE_VALUE)
                FileError("Cannot open asset", path);
            if (!fs::is_regular_file(path) || fs::file_size(path) > (1ull << 30))
                throw std::runtime_error("Not a regular asset up to 1 GiB: " + project::Utf8(path));
        }

        Digest ReadDigest(const fs::path& path)
        {
            if (std::exchange(m_DigestRead, true))
                throw std::logic_error("Asset digest already read: " + project::Utf8(path));
            Sha256 hash;
            std::array<std::uint8_t, 65536> buffer;
            for (;;)
            {
                DWORD count{};
                if (!ReadFile(m_File.value, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
                    FileError("Cannot read asset", path);
                if (count == 0)
                    break;
                hash.Append(std::span(buffer).first(count));
            }
            return hash.Finish();
        }
    };
}

namespace
{
    std::wstring Suffix()
    {
        std::random_device random;
        return std::to_wstring(random()) + L"-" + std::to_wstring(random());
    }
}

bool IsProject(const fs::path& file)
{
    return _wcsicmp(file.extension().c_str(), L".peanut") == 0;
}

ResourceIssue::ResourceIssue(bool sky, const Digest& version, Asset asset, const std::string& message)
    : std::runtime_error(message + ": " + project::Utf8(asset.file)), environment(sky),
      revision(version), observed(std::move(asset))
{
}

rt::ScenePacket LoadModel(Asset& source)
{
    if (_wcsicmp(source.file.extension().c_str(), L".rayscene") == 0)
    {
        project::LockedFile input(source.file);
        // The future waits on unwind before the read lease is released.
        auto decoded = std::async(std::launch::async, rt::LoadScene, source.file);
        const auto digest = input.ReadDigest(source.file);
        auto packet = decoded.get();
        source.files = {{{}, digest}};
        return packet;
    }
    return Import(source.file, &source.files);
}

std::shared_ptr<const rt::EnvironmentMap> LoadSky(Asset& source)
{
    if (source.file.empty())
    {
        constexpr float pdf = 1.f / (4.f * std::numbers::pi_v<float>);
        auto sky = std::make_shared<rt::EnvironmentMap>(rt::EnvironmentMap{1, 1, {{{0.6f, 0.6f, 0.6f}, pdf, 1, 0}}});
        source.files.clear();
        return sky;
    }
    if (_wcsicmp(source.file.extension().c_str(), L".hdr") != 0)
        throw std::invalid_argument("Expected an HDR environment");
    project::LockedFile input(source.file);
    const auto digest = input.ReadDigest(source.file);
    auto sky = std::make_shared<rt::EnvironmentMap>(rt::LoadEnvironment(source.file));
    source.files = {{{}, digest}};
    return sky;
}

namespace project
{
    std::string Utf8(const fs::path& path)
    {
        const auto text = path.generic_u8string();
        return {reinterpret_cast<const char*>(text.data()), text.size()};
    }

    fs::path RelativePath(const std::string& text)
    {
        if (text.empty() || text.size() > 32767 || text.find_first_of("\\:") != std::string::npos
            || text.find('\0') != std::string::npos || text.find("//") != std::string::npos
            || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0))
            throw std::invalid_argument("Invalid UTF-8 resource path");
        fs::path path(reinterpret_cast<const char8_t*>(text.c_str()));
        if (path.has_root_path() || !path.has_filename())
            throw std::invalid_argument("Expected a project-relative file path");
        for (const auto& part : path)
        {
            const auto& name = part.native();
            if (name.empty() || name.back() == L'.' || name.back() == L' '
                || name.find_first_of(L"<>\"|?*") != std::wstring::npos)
                throw std::invalid_argument("Unsafe project path component");
        }
        return path;
    }

    void CheckPath(const fs::path& root, const fs::path& relative)
    {
        // The caller has already rejected absolute paths, ADS and '..'. Do not
        // let a directory junction or a symlink redirect those paths elsewhere.
        auto path = root;
        for (const auto& component : relative)
        {
            path /= component;
            const DWORD attributes = GetFileAttributesW(path.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                throw std::invalid_argument("Linked resources are not portable: " + Utf8(path));
        }
    }

    Bytes ReadFileBytes(const fs::path& path)
    {
        const auto size = fs::file_size(path);
        if (!size || size > kMaxBytes)
            throw std::runtime_error("Empty or oversized project or asset manifest");
        std::ifstream stream(path, std::ios::binary);
        Bytes bytes(static_cast<std::size_t>(size));
        if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))
            || stream.peek() != EOF || stream.bad())
            throw std::runtime_error("Could not read " + Utf8(path));
        return bytes;
    }

    Digest Hash(std::span<const std::uint8_t> bytes)
    {
        Sha256 hash;
        hash.Append(bytes);
        return hash.Finish();
    }

    SaveTransaction::SaveTransaction(const fs::path& file, const Sources& sources)
        : m_File(fs::absolute(file).lexically_normal())
    {
        if (!IsProject(m_File) || m_File.relative_path().native().find(L':') != std::wstring::npos
            || file.native().find(L'\0') != std::wstring::npos || !fs::is_directory(m_File.parent_path()))
            throw std::invalid_argument("Choose a .peanut file in an existing folder");
        if (sources.revision && m_File == sources.project)
            m_Expected = sources.revision;
        else if (fs::exists(m_File))
            throw std::runtime_error("Refusing to overwrite a different or unreadable project. Choose a new file.");
    }

    SaveTransaction::~SaveTransaction()
    {
        m_Leases.clear(); // Close handles before cleaning up an unpublished bundle.
        if (!m_Directory.empty())
        {
            std::error_code ignored;
            fs::remove_all(m_Directory, ignored);
        }
    }

    Asset SaveTransaction::Bundle(const Asset& source, const char* kind)
    {
        if (source.file.empty() || source.files.empty() || !source.files.front().relative.empty())
            throw std::invalid_argument("Asset has no import manifest");
        const auto root = m_File.parent_path();
        auto result = source;
        const auto relative = source.file.lexically_relative(root);
        // Save As is a portable fork, even when both files live in one directory.
        const bool reuse = m_Expected && source.bundled && !relative.empty() && *relative.begin() != L"..";
        if (!reuse)
        {
            if (m_Directory.empty())
            {
                const auto dir = root / (L"assets-" + Suffix());
                if (!fs::create_directory(dir))
                    throw std::runtime_error("Cannot reserve project resource directory");
                m_Directory = dir;
            }
            result.file = m_Directory / kind / RelativePath(Utf8(source.file.filename()));
            result.bundled = true;
        }
        for (const auto& dependency : source.files)
        {
            const auto name = dependency.relative.empty() ? source.file.filename() : dependency.relative;
            const auto path = source.file.parent_path() / name;
            if (reuse)
                CheckPath(root, path.lexically_relative(root));
            LockedFile locked(path);
            if (locked.ReadDigest(path) != dependency.digest)
                throw std::runtime_error("Asset changed since import. Reopen it before saving: " + Utf8(path));
            // Every file referenced by the new revision stays read-only until publication.
            if (reuse)
                m_Leases.push_back(std::move(locked));
            else
            {
                const auto destination = result.file.parent_path() / name;
                fs::create_directories(destination.parent_path());
                fs::copy_file(path, destination);
                if (m_Leases.emplace_back(destination).ReadDigest(destination) != dependency.digest)
                    throw std::runtime_error("Copied asset changed while saving: " + Utf8(destination));
            }
        }
        return result;
    }

    void SaveTransaction::Publish(std::span<const std::uint8_t> bytes)
    {
        // Serialize cooperating writers and recheck the opened revision right
        // before replacement, not just when the Save As dialog returns.
        const fs::path lockPath = m_File.native() + L".lock";
        const Handle lock(CreateFileW(lockPath.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                                      FILE_FLAG_DELETE_ON_CLOSE, nullptr));
        if (lock.value == INVALID_HANDLE_VALUE)
            FileError("Cannot lock project for saving", m_File);
        const auto temp = m_File.parent_path() / (L".peanut-" + Suffix() + L".tmp");
        const auto created = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                         FILE_FLAG_WRITE_THROUGH, nullptr);
        if (created == INVALID_HANDLE_VALUE)
            FileError("Cannot create project temporary file", temp);
        try
        {
            const Handle output(created);
            DWORD written{};
            if (!WriteFile(output.value, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
                || written != bytes.size() || !FlushFileBuffers(output.value))
                FileError("Cannot write project", temp);
            if (m_Expected && Hash(ReadFileBytes(m_File)) != *m_Expected)
                throw std::runtime_error("Project changed on disk. Save to a new file or reopen the project.");
        }
        catch (...)
        {
            std::error_code ignored;
            fs::remove(temp, ignored);
            throw;
        }
        if (!MoveFileExW(temp.c_str(), m_File.c_str(), MOVEFILE_WRITE_THROUGH
            | (m_Expected ? MOVEFILE_REPLACE_EXISTING : 0)))
        {
            const auto error = static_cast<int>(GetLastError());
            std::error_code ignored;
            fs::remove(temp, ignored);
            throw std::system_error(error, std::system_category(), "Cannot publish project");
        }
        m_Directory.clear();
    }
}
}
