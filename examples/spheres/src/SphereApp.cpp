#include "Peanut/Application.h"
#include "Peanut/Image.h"
#include "Peanut/Timer.h"

#include "Renderer.h"
#include "Camera.h"
#include "CameraController.h"
#include "DefaultScene.h"

#include <WindowUI.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace
{
std::array<float, 3> ToArray(const glm::vec3& value)
{
    return {value.x, value.y, value.z};
}

glm::vec3 ToVec3(const std::array<float, 3>& value)
{
    return {value[0], value[1], value[2]};
}

class ExampleLayer final : public Peanut::Layer
{
public:
    ExampleLayer() : m_UI(Peanut::Application::Get()), m_Camera(45.0f, 0.1f, 100.0f), m_Scene(CreateDefaultScene()) {}

    void OnDetach() override { m_CameraController.CancelCapture(); }

    void OnUpdate(float ts) override { m_TimeStep = ts; }

    void OnUIRender() override
    {
        const auto& input = m_UI.Begin();
        if (!input.width || !input.height)
        {
            m_CameraController.CancelCapture();
            return;
        }

        auto model = MakeDemo();
        const auto canvas = m_UI.SphereFrame(model);
        ApplyDemo(model);

        auto& app = Peanut::Application::Get();
        if (model.exit)
        {
            m_CameraController.CancelCapture();
            app.Close();
        }
        else
        {
            const uint32_t width = canvas.width >= 1.0f ? static_cast<uint32_t>(canvas.width) : 0;
            const uint32_t height = canvas.height >= 1.0f ? static_cast<uint32_t>(canvas.height) : 0;
            const bool hasViewport = width && height;
            if (!hasViewport)
                m_CameraController.CancelCapture();
            else if (m_CameraController.OnUpdate(m_Camera, m_TimeStep, input, canvas.hovered))
                ResetAccumulation();

            m_NeedsRender |= width != m_ViewportWidth || height != m_ViewportHeight;
            m_ViewportWidth = width;
            m_ViewportHeight = height;

            if (hasViewport)
            {
                // A resize can replace the image; draw the descriptor from the new frame.
                if (m_NeedsRender)
                    Render();

                if (const auto image = m_Renderer.GetFinalImage())
                    app.DrawImage(image->GetDescriptorSet(), canvas.x, canvas.y, canvas.width, canvas.height, true);
            }
        }
        m_UI.Overlay();
    }

private:
    peanut_ui::Demo MakeDemo()
    {
        peanut_ui::Demo model{};
        const auto& settings = m_Renderer.GetSettings();
        model.milliseconds = m_LastRenderTime;
        model.accumulate = settings.Accumulate;
        model.bounces = settings.MaxBounces;
#ifdef PN_OPTIX
        model.can_denoise = true;
        model.denoise = settings.EnableDenoising;
#endif
#ifdef PN_CUDA
        model.can_interop = true;
        model.interop = settings.EnableInterop;
#endif
        model.spheres.reserve(m_Scene.Spheres.size());
        for (const auto& sphere : m_Scene.Spheres)
            model.spheres.push_back({ToArray(sphere.Position), sphere.Radius, sphere.MaterialIndex});

        model.materials.reserve(m_Scene.Materials.size());
        for (const auto& material : m_Scene.Materials)
        {
            model.materials.push_back({ToArray(material.Albedo), material.Roughness, material.Metallic,
                                       ToArray(material.EmissionColor), material.EmissionPower});
        }
        return model;
    }

    bool ApplySceneEdits(const peanut_ui::Demo& model)
    {
        if (model.spheres.size() != m_Scene.Spheres.size() || model.materials.size() != m_Scene.Materials.size())
            return false;

        bool changed = false;
        for (std::size_t i = 0; i < model.spheres.size(); ++i)
        {
            auto& sphere = m_Scene.Spheres[i];
            const auto& edited = model.spheres[i];
            const auto position = ToVec3(edited.position);
            if (sphere.Position != position || sphere.Radius != edited.radius ||
                sphere.MaterialIndex != edited.material)
            {
                sphere = {position, edited.radius, edited.material};
                changed = true;
            }
        }
        for (std::size_t i = 0; i < model.materials.size(); ++i)
        {
            auto& material = m_Scene.Materials[i];
            const auto& edited = model.materials[i];
            const auto albedo = ToVec3(edited.albedo);
            const auto emission = ToVec3(edited.emission);
            if (material.Albedo != albedo || material.Roughness != edited.roughness ||
                material.Metallic != edited.metallic || material.EmissionColor != emission ||
                material.EmissionPower != edited.power)
            {
                material = {albedo, edited.roughness, edited.metallic, emission, edited.power};
                changed = true;
            }
        }
        return changed;
    }

    void ApplyDemo(const peanut_ui::Demo& model)
    {
        auto& settings = m_Renderer.GetSettings();
        const bool reset =
            model.reset || settings.Accumulate != model.accumulate || settings.MaxBounces != model.bounces;
        settings.Accumulate = model.accumulate;
        settings.MaxBounces = model.bounces;
        m_NeedsRender |= model.render;
#ifdef PN_OPTIX
        m_NeedsRender |= settings.EnableDenoising != model.denoise;
        settings.EnableDenoising = model.denoise;
#endif
#ifdef PN_CUDA
        m_NeedsRender |= settings.EnableInterop != model.interop;
        settings.EnableInterop = model.interop;
#endif
        const bool sceneChanged = ApplySceneEdits(model);
        if (sceneChanged)
            ++m_Scene.Version;
        if (reset || sceneChanged)
            ResetAccumulation();
    }

    void ResetAccumulation()
    {
        m_Renderer.ResetFrameIndex();
        m_NeedsRender = true;
    }

    void Render()
    {
        Peanut::Timer timer;

        m_Renderer.OnResize(m_ViewportWidth, m_ViewportHeight);
        m_Camera.OnResize(m_ViewportWidth, m_ViewportHeight);
        m_Renderer.Render(m_Scene, m_Camera);

        m_LastRenderTime = timer.ElapsedMillis();
        m_NeedsRender = m_Renderer.GetSettings().Accumulate;
    }

    peanut_ui::WindowUI m_UI;
    Renderer m_Renderer;
    Camera m_Camera;
    CameraController m_CameraController;
    Scene m_Scene;

    uint32_t m_ViewportWidth = 0, m_ViewportHeight = 0;
    float m_TimeStep = 0.0f;
    float m_LastRenderTime = 0.0f;
    bool m_NeedsRender = true;
};
}

Peanut::Application* Peanut::CreateApplication(int, char**)
{
    Peanut::ApplicationSpecification spec;
    spec.Name = "Peanut Studio - Sphere Demo";

    auto app = std::make_unique<Peanut::Application>(spec);
    app->PushLayer<ExampleLayer>();
    return app.release();
}
