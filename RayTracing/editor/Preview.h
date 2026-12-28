#pragma once

#include "Workspace.h"
#include "../src/InteropProtocol.h"
#include "../tools/Offline.h"
#include "../tools/View.h"
#include "../optix/EnvironmentMap.h"

#include <array>
#include <chrono>
#include <functional>
#include <future>
#include <stop_token>
#include <memory>
#include <optional>

namespace studio
{
    struct DisplayTargets
    {
        std::array<std::uint64_t, 2> slots{};
        std::uint64_t capacity{}; // pixels per slot, zero for host-only rendering
    };

    struct PreviewSettings
    {
        rt::RenderSettings render;
        float yaw{}, pitch{}, zoom = 1;
        DisplayTargets targets;
    };

    // Only the worker touches the heavy packet. The UI edits a separate, lightweight
    // document while one render runs; repeated requests replace the queued revision.
    class Preview
    {
    public:
        Preview();
        ~Preview();
        void Load(std::filesystem::path scene, std::filesystem::path environment);
        void Request(bool sceneChanged = true);
        void Motion(bool sceneChanged = false);
        bool Interactive() const { return m_Interactive; }
        unsigned Width() const { return m_Width; }
        unsigned Height() const { return m_Height; }
        const rt::TraceMetrics& Metrics() const { return m_Metrics; }
        // Present a current candidate before replacing the document, film and picks.
        // A throwing callback rejects the candidate and keeps the previous image.
        using Present = std::function<void(const rt::Frame&, unsigned, unsigned)>;
        bool Update(const PreviewSettings& settings, const Present& present = {});
        bool Busy() const { return m_Interactive || m_Queued || m_Work.valid(); }
        bool Pickable() const { return !m_Dirty && m_Presented == m_Requested && !m_Frame.layers.empty(); }
        uint64_t Pick(unsigned x, unsigned y) const;

        Workspace* Document() { return m_Document ? &*m_Document : nullptr; }
        uint64_t Identity() const { return m_Presented.document; }
        const rt::Frame& Frame() const { return m_Frame; }
        const std::filesystem::path& SceneFile() const { return m_SceneFile; }
        const std::filesystem::path& SkyFile() const { return m_SkyFile; }

    private:
        using Version = rt::display::Version;
        struct Storage
        {
            rt::ScenePacket packet;
            rt::View home;
            glm::vec3 homeAnchor{};
            uint64_t camera{};
        };
        struct Result
        {
            std::shared_ptr<Storage> storage;
            std::shared_ptr<const rt::EnvironmentMap> sky;
            std::optional<Workspace> replacement;
            rt::Frame frame;
            rt::TraceMetrics metrics;
        };

        std::optional<Workspace> m_Document;
        std::shared_ptr<Storage> m_Storage;
        std::shared_ptr<const rt::EnvironmentMap> m_Sky;
        std::filesystem::path m_SceneFile, m_SkyFile, m_OpenScene, m_OpenSky;
        rt::Frame m_Frame;
        unsigned m_Width{}, m_Height{};
        uint64_t m_Next{}, m_Revision{};
        Version m_Requested, m_Running, m_Presented;
        bool m_Queued{}, m_Dirty{}, m_SceneDirty{}, m_Interactive{}, m_Fast{};
        std::chrono::steady_clock::time_point m_RefineAt{};
        rt::TraceMetrics m_Metrics;
        struct Worker;
        std::unique_ptr<Worker> m_Worker;
        std::stop_source m_Stop;
        unsigned m_LaunchWidth{}, m_LaunchHeight{};
        std::future<Result> m_Work;
        void Start(PreviewSettings settings);
    };
}
