#include "FileDialog.h"

#include <windows.h>
#include <shobjidl.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace studio
{
    namespace
    {
        namespace fs = std::filesystem;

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

    }

    fs::path ChooseFile(FileDialog mode)
    {
        const COMApartment apartment;
        const bool save = mode == FileDialog::Save;
        IFileDialog* rawDialog = nullptr;
        CheckCOM(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog,
            nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&rawDialog)), "Create file dialog");
        const std::unique_ptr<IFileDialog, ReleaseCOM> dialog(rawDialog);
        FILEOPENDIALOGOPTIONS flags{};
        CheckCOM(dialog->GetOptions(&flags), "Read file dialog options");
        CheckCOM(dialog->SetOptions(flags | FOS_NOCHANGEDIR | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST
            | (save ? FOS_OVERWRITEPROMPT | FOS_STRICTFILETYPES : FOS_FILEMUSTEXIST)), "Set file dialog options");
        const COMDLG_FILTERSPEC all{L"Scenes and projects", L"*.peanut;*.glb;*.gltf;*.rayscene"};
        const COMDLG_FILTERSPEC source{L"Scene assets", L"*.glb;*.gltf;*.rayscene"};
        const COMDLG_FILTERSPEC project{L"Peanut Studio project (*.peanut)", L"*.peanut"};
        const COMDLG_FILTERSPEC hdr{L"HDR environments (*.hdr)", L"*.hdr"};
        const auto& filter = save ? project : mode == FileDialog::Environment ? hdr
            : mode == FileDialog::Source ? source : all;
        CheckCOM(dialog->SetFileTypes(1, &filter), "Set file dialog filter");
        if (save)
            CheckCOM(dialog->SetDefaultExtension(L"peanut"), "Set project extension");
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
}
