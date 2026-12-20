#pragma once
// Fewer polygons (quality.h "poly"): the game's models have one level of detail only, so the port makes a simpler index
// list for each larger mesh (meshoptimizer, runtime/third_party/meshoptimizer), on a thread of its own. The vertices
// stay as they are, so skinned and animated models work; until a list is ready the full mesh is drawn.
#include <cstdint>
#include <vulkan/vulkan.h>
struct LatteFetchShader;
namespace gfxvk::meshlod {
struct Lod { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceSize offset = 0; uint32_t count = 0; };  // 32-bit indices
// Render thread. count 0: draw the full mesh (not a triangle list, small, not ready, or nothing to gain)
Lod find(const uint32_t* regs, const LatteFetchShader* fetch, uint32_t prim, uint32_t count, uint32_t indexType,
         uint32_t indexAddr, uint32_t baseVertex, int level, uint64_t frame);
}  // namespace gfxvk::meshlod
