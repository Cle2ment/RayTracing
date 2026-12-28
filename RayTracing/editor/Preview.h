#pragma once

#include "Workspace.h"
#include "../tools/Offline.h"
#include "../tools/View.h"
#include "../optix/EnvironmentMap.h"

#include <future>
#include <memory>
#include <optional>

namespace studio
{
    struct PreviewSettings
    {
        rt::RenderSettings render;
        float yaw{}, pitch{}, zoom = 1;
    };

    // Only the worker touches the heavy packet. The UI edits a separate, lightweight
    // document while one render runs; repeated requests replace the queued revision.
    class Preview
    {
    public:
        void Load(std::filesystem::path scene, std::filesystem::path environment);
        void Request();
        bool Update(const PreviewSettings& settings);
        bool Busy() const { return m_Queued || m_Work.valid(); }
        bool Pickable() const { return !m_Dirty && m_Presented == m_Requested && !m_Frame.layers.empty(); }
        uint64_t Pick(unsigned x, unsigned y) const;

        Workspace* Document() { return m_Document ? &*m_Document : nullptr; }
        uint64_t Identity() const { return m_Presented.document; }
        const rt::Frame& Frame() const { return m_Frame; }
        const std::filesystem::path& SceneFile() const { return m_SceneFile; }
        const std::filesystem::path& SkyFile() const { return m_SkyFile; }

    private:
        struct Version
        {
            uint64_t document{}, revision{};
            bool operator==(const Version&) const = default;
        };
        struct Storage
        {
            rt::ScenePacket packet;
            rt::View home;
            glm::vec3 anchor{};
        };
        struct Result
        {
            std::shared_ptr<Storage> storage;
            std::shared_ptr<const rt::EnvironmentMap> sky;
            std::optional<Workspace> replacement;
            rt::Frame frame;
        };

        std::optional<Workspace> m_Document;
        std::shared_ptr<Storage> m_Storage;
        std::shared_ptr<const rt::EnvironmentMap> m_Sky;
        std::filesystem::path m_SceneFile, m_SkyFile, m_OpenScene, m_OpenSky;
        rt::Frame m_Frame;
        unsigned m_Width{}, m_Height{};
        uint64_t m_Next{}, m_Revision{};
        Version m_Requested, m_Running, m_Presented;
        bool m_Queued{}, m_Dirty{};
        unsigned m_LaunchWidth{}, m_LaunchHeight{};
        std::future<Result> m_Work;
        void Start(PreviewSettings settings);
    };
}
