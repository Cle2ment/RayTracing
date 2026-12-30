#include "BVH.h"

#include <algorithm>
#include <numeric>

void BVH::Build(const Scene& scene)
{
    m_Nodes.clear();

    const size_t sphereCount = scene.Spheres.size();
    m_SphereIndices.resize(sphereCount);
    if (sphereCount == 0)
        return;

    std::ranges::iota(m_SphereIndices, 0);

    // Reserve node capacity (2 * sphereCount - 1 max)
    m_Nodes.reserve(sphereCount * 2);

    // Build root
    BuildRecursive(scene, 0, static_cast<int>(sphereCount));
}

int BVH::BuildRecursive(const Scene& scene, int begin, int end)
{
    const int count = end - begin;

    // Compute bounding box
    AABB bounds;
    for (int i = begin; i < end; i++)
    {
        const int idx = m_SphereIndices[i];
        const Sphere& sphere = scene.Spheres[idx];
        const glm::vec3 rvec(sphere.Radius);
        bounds.Expand(sphere.Position - rvec);
        bounds.Expand(sphere.Position + rvec);
    }

    // Leaf node: small enough or single sphere
    if (count <= 2)
    {
        const int nodeIdx = static_cast<int>(m_Nodes.size());
        m_Nodes.emplace_back(BVHNode{bounds, BVHNode::EncodeFirstSphere(begin), count, 0});
        return nodeIdx;
    }

    // Find split axis (longest)
    int axis = 0;
    {
        const glm::vec3 extent = bounds.Max - bounds.Min;
        if (extent.y > extent.x)
            axis = 1;
        if (extent.z > extent[axis])
            axis = 2;
    }

    // Sort by centroid along split axis
    std::sort(m_SphereIndices.begin() + begin, m_SphereIndices.begin() + end, [&scene, axis](int a, int b)
              { return scene.Spheres[a].Position[axis] < scene.Spheres[b].Position[axis]; });

    const int mid = begin + count / 2;

    // Reserve node slot, then build children
    const int nodeIdx = static_cast<int>(m_Nodes.size());
    m_Nodes.push_back({}); // placeholder

    const int leftChild = BuildRecursive(scene, begin, mid);
    const int rightChild = BuildRecursive(scene, mid, end);

    m_Nodes[nodeIdx] = BVHNode{bounds, leftChild, rightChild, axis};
    return nodeIdx;
}
