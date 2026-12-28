#include "Import.h"

#include <windows.h>
#include <shobjidl.h>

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

		void CheckCOM(HRESULT result, const char* operation)
		{
			if (FAILED(result))
				throw std::runtime_error(std::string(operation) + " failed (HRESULT "
					+ std::to_string(static_cast<unsigned long>(result)) + ")");
		}

		struct COMApartment
		{
			COMApartment()
			{
				CheckCOM(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE),
					"Initialize file dialog COM apartment");
			}
			~COMApartment() { CoUninitialize(); }
			COMApartment(const COMApartment&) = delete;
			COMApartment& operator=(const COMApartment&) = delete;
		};

		struct ReleaseCOM
		{
			void operator()(IUnknown* object) const { object->Release(); }
		};

		struct CloseWinHandle
		{
			void operator()(void* handle) const { CloseHandle(handle); }
		};

		struct ImportWorkspace
		{
			fs::path directory;
			fs::path output;

			ImportWorkspace()
			{
				const auto temp = fs::temp_directory_path();
				std::random_device random;
				for (unsigned attempt = 0; attempt < 32; ++attempt)
				{
					const auto first = random(), second = random();
					directory = temp / (L"peanut-import-" + std::to_wstring(first)
						+ L"-" + std::to_wstring(second));
					output = directory / L"scene.rayscene";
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

		void CompileAsset(const fs::path& executable, const fs::path& input, const fs::path& output)
		{
			auto command = QuoteArgument(executable.native()) + L" compile-editor "
				+ QuoteArgument(input.native()) + L" " + QuoteArgument(output.native());
			const auto workingDirectory = output.parent_path();
			STARTUPINFOW startup{};
			startup.cb = sizeof(startup);
			PROCESS_INFORMATION handles{};
			if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
				CREATE_NO_WINDOW, nullptr, workingDirectory.c_str(), &startup, &handles))
				ThrowWin32("Launch peanut-assets.exe");
			const std::unique_ptr<void, CloseWinHandle> process(handles.hProcess);
			const std::unique_ptr<void, CloseWinHandle> thread(handles.hThread);
			if (WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0)
				ThrowWin32("Wait for peanut-assets.exe");
			DWORD exitCode{};
			if (!GetExitCodeProcess(process.get(), &exitCode))
				ThrowWin32("Read peanut-assets.exe exit code");
			if (exitCode != 0)
				throw std::runtime_error("peanut-assets.exe compile-editor failed (exit code "
					+ std::to_string(exitCode) + ")");
		}
	}

	std::filesystem::path BinaryDirectory()
	{
		std::wstring filename(32768, L'\0');
		const DWORD length = GetModuleFileNameW(nullptr, filename.data(),
			static_cast<DWORD>(filename.size()));
		if (!length || length == filename.size())
			ThrowWin32("Get editor executable path");
		filename.resize(length);
		return fs::path(filename).parent_path();
	}

	std::filesystem::path ChooseFile(bool environment)
	{
		const COMApartment apartment;
		IFileOpenDialog* rawDialog = nullptr;
		CheckCOM(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
			IID_PPV_ARGS(&rawDialog)), "Create file dialog");
		const std::unique_ptr<IFileOpenDialog, ReleaseCOM> dialog(rawDialog);
		FILEOPENDIALOGOPTIONS flags{};
		CheckCOM(dialog->GetOptions(&flags), "Read file dialog options");
		CheckCOM(dialog->SetOptions(flags | FOS_NOCHANGEDIR | FOS_FORCEFILESYSTEM
			| FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST), "Set file dialog options");
		const COMDLG_FILTERSPEC scene{L"Scene files (*.glb; *.gltf; *.rayscene)", L"*.glb;*.gltf;*.rayscene"};
		const COMDLG_FILTERSPEC hdr{L"HDR environments (*.hdr)", L"*.hdr"};
		CheckCOM(dialog->SetFileTypes(1, environment ? &hdr : &scene), "Set file dialog filter");

		const HRESULT result = dialog->Show(GetActiveWindow());
		if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
			return {};
		CheckCOM(result, "Show file dialog");

		IShellItem* rawItem = nullptr;
		CheckCOM(dialog->GetResult(&rawItem), "Get selected file");
		const std::unique_ptr<IShellItem, ReleaseCOM> item(rawItem);
		PWSTR rawPath = nullptr;
		CheckCOM(item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath), "Get selected file path");
		const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(rawPath, CoTaskMemFree);
		return fs::path(path.get());
	}

	rt::ScenePacket Import(const std::filesystem::path& source)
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
		CompileAsset(BinaryDirectory() / L"peanut-assets.exe", fs::absolute(source), workspace.output);
		return rt::LoadScene(workspace.output);
	}
}
