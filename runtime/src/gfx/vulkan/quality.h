#pragma once
// Picture options for weak devices beyond the internal resolution, and the presets that set them all. Every option
// changes live and none of them changes a shader, so the shader and pipeline packs serve every choice.
//   WWHD_QUALITY=superlight|balanced|original|beautiful   start values of everything below that has no variable of its own
//   WWHD_TEXTURES=0..3    0 full, 1 half, 2 a quarter, 3 an eighth of the size of every texture that has mip levels
//   WWHD_POLYGONS=0..2    0 the game's models, 1 about half the triangles, 2 about a quarter (mesh_lod.h)
//   WWHD_BLOOM=0 WWHD_DOF=0 WWHD_GAME_AA=0 WWHD_LOCAL_LIGHTS=0 WWHD_PARTICLES=0   leave that effect out
#include <cstdint>
#include <string>
#include <vector>
namespace gfxvk {
struct Surface;
namespace quality {
int textures();
int polygons();
bool bloom();
bool depth_of_field();
bool game_aa();       // the game's own edge smoothing pass (not the port's FXAA)
bool local_lights();
bool particles();
// key: "tex", "poly", "bloom", "dof", "aa_game", "lights", "particles"; false: unknown key or value
bool set(const std::string& key, const std::string& value);
std::string get(const std::string& key);
const std::vector<std::string>& keys();
// "superlight", "balanced", "original", "beautiful": also the resolution, cast shadows, effect mips, anisotropy, FXAA and the
// presented frame rate. preset(): the one whose values are all in use, or "custom"
bool apply_preset(const std::string& name);
std::string preset();
void load_environment();  // start-up, before the saved options
// Render thread: a draw of an effect that is turned off (a post-processing pass, a light, a particle). Tells the passes
// by their shape (targets, masks, blending), which is the same in every course.
bool leaves_out(const uint32_t* regs, Surface* const* colors, const Surface* depth, uint32_t prim, uint32_t count,
                uint32_t instances);
}  // namespace quality
}  // namespace gfxvk
