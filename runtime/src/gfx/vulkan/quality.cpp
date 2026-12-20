#include "quality.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "backend.h"
#include "settings.h"
#include "runtime.h"
#include "gfx/renderer.h"
#include "../../sm3dw/interp_sm3dw.h"
#include <atomic>
#include <cstdlib>
#include <cstring>

namespace gfxvk::quality {
namespace {
struct Option { const char* key; const char* env; int highest; std::atomic<int> value; };
Option g_options[] = {
    {"tex", "WWHD_TEXTURES", 3, 0},        {"poly", "WWHD_POLYGONS", 2, 0},      {"bloom", "WWHD_BLOOM", 1, 1},
    {"dof", "WWHD_DOF", 1, 1},             {"aa_game", "WWHD_GAME_AA", 1, 1},    {"lights", "WWHD_LOCAL_LIGHTS", 1, 1},
    {"particles", "WWHD_PARTICLES", 1, 1},
};
enum { kTex, kPoly, kBloom, kDof, kGameAA, kLights, kParticles, kOptions };
int value(int i) { return g_options[i].value.load(std::memory_order_relaxed); }

struct Preset { const char* name; float res; bool shadows, mips, aniso, fxaa; int fps; int options[kOptions]; };
// 360p; the lights of dark courses and the particles (fireballs, sparks) stay: the game cannot be played without them
const Preset kPresets[] = {
    {"superlight", 0.5f, false, false, false, false, 30, {2, 2, 0, 0, 0, 1, 1}},
    {"balanced", 1.0f, true, true, false, false, 60, {0, 1, 1, 0, 1, 1, 1}},
    {"original", 1.0f, true, true, false, false, 60, {0, 0, 1, 1, 1, 1, 1}},
    {"beautiful", 1.5f, true, true, true, false, 120, {0, 0, 1, 1, 1, 1, 1}},
};
constexpr uint32_t kHdrFormat = 0x816, kLumaFormat = 0x1, kPictureFormat = 0x19;
}  // namespace

int textures() { return value(kTex); }
int polygons() { return value(kPoly); }
bool bloom() { return value(kBloom) != 0; }
bool depth_of_field() { return value(kDof) != 0; }
bool game_aa() { return value(kGameAA) != 0; }
bool local_lights() { return value(kLights) != 0; }
bool particles() { return value(kParticles) != 0; }

const std::vector<std::string>& keys() {
    static const std::vector<std::string> all = [] { std::vector<std::string> v; for (auto& o : g_options) v.push_back(o.key); return v; }();
    return all;
}
bool set(const std::string& key, const std::string& text) {
    for (auto& o : g_options) {
        if (key != o.key) continue;
        char* end = nullptr;
        const long v = std::strtol(text.c_str(), &end, 10);
        if (end == text.c_str() || *end || v < 0 || v > o.highest) return false;
        if (o.value.exchange(int(v)) != v) LOG("[quality] %s = %ld", o.key, v);
        return true;
    }
    return false;
}
std::string get(const std::string& key) {
    for (auto& o : g_options) if (key == o.key) return std::to_string(o.value.load());
    return {};
}
bool apply_preset(const std::string& name) {
    for (const Preset& p : kPresets) {
        if (name != p.name) continue;
        gfxvk::set_res_scale(p.res);
        gfxvk::set_cast_shadows(p.shadows);
        gfxvk::set_rt_mips(p.mips);
        gfxvk::set_aniso(p.aniso);
        gfxvk::set_fxaa(p.fxaa);
        sm3dw_interp::set_fps(p.fps);
        for (int i = 0; i < kOptions; ++i) set(g_options[i].key, std::to_string(p.options[i]));
        LOG("[quality] preset %s", p.name);
        return true;
    }
    return false;
}
std::string preset() {
    for (const Preset& p : kPresets) {
        bool same = gfxvk::requested_res_scale() == p.res && gfxvk::cast_shadows() == p.shadows && gfxvk::rt_mips() == p.mips &&
                    gfxvk::aniso_enabled() == p.aniso && gfxvk::fxaa_enabled() == p.fxaa && sm3dw_interp::fps() == p.fps;
        for (int i = 0; i < kOptions && same; ++i) same = value(i) == p.options[i];
        if (same) return p.name;
    }
    return "custom";
}
void load_environment() {
    if (const char* name = std::getenv("WWHD_QUALITY"); name && *name) {
        // the variables of single options win over the preset
        const float res = gfxvk::requested_res_scale();
        const bool shadows = gfxvk::cast_shadows(), mips = gfxvk::rt_mips(), aniso = gfxvk::aniso_enabled(), fxaa = gfxvk::fxaa_enabled();
        if (!apply_preset(name)) LOG("[quality] WWHD_QUALITY=%s: superlight, balanced, original or beautiful", name);
        if (std::getenv("WWHD_RES_SCALE")) gfxvk::set_res_scale(res);
        if (std::getenv("WWHD_VK_SKIP_SHADOWS")) gfxvk::set_cast_shadows(shadows);
        if (std::getenv("WWHD_NO_RT_MIPS")) gfxvk::set_rt_mips(mips);
        if (std::getenv("WWHD_ANISO")) gfxvk::set_aniso(aniso);
        if (std::getenv("WWHD_FXAA")) gfxvk::set_fxaa(fxaa);
        if (const char* fps = std::getenv("WWHD_FPS")) sm3dw_interp::set_fps(std::atoi(fps));
    }
    for (auto& o : g_options)
        if (const char* e = std::getenv(o.env); e && *e && !set(o.key, e)) LOG("[quality] %s=%s: 0 to %d", o.env, e, o.highest);
}

bool leaves_out(const uint32_t* r, Surface* const* colors, const Surface* depth, uint32_t prim, uint32_t count,
                uint32_t instances) {
    static uint32_t sceneWidth = 0;      // of the last draw into the four scene targets
    static bool lumaLeftOut = false;
    const Surface* c = colors[0];
    if (!c) return false;
    if (colors[3]) { sceneWidth = c->width; return false; }
    if (!sceneWidth || colors[1] || colors[2]) return false;
    const uint32_t mask = r[Latte::REGADDR::CB_TARGET_MASK] & 0xF;
    const bool blended = (r[Latte::REGADDR::CB_COLOR_CONTROL] >> 8 & 1) != 0;
    const uint32_t blend = r[Latte::REGADDR::CB_BLEND0_CONTROL], depthControl = r[Latte::REGADDR::DB_DEPTH_CONTROL];
    if (count == 3 && instances == 1) {  // one triangle over the whole target: a post-processing pass
        if (c->format == kHdrFormat) {
            const bool small = c->width * 2 <= sceneWidth;
            // The glow: the bright parts, shrunk and blurred, and added to the scene's light. The copies of the scene for
            // the soft background and for glass (colours only, not blended) are something else and stay.
            if (small && !depth && !(mask == 0x7 && !blended)) return !bloom();
            // the soft background, laid over the scene by distance
            if (c->width == sceneWidth && depth && mask == 0x7 && blended) return !depth_of_field();
        }
        // the game's edge smoothing: brightness of the finished picture, then the smoothed picture over itself
        if (!depth && !blended && !game_aa()) {
            if (c->format == kLumaFormat) { lumaLeftOut = true; return true; }
            if (c->format == kPictureFormat && lumaLeftOut) { lumaLeftOut = false; return true; }
        }
        return false;
    }
    if (c->format != kHdrFormat || c->width != sceneWidth || !depth || !blended) return false;
    // lamps and glowing objects: volumes whose light is added up before the scene is lit
    if (blend == 0x21010101u && depthControl == 0x42u) return !local_lights();
    // particles: rows of quads over the lit scene, tested against its depth but not written to it
    if (!particles() && (prim == 0x13 || count == 4) && instances > 1 && (depthControl & 0x6) == 0x2) return true;
    return false;
}
}  // namespace gfxvk::quality
