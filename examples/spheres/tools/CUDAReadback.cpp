// Match the sphere viewport's scene, camera, sampling order and RGBA layout for pixel comparisons.
#include "CUDASession.h"
#include "Camera.h"
#include "DefaultScene.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::fprintf(stderr, "Usage: peanut-spheres-readback <existing-output-directory>\n");
        return 1;
    }

    constexpr uint32_t kWidth = 400, kHeight = 300, kFrames = 50;
    constexpr int kBounces = 3;
    const auto scene = CreateDefaultScene();
    Camera camera(45.0f, 0.1f, 100.0f);
    camera.OnResize(kWidth, kHeight);
    std::vector<uint32_t> pixels(kWidth * kHeight);
    CUDASession session;
    session.OnResize(kWidth, kHeight);
    if (!session.IsValid())
    {
        std::fprintf(stderr, "CUDA initialization or resize failed; CPU fallback is disabled\n");
        return 1;
    }

    std::printf("backend=CUDA 400x300 frames=50 bounces=3 denoise=off interop=off\n");
    for (uint32_t frame = 1; frame <= kFrames; ++frame)
    {
        session.Render(scene, camera, frame, kBounces);
        if (!session.Readback(pixels))
        {
            std::fprintf(stderr, "CUDA readback failed on frame %u\n", frame);
            return 1;
        }
        if (frame == 1 || frame == kFrames)
        {
            const auto file = std::filesystem::path(argv[1]) / (frame == 1 ? "1.rgba" : "50.rgba");
            std::ofstream out(file, std::ios::binary);
            out.write(reinterpret_cast<const char*>(pixels.data()), pixels.size() * sizeof(uint32_t));
            out.close();
            if (!out)
            {
                std::fprintf(stderr, "Cannot save frame %u\n", frame);
                return 1;
            }
        }
    }
    return 0;
}
