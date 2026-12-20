#include "mesh_lod.h"
#include "backend.h"
#include "runtime.h"
#include "platform/host.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "../../../third_party/meshoptimizer/meshoptimizer.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gfxvk::meshlod {
namespace {
constexpr uint32_t kMinIndices = 300, kMaxIndices = 300000;
struct Levels { float ratio, relative, absolute; };  // triangles kept, error: share of the model's size, at most this many units
constexpr Levels kLevels[] = {{1, 0, 0}, {0.5f, 0.01f, 1.5f}, {0.25f, 0.03f, 6.0f}};  // (a block of the game is 100 units)

struct Key {
    uint32_t index, count, position, base;
    bool operator==(const Key& o) const { return index == o.index && count == o.count && position == o.position && base == o.base; }
};
struct KeyHash {
    size_t operator()(const Key& k) const {
        uint64_t h = 1469598103934665603ull;
        for (uint32_t v : {k.index, k.count, k.position, k.base}) h = (h ^ v) * 1099511628211ull;
        return size_t(h ^ (h >> 29));
    }
};
struct Job {
    Key key;
    uint32_t indexType, stride, format;
    struct Colour { uint32_t at, stride; };
    std::vector<Colour> colours;  // painted vertices: their colours count as much as the shape
    int level;
    uint64_t sample;
    std::vector<uint32_t> result;
    std::vector<uint32_t> places;  // hashes of the vertices' positions, sorted
    std::atomic<bool> done{false};
};
struct Entry {
    std::shared_ptr<Job> job;
    uint64_t sample = 0, used = 0;
    int level = 0;
    bool whole = false;  // a layer lies on it: never simplified
    std::vector<uint32_t> places;
    int chunk = -1;  // the index list: g_chunks[chunk], from offset
    uint32_t offset = 0, count = 0;
};
// The lists share a few buffers (drivers allow only some thousand allocations). A chunk is filled from its start again
// once none of its lists is used any more and the GPU is done with the frames that used them.
struct Chunk { Buffer buffer; uint32_t filled = 0, lists = 0; uint64_t emptySince = 0; };
// Layers: a second mesh over part of the ground (grass circles, dirt), drawn on exactly the same surface. It only
// shows while the mesh below keeps its triangles, so the meshes that share a layer's vertices stay whole.
struct Layer { uint64_t sample = 0; std::vector<uint32_t> places; };
constexpr uint32_t kChunkBytes = 2u << 20;
std::vector<Chunk> g_chunks;
uint32_t index_at(uint32_t addr, uint32_t type, uint32_t i) { return type == 4 ? ld16(addr + i * 2) : ld32(addr + i * 4); }
// Guest memory is reused for other models: a few indices and positions tell whether the list is still this mesh's
uint64_t sample_of(const Key& k, uint32_t type, uint32_t stride) {
    uint64_t h = 1469598103934665603ull ^ stride;
    const uint32_t step = std::max(1u, k.count / 24);
    for (uint32_t i = 0; i < k.count; i += step) {
        const uint32_t v = index_at(k.index, type, i);
        h = (h ^ v) * 1099511628211ull;
        h = (h ^ ld32(k.position + (v + k.base) * stride)) * 1099511628211ull;
    }
    return h;
}
float half(uint16_t v) {
    const uint32_t sign = uint32_t(v >> 15) << 31, exponent = v >> 10 & 31, mantissa = v & 1023;
    if (!exponent) return (sign ? -1.0f : 1.0f) * std::ldexp(float(mantissa), -24);
    uint32_t bits = sign | (exponent == 31 ? 255u : exponent + 112) << 23 | mantissa << 13;
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}
uint32_t place_of(const float* p) {
    uint64_t h = 1469598103934665603ull;
    for (int c = 0; c < 3; ++c) h = (h ^ uint32_t(int32_t(std::lround(std::clamp(p[c], -1e7f, 1e7f) * 8)))) * 1099511628211ull;
    return uint32_t(h ^ h >> 32);
}
bool read_position(uint32_t at, uint32_t format, float* out) {
    for (uint32_t c = 0; c < 3; ++c) {
        float f;
        if (format == uint32_t(Latte::E_HWFMT::HWFMT_16_16_16_16_FLOAT)) f = half(ld16(at + c * 2));
        else { const uint32_t w = ld32(at + c * 4); std::memcpy(&f, &w, 4); }
        if (!std::isfinite(f)) return false;
        out[c] = f;
    }
    return true;
}
bool lies_on(const Layer& l, const std::vector<uint32_t>& places) {
    size_t shared = 0;
    for (uint32_t p : l.places) shared += std::binary_search(places.begin(), places.end(), p);
    return !l.places.empty() && shared * 2 >= l.places.size();
}
void simplify(Job& job) {
    const Key& k = job.key;
    std::vector<uint32_t> indices(k.count);
    uint32_t highest = 0;
    for (uint32_t i = 0; i < k.count; ++i) highest = std::max(highest, indices[i] = index_at(k.index, job.indexType, i));
    if (highest > 2000000) return;
    std::vector<float> positions((size_t(highest) + 1) * 3);
    float low[3] = {FLT_MAX, FLT_MAX, FLT_MAX}, high[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (uint32_t v = 0; v <= highest; ++v) {
        if (!read_position(k.position + (v + k.base) * job.stride, job.format, &positions[size_t(v) * 3])) return;
    }
    job.places.reserve(size_t(highest) + 1);
    for (uint32_t v = 0; v <= highest; ++v) job.places.push_back(place_of(&positions[size_t(v) * 3]));
    std::sort(job.places.begin(), job.places.end());
    job.places.erase(std::unique(job.places.begin(), job.places.end()), job.places.end());
    for (uint32_t i : indices)
        for (int c = 0; c < 3; ++c) { low[c] = std::min(low[c], positions[size_t(i) * 3 + c]); high[c] = std::max(high[c], positions[size_t(i) * 3 + c]); }
    const float extent = std::max({high[0] - low[0], high[1] - low[1], high[2] - low[2]});
    const Levels& l = kLevels[job.level];
    const size_t target = std::max<size_t>(size_t(k.count * l.ratio) / 3 * 3, 60);
    std::vector<uint32_t> out(k.count);
    // borders stay where they are: models are cut into one mesh per material, and the cuts must not open
    const float error = std::min(extent * l.relative, l.absolute);
    const unsigned options = meshopt_SimplifyLockBorder | meshopt_SimplifyErrorAbsolute;
    size_t n;
    if (const size_t channels = job.colours.size() * 4; channels && extent > 0) {
        std::vector<float> colours((size_t(highest) + 1) * channels);
        for (size_t c = 0; c < job.colours.size(); ++c)
            for (uint32_t v = 0; v <= highest; ++v) {
                const uint32_t at = job.colours[c].at + (v + k.base) * job.colours[c].stride;
                for (uint32_t b = 0; b < 4; ++b) colours[size_t(v) * channels + c * 4 + b] = ld8(at + b) / 255.0f;
            }
        // a tenth of the full colour range weighs as much as the whole error allowed for the shape
        const std::vector<float> weights(channels, error * 10 / extent);
        n = meshopt_simplifyWithAttributes(out.data(), indices.data(), indices.size(), positions.data(), size_t(highest) + 1, 12, colours.data(),
                                           channels * 4, weights.data(), channels, nullptr, target, error, options, nullptr);
    } else
        n = meshopt_simplify(out.data(), indices.data(), indices.size(), positions.data(), size_t(highest) + 1, 12, target, error, options, nullptr);
    if (!n || n * 10 > size_t(k.count) * 9) return;
    out.resize(n);
    if (sample_of(k, job.indexType, job.stride) == job.sample) job.result = std::move(out);  // (the memory changed meanwhile)
}
struct Worker {
    std::mutex m;
    std::condition_variable wake;
    std::deque<std::shared_ptr<Job>> queue;
    bool stop = false;
    std::thread thread;
    ~Worker() {
        { std::lock_guard lk(m); stop = true; }
        wake.notify_all();
        if (thread.joinable()) thread.join();
    }
    void add(std::shared_ptr<Job> job) {
        { std::lock_guard lk(m); queue.push_back(std::move(job)); }
        if (!thread.joinable()) thread = std::thread([this] {
            host::set_thread_name("Mesh detail");
            for (;;) {
                std::shared_ptr<Job> job;
                {
                    std::unique_lock lk(m);
                    wake.wait(lk, [&] { return stop || !queue.empty(); });
                    if (stop) return;
                    job = std::move(queue.front());
                    queue.pop_front();
                }
                try { simplify(*job); } catch (const std::exception&) { job->result.clear(); }
                job->done.store(true, std::memory_order_release);
            }
        });
        wake.notify_one();
    }
};
Worker& worker() { static Worker w; return w; }
std::unordered_map<Key, Entry, KeyHash> g_entries;
std::unordered_map<Key, Layer, KeyHash> g_layers;
void forget(Entry& e, uint64_t frame) {
    if (e.chunk >= 0 && --g_chunks[e.chunk].lists == 0) g_chunks[e.chunk].emptySince = frame;
    e.chunk = -1;
    e.count = 0;
}
void store(Entry& e, const std::vector<uint32_t>& list, uint64_t frame) {
    const uint32_t bytes = uint32_t(list.size() * 4);
    int found = -1;
    for (size_t i = 0; i < g_chunks.size() && found < 0; ++i) {
        Chunk& c = g_chunks[i];
        if (!c.lists && c.filled && c.emptySince + 16 < frame) c.filled = 0;
        if (c.buffer.size >= uint64_t(c.filled) + bytes && (c.lists || !c.filled)) found = int(i);
    }
    if (found < 0) {
        Chunk c;
        c.buffer = create_buffer(std::max(kChunkBytes, bytes), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        g_chunks.push_back(c);
        found = int(g_chunks.size()) - 1;
    }
    Chunk& c = g_chunks[found];
    std::memcpy(static_cast<uint8_t*>(c.buffer.mapped) + c.filled, list.data(), bytes);
    e.chunk = found; e.offset = c.filled; e.count = uint32_t(list.size());
    c.filled += bytes;
    ++c.lists;
}
}  // namespace

Lod find(const uint32_t* r, const LatteFetchShader* fetch, uint32_t prim, uint32_t count, uint32_t indexType,
         uint32_t indexAddr, uint32_t baseVertex, int level, uint64_t frame) {
    // blended into any target, or not written to the depth it is tested against
    const bool layer = (r[Latte::REGADDR::CB_COLOR_CONTROL] >> 8 & 0xFF) != 0 || (r[Latte::REGADDR::DB_DEPTH_CONTROL] & 6) == 2;
    if (level < 1 || level > 2 || prim != 4 || !indexAddr || !fetch || count < (layer ? 3 : kMinIndices) || count > kMaxIndices ||
        (indexType != 4 && indexType != 9)) return {};
    const LatteParsedFetchShaderAttribute* position = nullptr;  // the first attribute of three or four floats
    for (const auto& g : fetch->bufferGroups)
        for (int i = 0; i < g.attribCount; ++i) {
            const auto& a = g.attrib[i];
            if (a.format != Latte::E_HWFMT::HWFMT_16_16_16_16_FLOAT && a.format != Latte::E_HWFMT::HWFMT_32_32_32_FLOAT &&
                a.format != Latte::E_HWFMT::HWFMT_32_32_32_32_FLOAT) continue;
            if (a.fetchType == LatteConst::VertexFetchType2::VERTEX_DATA && (!position || a.semanticId < position->semanticId)) position = &a;
        }
    if (!position) return {};
    const uint32_t block = mmSQ_VTX_ATTRIBUTE_BLOCK_START + position->attributeBufferIndex * 7;
    const uint32_t stride = r[block + 2] >> 11 & 0xFFFF;
    if (!r[block] || stride < 6) return {};
    const Key key{indexAddr, count, r[block] + position->offset, baseVertex};
    const uint64_t sample = sample_of(key, indexType, stride);
    static uint64_t swept = 0;
    if (frame >= swept + 600) {  // models of courses left behind
        swept = frame;
        for (auto it = g_entries.begin(); it != g_entries.end();)
            if (it->second.used + 1800 < frame) { forget(it->second, frame); it = g_entries.erase(it); } else ++it;
    }
    if (layer) {
        // only layers of the scene's colour pictures that are also tested against its depth: not effects, not the menus
        if (!r[mmCB_COLOR0_BASE + 3] || !(r[Latte::REGADDR::DB_DEPTH_CONTROL] & 2)) return {};
        Layer& l = g_layers[key];
        if (l.sample == sample) return {};
        if (g_layers.size() > 4096) { g_layers.clear(); return {}; }
        l.sample = sample;
        l.places.clear();
        const uint32_t step = std::max(1u, count / 32);
        for (uint32_t i = 0; i < count; i += step) {
            float p[3];
            if (read_position(key.position + (index_at(indexAddr, indexType, i) + baseVertex) * stride, uint32_t(position->format), p))
                l.places.push_back(place_of(p));
        }
        for (auto& [k, other] : g_entries)
            if (!other.whole && lies_on(l, other.places)) { other.whole = true; forget(other, frame); }
        return {};
    }
    Entry& e = g_entries[key];
    e.used = frame;
    if (e.sample != sample || e.level != level) {
        forget(e, frame);
        e.sample = sample;
        e.level = level;
        e.whole = false;
        e.job = std::make_shared<Job>();
        e.job->key = key; e.job->indexType = indexType; e.job->stride = stride; e.job->format = uint32_t(position->format);
        e.job->level = level; e.job->sample = sample;
        for (const auto& g : fetch->bufferGroups)
            for (int i = 0; i < g.attribCount; ++i) {
                const auto& a = g.attrib[i];
                // 8-bit fractions without a sign: colours (bone weights too, which does no harm; bone numbers are integers)
                if (a.format != Latte::E_HWFMT::HWFMT_8_8_8_8 || a.isSigned || a.nfa != 0 || e.job->colours.size() == 4 ||
                    a.fetchType != LatteConst::VertexFetchType2::VERTEX_DATA) continue;
                const uint32_t at = mmSQ_VTX_ATTRIBUTE_BLOCK_START + a.attributeBufferIndex * 7;
                if (r[at]) e.job->colours.push_back({r[at] + a.offset, r[at + 2] >> 11 & 0xFFFF});
            }
        worker().add(e.job);
    }
    if (e.job && e.job->done.load(std::memory_order_acquire)) {
        const std::vector<uint32_t>& list = e.job->result;
        e.places = std::move(e.job->places);
        for (const auto& [k, l] : g_layers) if (lies_on(l, e.places)) { e.whole = true; break; }
        if (!list.empty() && !e.whole) store(e, list, frame);
        e.job.reset();
    }
    // once every 600 frames: what the option leaves out
    static uint64_t reported = 0, full = 0, drawn = 0;
    full += count; drawn += e.chunk < 0 ? count : e.count;
    if (frame >= reported + 600) {
        if (reported) LOG("[polygons] level %d: %.0f thousand triangles a frame of the larger models drawn as %.0f, %zu models known",
                          level, full / 3e3 / double(frame - reported), drawn / 3e3 / double(frame - reported), g_entries.size());
        reported = frame; full = drawn = 0;
    }
    if (e.chunk < 0) return {};
    return {g_chunks[e.chunk].buffer.buffer, e.offset, e.count};
}
}  // namespace gfxvk::meshlod
