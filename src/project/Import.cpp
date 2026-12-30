#include "Import.h"
#include "ProjectFiles.h"

#include <windows.h>

#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>

namespace studio
{
namespace
{
namespace fs = std::filesystem;

[[noreturn]] void ThrowWin32(const char* operation)
{
    const DWORD error = GetLastError();
    throw std::system_error(static_cast<int>(error), std::system_category(), operation);
}

struct CloseWinHandle
{
    void operator()(void* handle) const { CloseHandle(handle); }
};

struct ImportWorkspace
{
    fs::path directory;
    fs::path output, manifest;

    ImportWorkspace()
    {
        const auto temp = fs::temp_directory_path();
        std::random_device random;
        for (unsigned attempt = 0; attempt < 32; ++attempt)
        {
            const auto first = random(), second = random();
            directory = temp / (L"peanut-import-" + std::to_wstring(first) + L"-" + std::to_wstring(second));
            output = directory / L"scene.rayscene";
            manifest = directory / L"scene.deps";
            std::error_code error;
            if (fs::create_directory(directory, error))
                return;
            if (error && error != std::errc::file_exists)
                throw fs::filesystem_error("Create import workspace", directory, error);
        }
        throw std::runtime_error("Could not create a unique import workspace");
    }

    ~ImportWorkspace()
    {
        std::error_code ignored;
        fs::remove(output, ignored);
        fs::remove(manifest, ignored);
        fs::remove(directory, ignored);
    }
    ImportWorkspace(const ImportWorkspace&) = delete;
    ImportWorkspace& operator=(const ImportWorkspace&) = delete;
};

std::wstring QuoteArgument(const std::wstring& argument)
{
    std::wstring quoted = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t character : argument)
    {
        if (character == L'\\')
        {
            ++backslashes;
            continue;
        }
        // Only backslashes immediately before a quote need doubling.
        quoted.append(character == L'"' ? 2 * backslashes + 1 : backslashes, L'\\');
        quoted += character;
        backslashes = 0;
    }
    quoted.append(2 * backslashes, L'\\');
    quoted += L'"';
    return quoted;
}

void CompileAsset(const fs::path& executable, const fs::path& input, const fs::path& output, const fs::path& manifest)
{
    auto command = QuoteArgument(executable.native()) + L" compile-editor " + QuoteArgument(input.native()) + L" " +
                   QuoteArgument(output.native());
    if (!manifest.empty())
        command += L" " + QuoteArgument(manifest.native());
    const auto workingDirectory = output.parent_path();
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION handles{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        workingDirectory.c_str(), &startup, &handles))
        ThrowWin32("Launch peanut-assets.exe");
    const std::unique_ptr<void, CloseWinHandle> process(handles.hProcess);
    const std::unique_ptr<void, CloseWinHandle> thread(handles.hThread);
    if (WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0)
        ThrowWin32("Wait for peanut-assets.exe");
    DWORD exitCode{};
    if (!GetExitCodeProcess(process.get(), &exitCode))
        ThrowWin32("Read peanut-assets.exe exit code");
    if (exitCode != 0)
        throw std::runtime_error("peanut-assets.exe compile-editor failed (exit code " + std::to_string(exitCode) +
                                 ")");
}
}

std::filesystem::path BinaryDirectory()
{
    std::wstring filename(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, filename.data(), static_cast<DWORD>(filename.size()));
    if (!length || length == filename.size())
        ThrowWin32("Get executable path");
    filename.resize(length);
    return fs::path(filename).parent_path();
}

rt::ScenePacket Import(const std::filesystem::path& source, std::vector<Dependency>* manifest)
{
    if (source.empty() || source.native().find(L'\0') != std::wstring::npos)
        throw std::invalid_argument("Invalid scene import path");
    auto extension = source.extension().native();
    for (auto& character : extension)
        if (character >= L'A' && character <= L'Z')
            character += L'a' - L'A';
    if (extension == L".rayscene")
        return rt::LoadScene(source);
    if (extension != L".glb" && extension != L".gltf")
        throw std::invalid_argument("Unsupported scene file; expected .glb, .gltf or .rayscene");

    const ImportWorkspace workspace;
    CompileAsset(BinaryDirectory() / L"peanut-assets.exe", fs::absolute(source), workspace.output,
                 manifest ? workspace.manifest : fs::path{});
    auto packet = rt::LoadScene(workspace.output);
    if (manifest)
        *manifest = project::ReadDependencies(workspace.manifest);
    return packet;
}
}
