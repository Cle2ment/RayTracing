#pragma once

#include "../project/ProjectScene.h"
#include "../rtx/Frame.h"
#include "../rtx/TraceSession.h"
#include "DisplayTargets.h"
#include "PreviewSchedule.h"

#include <functional>
#include <future>
#include <stop_token>
#include <memory>
#include <optional>
#include <utility>

namespace studio
{
struct PreviewSettings : ProjectSettings
{
    DisplayTargets targets;
};

struct PreviewSize
{
    unsigned width{}, height{};
};

// Only the worker touches the heavy packet. The UI edits a separate, lightweight
// document while one render runs; repeated requests replace the queued revision.
class Preview
{
public:
    Preview();
    ~Preview();
    void Load(std::filesystem::path scene, std::filesystem::path environment, Relink retry = {});
    bool Loading() const { return m_Schedule.Loading(); }
    const Sources& SourceFiles() const { return m_Sources; }
    void Saved(Sources sources)
    {
        RequireOutsidePresentation();
        m_Sources = std::move(sources);
    }
    const ProjectSettings& OpenedSettings() const { return m_Opened; }
    void Request(bool sceneChanged = true);
    void Motion(bool sceneChanged = false);
    bool Interactive() const { return m_Schedule.Interactive(); }
    unsigned Width() const { return m_Width; }
    unsigned Height() const { return m_Height; }
    const rt::TraceMetrics& Metrics() const { return m_Metrics; }
    // Present a current candidate before replacing the document, film and picks.
    // The callback may inspect but must not mutate the preview or its document.
    // A throwing callback rejects the candidate and keeps the previous image.
    using Present = std::function<void(const rt::Frame&, const ProjectSettings&, PreviewSize)>;
    bool Update(const PreviewSettings& settings, const Present& present = {});
    bool Busy() const { return m_Schedule.Busy(); }
    bool CanSave() const { return m_Schedule.CanSave(); }
    bool Pickable() const { return CanSave() && !m_Frame.layers.empty(); }
    uint64_t Pick(unsigned x, unsigned y) const;

    Workspace* Document() { return m_Document ? &*m_Document : nullptr; }
    uint64_t Identity() const { return m_Schedule.Presented().document; }
    const rt::Frame& Frame() const { return m_Frame; }
    const std::filesystem::path& SceneFile() const { return m_Sources.scene.file; }
    const std::filesystem::path& SkyFile() const { return m_Sources.sky.file; }

private:
    struct Result
    {
        std::shared_ptr<ProjectScene> storage;
        std::shared_ptr<const rt::EnvironmentMap> sky;
        std::optional<Workspace> replacement;
        std::optional<Sources> sources;
        ProjectSettings settings;
        PreviewSize size;
        rt::Frame frame;
        rt::TraceMetrics metrics;
    };

    std::optional<Workspace> m_Document;
    std::shared_ptr<ProjectScene> m_Storage;
    std::shared_ptr<const rt::EnvironmentMap> m_Sky;
    Sources m_Sources;
    ProjectSettings m_Opened;
    Relink m_Retry;
    std::filesystem::path m_OpenScene, m_OpenSky;
    rt::Frame m_Frame;
    unsigned m_Width{}, m_Height{};
    PreviewSchedule m_Schedule;
    bool m_Presenting{};
    rt::TraceMetrics m_Metrics;
    struct Worker;
    std::unique_ptr<Worker> m_Worker;
    std::stop_source m_Stop;
    std::future<Result> m_Work;
    void Start(PreviewSettings settings, const PreviewSchedule::Job& job);
    void RequireOutsidePresentation() const;
    void ClearLoad();
};
}
