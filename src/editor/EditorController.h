#pragma once

#include "DocumentSession.h"
#include "EditorEdits.h"
#include "EditorState.h"
#include "FileDialog.h"
#include "Preview.h"

#include <exception>
#include <filesystem>
#include <optional>
#include <utility>
#include <vector>

namespace studio
{
// Synchronous calls on the editor thread. A failed presentation must throw
// before switching the visible image; Preview will reject the candidate.
struct EditorHost
{
    enum class ResourceChoice
    {
        Cancel,
        Reimport,
        Locate
    };
    struct Presented
    {
        bool interop{};
        std::string warning;
    };

    virtual ~EditorHost() = default;
    virtual std::filesystem::path Choose(FileDialog mode) = 0;
    virtual DocumentSession::ReplacementChoice AskReplacement() = 0;
    virtual ResourceChoice AskResource(const std::filesystem::path& file, bool changed) = 0;
    virtual Presented Present(const rt::Frame& frame, unsigned width, unsigned height, float exposure, bool denoise,
                              bool interop) = 0;
    virtual void InspectFrame(const rt::Frame&) {}
};

class EditorController
{
public:
    // Host and the storage behind targets must outlive this controller.
    EditorController(EditorHost& host, DisplayTargets targets);
    void Open(const std::vector<std::filesystem::path>& files);
    void Drop(std::vector<std::filesystem::path> files) { m_Dropped = std::move(files); }
    bool ConfirmReplacement();
    void Update();

    // Between BeginFrame and Apply the host can edit settings and issue object
    // commands. Do not advance the preview while controls borrow the workspace.
    EditorState& State() { return m_State; }
    const rt::TraceMetrics& Metrics() const { return m_Preview.Metrics(); }
    EditorEdits& Edits() { return m_Edits; }
    void BeginFrame();
    void Apply(Actions actions);
    void Fail(const std::exception& error);

private:
    ProjectSettings Settings() const;
    void AdoptDocument();
    void UpdateDocumentNames();
    bool Dirty() const;
    bool Save(bool saveAs);
    bool FinishSave();
    void Recover(const ResourceIssue& issue);
    void Present(const rt::Frame& frame, unsigned width, unsigned height, float exposure);

    EditorHost& m_Host;
    DisplayTargets m_Targets;
    unsigned m_Seed = 42, m_Batch = 64;
    std::vector<std::filesystem::path> m_Dropped;
    std::filesystem::path m_PendingProject;
    Relink m_Retry;
    DocumentSession m_DocumentSession;
    std::optional<FrameBounds> m_OrbitBase;
    EditorState m_State;
    EditorEdits m_Edits;
    Preview m_Preview;
    bool m_UsedInterop{};
    SamplingControls m_PreviousSampling;
    DisplayControls m_PreviousDisplay;
    std::string m_PreviousError;
};
}
