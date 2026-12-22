// SynthyBoy - MPC overlay: the GPU helper process (synthyboy-overlay-gpu). Draws the overlay scenes (gpu/scene.h) with OpenGL ES on the GPU of the device and puts the finished
// buffer on the display plane without a copy. Started by the plugin (gpu/helper_transport_linux.h); never run by hand.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What it does, in order:
//   hello      the plugin sends the display descriptor (the MPC application's own open file description, so this process has the application's rights on plane 38) and the memfd
//              of the shared block with SCM_RIGHTS on descriptor 3 (the socket); the helper opens /dev/dri/renderD128 (GBM), EGL, a GLES2 context without a surface, the shaders
//   ready      answer with the GL renderer and the start-up time
//   show       the region (landscape canvas w x h, plane position on the panel, rotation): a GBM surface of the panel's portrait size h x w (ARGB8888, scanout | rendering)
//   scene      the plugin wrote a scene under the seqlock: read it, draw it (the rotation is done in the vertex shader), glFinish, swap, take the finished buffer object, import it as a
//              framebuffer on the display descriptor (PRIME_FD_TO_HANDLE + ADDFB2, cached per buffer object), legacy SETPLANE on plane 38 (it waits for the vblank), release the
//              buffer that was on screen before, answer `frame` with the timings
//   pacing     the update of the plane (SETPLANE) is made the moment the vblank of a slot of the pace grid is reached (vblank_pacer.h: every `stride` vblanks, measured and chosen by the
//              plugin, sent in the hello): that is what makes the intervals even on a device whose plane update alternates between one and two vblanks when it is called at any time
//   hide       plane off, framebuffers removed, GEM handles closed, surface destroyed; answer `hidden`
//   quit / end of the socket / SIGTERM: the same clean-up, then exit
// Every DRM object this process makes on the shared descriptor is in the ledger of the shared block, so that the plugin can remove it when this process is killed.
// Never touched: client capabilities, mode sets, atomic commits, planes other than the one in the hello. Ordinary scheduling (no real time), never on the isolated audio cores
// (the affinity is inherited from the plugin's overlay thread).
//
// Files: helper.h (this: the Helper class), helper_messages.cpp (hello, loop, show / hide), helper_display.cpp (render node, EGL / GBM / GLES, surface),
// helper_plane.cpp (plane, layer block, imports, published numbers), helper_render.cpp (scene to draws, layers, render and present), helper_bench.cpp (the
// measuring scene), main.cpp (the process entry).
#pragma once

#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <thread>
#include <string>
#include <vector>
#include <dirent.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>

#include "../gpu_clock.h"
#include "../sdf_font.h"
#include "../gpu/scene.h"
#include "../gpu/stroke_strip.h"
#include "../gpu/cell_cache.h"
#include "../gpu/cell_plan.h"
#include "../gpu/layer_block.h"
#include "../gpu/guard_state.h"
#include "../gpu/guard_trace.h"
#include "../overlay_layout.h"
#include "../vblank_linux.h"
#include "../vblank_pacer.h"
#include "gl_api.h"
#include "../../write_files.h"

using namespace synthyboy_mpc::overlay::gpu;
namespace gpu = synthyboy_mpc::overlay::gpu;
namespace layout = synthyboy_mpc::overlay::layout;
using synthyboy_mpc::overlay::FramePacer;
using synthyboy_mpc::overlay::LinuxVblankClock;
using synthyboy_mpc::overlay::PaceStats;

namespace gpuhelper {

/** Sleeps on the guard flag word of the LayerBlock (futex; the shim wakes it, layer_block.h) and, when the flag is set, writes the eventfd the helper's loop polls: the flag is then read at once, not when a message or a
    timeout happens to wake the loop (g133: 24.9 ms median, 100 ms p90 after the host's flip). At rest the thread sleeps (a timeout of kIdleMs only so that it can notice a stop): the wake-ups at rest are
    counted (`idleWakes`) and are 1 in kIdleMs, none of them wakes the main loop. */
class GuardWatcher
{
public:
    static constexpr int kIdleMs = 10000, kSetMs = 20;
    bool start (LayerBlock* b)
    {
        if (running_ || b == nullptr)
            return running_;
        fd_ = ::eventfd (0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (fd_ < 0)
            return false;
        flag_ = reinterpret_cast<uint32_t*> (&b->guard_plane_off);
        stop_.store (false);
        running_ = true;
        th_ = std::thread ([this] { body(); });
        return true;
    }
    void stop()
    {
        if (! running_)
            return;
        stop_.store (true);
        ::syscall (SYS_futex, flag_, FUTEX_WAKE, 0x7fffffff, nullptr, nullptr, 0);
        th_.join();
        running_ = false;
        ::close (fd_);
        fd_ = -1;
    }
    int fd() const noexcept { return running_ ? fd_ : -1; }
    void drain() noexcept { uint64_t v; (void) ::read (fd_, &v, sizeof v); }
    ~GuardWatcher() { stop(); }
    std::atomic<unsigned long> signals { 0 }, idleWakes { 0 };

private:
    void body()
    {
        while (! stop_.load())
        {
            const uint32_t v = __atomic_load_n (flag_, __ATOMIC_ACQUIRE);
            timespec ts {};
            if (v != 0)
            {
                const uint64_t one = 1;
                if (::write (fd_, &one, sizeof one) > 0)
                    signals.fetch_add (1);
                ts.tv_nsec = kSetMs * 1000000L;    // set: look again soon (the loop clears it; nobody wakes us for that)
            }
            else
                ts.tv_sec = kIdleMs / 1000;
            ::syscall (SYS_futex, flag_, FUTEX_WAIT, v, &ts, nullptr, 0);
            if (v == 0 && __atomic_load_n (flag_, __ATOMIC_ACQUIRE) == 0)
                idleWakes.fetch_add (1);
        }
    }
    uint32_t* flag_ = nullptr;
    int fd_ = -1;
    bool running_ = false;
    std::atomic<bool> stop_ { false };
    std::thread th_;
};

extern volatile sig_atomic_t g_stop;   // set by the signal handler (main.cpp): the loop ends

inline double nowMs()
{
    timespec t;
    clock_gettime (CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

constexpr int kSock = 3;

struct ScopedFd
{
    int fd = -1;
    ScopedFd() = default;
    explicit ScopedFd (int f) noexcept : fd (f) {}
    ScopedFd (const ScopedFd&) = delete;
    ScopedFd& operator= (const ScopedFd&) = delete;
    ~ScopedFd() { reset(); }
    void reset (int next = -1) noexcept
    {
        if (fd >= 0)
            ::close (fd);
        fd = next;
    }
};

struct Vtx { float x, y, d0, d1; };
struct PaintU { float mode = 0.0f, a = 0.0f, inv = 1.0f; float c[4][4] = {}; };   // the paint: premultiplied colours, mode 0 none / 1 x / 2 y / 3 arc angle
/** One GL draw (or a state change of the frame). kind: 0 solid, 1 feathered line (d0 = signed distance from the axis, d1 = distance along it), 2 disc (d0, d1 = offset from the centre), 3 vertical
    gradient (d0 = 0 .. 1 from colour to colour2), 4 / 5 / 6 ring segment of at most pi / more than pi / the whole ring (d0, d1 = offset from the centre), 7 text (d0, d1 = atlas coordinates),
    8 rounded rectangle (d0, d1 = offset from the centre), 9 band (d0 = coverage), 10 a texture times colour, 12 / 13 the blur of the glow layer (horizontal / vertical). */
struct Draw
{
    int prog = 0;                                   // the program (programFor)
    int clipBox[4] = {};                            // type 4: the scissor box (GL pixels; width 0 = clip off)
    int type = 0;                                   // 0 draw, 1 clear (colour), 2 glow begin (the layer is cleared), 3 nothing (a marker of the end of the glow)
    int prim = 0, first = 0, count = 0, kind = 0;
    int target = -1;                                // -1 the picture, 0 / 1 the two glow layers, 2 / 3 the two cached layers
    int tex = 0;                                    // 0 the font atlas, 1 / 2 the glow layers, 3 the previous picture, 4 / 5 the cached layers
    bool additive = false;                          // blend ONE, ONE (the bloom is added)
    float colour[4] = {};                           // premultiplied
    float colour2[4] = {};                          // premultiplied, the other end of a gradient
    float half = 0.0f;                              // half width of a line, radius of a disc, half width of an arc
    float soft = 1.0f;                              // the feather (px)
    float arcR = 0.0f, arcU[4] = {}, arcE[4] = {};  // an arc: the radius, the unit directions of its two ends (u0x, u0y, u1x, u1y) and the centres of its round caps (offsets from the centre)
    float arcA0 = 0.0f, arcInv = 0.0f;              // the angle of the first end and 1 / sweep
    float round = 0.0f;                             // round caps of an arc / a line
    float len = 0.0f;                               // length of a line
    float textK = 0.0f;                             // 2 * kSpread * size / kEm
    float rr[4] = {};                               // rounded rectangle: hx - r, hy - r, r, outline width
    float texel[2] = {};
    PaintU pt;
    int divisor = 4;
};

class Helper
{
public:
    int run();

private:
    // ---------------------------------------------------------------------------------------------------------------------------------------------------------
    // the channel
    bool send (const Msg& m) { return ::send (kSock, &m, sizeof m, MSG_NOSIGNAL) == static_cast<ssize_t> (sizeof m); }
    void sendError (const std::string& what);

    bool receiveHello();

    // ---------------------------------------------------------------------------------------------------------------------------------------------------------
    // GL
    static constexpr const char* kVs =
        "attribute vec2 aPos; attribute vec2 aD; varying vec2 vD; varying vec2 vP; varying vec2 vC; uniform vec3 uRowX; uniform vec3 uRowY;\n"
        "void main() { vD = aD; vP = aPos; gl_Position = vec4 (dot (uRowX.xy, aPos) + uRowX.z, dot (uRowY.xy, aPos) + uRowY.z, 0.0, 1.0); vC = gl_Position.xy * 0.5 + 0.5; }\n";
    // premultiplied output. kinds: see struct Draw. The coverage functions are the ones of scene.h (edgeCoverage, lineCoverage, rrectCoverage, arcContains, arcParam) and sdf_font.h (coverage).
    // FIVE programs from one source (a fragment shader with every kind in it is slow on the Mali-T760 at its lowest clock: the cost of a fragment grows with the code the compiler keeps):
    // P_SOLID (a plain colour: rectangles, frames), P_BASIC (ink, line, disc, gradient, band), P_SHAPE (arc, rounded rectangle), P_TEXT (distance field text), P_TEX (feedback, glow passes).
    static constexpr int kPrograms = 5;
    static constexpr const char* kFsDefines[kPrograms] = { "#define P_SOLID 1\n", "#define P_BASIC 1\n", "#define P_SHAPE 1\n", "#define P_TEXT 1\n", "#define P_TEX 1\n" };
    static constexpr const char* kFs =
        "varying highp vec2 vD; varying highp vec2 vP; varying highp vec2 vC;\n"
        "uniform float uKind; uniform vec4 uC0; uniform vec4 uC1; uniform highp float uHalf; uniform highp float uR; uniform highp vec4 uU; uniform float uSoft;\n"
        "uniform highp vec4 uE; uniform highp vec4 uA; uniform highp float uLen; uniform float uTextK; uniform highp vec4 uRR; uniform vec2 uTexel;\n"
        "uniform highp vec3 uPm; uniform vec4 uP0; uniform vec4 uP1; uniform vec4 uP2; uniform vec4 uP3; uniform sampler2D uTex;\n"
        "#if defined(P_BASIC) || defined(P_SHAPE) || defined(P_TEXT)\n"
        "float edge (float x) { float c = clamp (0.5 + x / uSoft, 0.0, 1.0); return uSoft > 1.0 ? c * c * (3.0 - 2.0 * c) : c; }\n"
        "float lineCov (highp float d) { float c = edge (uHalf - d); return uSoft > 1.0 ? c : min (c, 2.0 * uHalf); }\n"
        "vec4 pal (float t) { t = clamp (t, 0.0, 1.0) * 3.0; if (t < 1.0) return mix (uP0, uP1, t); if (t < 2.0) return mix (uP1, uP2, t - 1.0); return mix (uP2, uP3, t - 2.0); }\n"
        "vec4 ink (float t) {\n"
        "  if (uPm.x < 0.5) return uC0;\n"
        "  if (uPm.x < 1.5) t = (vP.x - uPm.y) * uPm.z; else if (uPm.x < 2.5) t = (vP.y - uPm.y) * uPm.z;\n"
        "  return pal (t) * uC0.a;\n"
        "}\n"
        "#endif\n"
        "void main() {\n"
        "#if defined(P_SOLID)\n"
        "  gl_FragColor = uC0;\n"
        "#elif defined(P_BASIC)\n"
        "  if (uKind < 0.5) { gl_FragColor = ink (0.0); return; }\n"
        "  if (uKind < 1.5) {\n"
        "    highp float d = abs (vD.x);\n"
        "    if (uA.z > 0.5) d = length (vec2 (vD.x, max (max (-vD.y, vD.y - uLen), 0.0)));\n"
        "    gl_FragColor = ink (0.0) * lineCov (d); return;\n"
        "  }\n"
        "  if (uKind < 2.5) { gl_FragColor = ink (0.0) * edge (uHalf - length (vD)); return; }\n"
        "  if (uKind < 3.5) { gl_FragColor = mix (uC0, uC1, clamp (vD.x, 0.0, 1.0)); return; }\n"
        "  gl_FragColor = ink (0.0) * clamp (vD.x, 0.0, 1.0);\n"                 // the band: d0 is the coverage
        "#elif defined(P_SHAPE)\n"
        "  if (uKind < 6.5) {\n"   // the ring segment: the ring by the distance from the centre, the ends by cross products of the offset with the directions of the two ends (arcContains of scene.h)
        "    float cov = lineCov (abs (length (vD) - uR));\n"
        "    bool inside = true;\n"
        "    if (uKind < 4.5) inside = uU.x * vD.y - uU.y * vD.x >= 0.0 && vD.x * uU.w - vD.y * uU.z >= 0.0;\n"
        "    else if (uKind < 5.5) inside = ! (uU.z * vD.y - uU.w * vD.x > 0.0 && vD.x * uU.y - vD.y * uU.x > 0.0);\n"
        "    cov = inside ? cov : 0.0;\n"
        "    if (uA.z > 0.5 && uKind < 5.5) { cov = max (cov, lineCov (length (vD - uE.xy))); cov = max (cov, lineCov (length (vD - uE.zw))); }\n"
        "    float t = 0.0;\n"
        "    if (uPm.x > 2.5) { highp float a = atan (vD.y, vD.x) - uA.x; a -= 6.28318530718 * floor (a / 6.28318530718); t = a * uA.y; }\n"
        "    gl_FragColor = ink (t) * cov; return;\n"
        "  }\n"
        "  highp vec2 q = abs (vD) - uRR.xy;\n"
        "  highp float d = length (max (q, 0.0)) + min (max (q.x, q.y), 0.0) - uRR.z;\n"
        "  float cov = edge (-d);\n"
        "  if (uRR.w > 0.0) cov = max (cov - edge (-d - uRR.w), 0.0);\n"
        "  gl_FragColor = ink (0.0) * cov;\n"
        "#elif defined(P_TEXT)\n"
        "  float v = texture2D (uTex, vD).a;\n"
        "  gl_FragColor = ink (0.0) * clamp (0.5 + (v - 0.5) * uTextK, 0.0, 1.0);\n"
        "#else\n"
        "  if (uKind < 10.5) { gl_FragColor = texture2D (uTex, vC) * uC0; return; }\n"
        "  vec2 st = uKind < 12.5 ? vec2 (uTexel.x, 0.0) : vec2 (0.0, uTexel.y);\n"   // the blur: 9 taps from 5 linear samples
        "  vec4 s = texture2D (uTex, vC) * 0.2270270270;\n"
        "  s += (texture2D (uTex, vC + st * 1.3846153846) + texture2D (uTex, vC - st * 1.3846153846)) * 0.3162162162;\n"
        "  s += (texture2D (uTex, vC + st * 3.2307692308) + texture2D (uTex, vC - st * 3.2307692308)) * 0.0702702703;\n"
        "  gl_FragColor = s;\n"
        "#endif\n"
        "}\n";

    static int programFor (int kind, bool painted) noexcept;

    GLuint compile (GLenum type, const char* src, std::string& error);

    // ---------------------------------------------------------------------------------------------------------------------------------------------------------
    // the render node: not "renderD128" by name but every /dev/dri/renderD* in turn (the GPU drivers first), the first one that gives a GBM device, an EGL display and an ES2 ARGB config
    struct Node { std::string path; int rank; };

    static int driverRank (const std::string& path);

    bool tryNode (const std::string& path, std::string& error);

    void dropNode();

    bool openRenderNode (std::string& error);

    bool initGl (std::string& error);

    // ---------------------------------------------------------------------------------------------------------------------------------------------------------
    // DRM (on the shared descriptor) & EGL native fence sync
    bool probeAtomicPlane();

    void initFenceSync();

    bool planeSetLegacy (uint32_t fb);

    bool planeSetAtomic (uint32_t fb, int fenceFd);

    bool planeSet (uint32_t fb, int fenceFd = -1);
    void planeOff();
    void ensureLayerBlock();
    LayerFields makePresentFields (uint32_t fb) const noexcept;
    LayerFields makeHideFields() const noexcept;
    void releaseSurfaceBo (void* p);
    void hidePlane();

    struct Import { uint32_t key = 0, handle = 0, fb = 0; };

    /** The framebuffer of a finished buffer object: imported once (dma-buf -> GEM handle on the display descriptor -> ADDFB2), then cached by the buffer object. 0 on failure. */
    uint32_t framebufferFor (struct gbm_bo* bo, std::string& error);

    void dropImports();

    // ---------------------------------------------------------------------------------------------------------------------------------------------------------
    // the surface of the shown region
    bool createSurface (std::string& error);

    /** Plane off, framebuffers and handles gone, the buffer objects released, the surface destroyed. */
    void teardownSurface();

    /** The two rows of the transform canvas -> clip space for the rotation: clip x = rx[0] * x + rx[1] * y + rx[2], clip y = ry[0] * x + ry[1] * y + ry[2]. */
    void transformRows (float rx[3], float ry[3]) const;
    void setTransform();
    /** The scissor box (GL pixels of the picture buffer) of a canvas rectangle, rounded outward. */
    void scissorBox (const ClipGeom& g, int box[4]) const;
    /** The scissor: the clip of the scene (the picture and the cached layers, not the glow layers) and, while a partial picture is painted, the box of the part that is painted (the picture only). */
    void applyScissor();

    // ---------------------------------------------------------------------------------------------------------------------------------------------------------
    // the scene -> vertices
    static void premul (uint32_t rgba, float* c);
    void add (float x, float y, float d0 = 0.0f, float d1 = 0.0f) { verts_.push_back ({ x, y, d0, d1 }); }
    Draw& begin (int prim, int kind, uint32_t rgba, float half);
    void end() { draws_.back().count = static_cast<int> (verts_.size()) - draws_.back().first; }
    void quad (float x0, float y0, float x1, float y1, float d0a, float d0b, float d1a, float d1b);

    void setPaintU (PaintU& u, const PaintState& p);

    /** A new draw with the current state (style, paint, target). `paint`: whether the op takes its colour from the paint. */
    Draw& beginDraw (int prim, int kind, uint32_t rgba, float half, bool paint);

    using Plan = CellPlan;

    void resetBuildState (const SceneData& s);
    // the current polyline (the whole width until a Curve op says otherwise), continued horizontally to the two edges of its span
    void setCurveOf (const SceneData& s, float firstF, float nF, float x0, float width);

    void buildScene (const SceneData& s, const Plan* plan = nullptr);

    /** The draws of the ops k0 .. k1 - 1; the ops of a cached cell (plan) are skipped, the layer goes onto the picture where its first cell began. */
    void buildOps (const SceneData& s, uint32_t k0, uint32_t k1, const Plan* plan);

    void setTexParams();

    GLuint makeTexture (int w, int h);

    /** The two layers of the bloom (1 / divisor of the picture), made when first needed and again when the size changes. false: they cannot be made (the glow is skipped). */
    bool ensureGlow (int divisor);
    void dropGlow();

    void bindTarget (int target);

    /** The uniforms of a draw; only what differs from the draw before is sent (hundreds of draws of a frame share most of their state). */
    void applyUniforms (const Draw& d);

#ifdef SYNTHYBOY_OVERLAY_BENCH
    // ---------------------------------------------------------------------------------------------------------------------------------------------------------
    // THE MEASURING SCENE (a debug build only: SYNTHYBOY_MPC_OVERLAY_BENCH, never in the product). The helper draws a scene of its own instead of the plugin's, as fast as the pace grid allows, and writes
    // the statistics of every configuration to /tmp/sb-bench-stats.txt. The configuration is the file /tmp/sb-bench.conf (key=value lines, read again when it changes):
    //   id=name  curves=N  points=P (200 .. 1600)  half=0.5 (half width, px)  soft=1  layers=N (full region translucent gradient layers)  glow=0|1|2 (none | a wide faint extra pass per curve | a bloom layer)
    //   feedback=0|1  text=N (strings)  rrects=N  bands=N  stride=1|2 (vblanks per picture)  window=seconds
    struct BenchCfg
    {
        std::string id = "idle";
        int curves = 0, points = 800, layers = 0, glow = 0, feedback = 0, text = 0, rrects = 0, bands = 0, stride = 0;
        float half = 0.5f, soft = 1.0f, window = 6.0f;
    };
    static std::string benchValue (const std::string& text, const char* key, const std::string& def);
    void benchPoll();
    static double benchPercentile (std::vector<float>& v, double q);
    void benchReport();
    void benchRecord (double renderMs, double setMs, double intervalMs);
    void benchScene (SceneData& sd);
    BenchCfg benchCfg_;
    std::vector<std::array<double, 5>> benchTrace_;
    bool benchActive_ = false, benchReported_ = true;
    double benchLastPoll_ = 0.0, benchWindowStart_ = 0.0, benchLastFrameMs_ = 0.0;
    time_t benchMtime_ = 0;
    long benchMtimeNs_ = 0;
    std::vector<float> benchRender_, benchSet_, benchInterval_, benchGen_, benchBuild_, benchSubmit_, benchFinish_;
    unsigned long benchSkippedStart_ = 0, benchLateStart_ = 0, benchFramesStart_ = 0;
    float benchPhase_ = 0.0f;
#endif


    // ---------------------------------------------------------------------------------------------------------------------------------------------------------
    // the cached layers (scene.h, CellBegin): the cells of a scene are drawn into two textures the size of the picture; only the cells that changed (and the cells over them) are drawn again, in a scissor box
    bool ensureLayer (int l);
    void dropLayers();
    void addLayerBlit (int l, const int box[4]);

    /** The boxes of the picture to paint now (canvas pixels): with the age of the back buffer (EGL_EXT_buffer_age) only what changed since that picture: the cells that were drawn again, the places of the ops that are
        drawn every picture (now and the picture before). false: the whole picture (age unknown, a changed clip, the first pictures, or the boxes cover most of it). */
    bool partialBoxes (std::vector<DamageRect>& out);

    /** Brings the layers up to date: what changed since the last picture (a cell whose hash or rectangle is not the one at its place before, a cell that came or went) is drawn again in the layer, in a scissor box, together with the cells that lie over it. */
    bool renderLayers (const SceneData& s, const Plan& plan);

    /** Uploads the vertices and executes the draws (draws_) in order: the clears, the clips, the glow layers, the polygons. The target of every draw is its own (the picture, a glow layer, a cached layer). */
    void runDraws (bool upload = true);

    // ---------------------------------------------------------------------------------------------------------------------------------------------------------
    // one picture
    bool renderAndPresent();

    /** Once a second, right after an update (when nothing of ours holds the display's locks): GETPLANE says our CRTC and our framebuffer. Anything else: another program took the plane; the plugin is
        told with an error that starts with SETPLANE (it moves to the next free plane) and this process ends. */
    bool verifyPlane (uint32_t fb);

    /** The statistics of one picture into the shared block (relaxed atomic stores; the helper is the only writer; the plugin subtracts two snapshots). */
    void publishRender (double t0, double tGen, double tBuilt, double tSubmitted, double tFinished, double t1, const SceneData& s) noexcept;

    /** EGL_KHR_partial_update: tells the driver which parts of the back buffer this picture paints (the boxes of the partial picture, GL / EGL surface pixels, origin bottom left: the
        scissor boxes). Without it a tile-based GPU (Mali, Panfrost) must treat the whole buffer as drawn: it loads every tile of the preserved buffer and writes every tile back. Called
        after the buffer age query (partialBoxes) and before the first draw into the surface, once a picture, only for a partial picture (a full picture damages the whole surface by
        default). Looked up once; the extension missing, or the file /tmp/synthyboy-overlay-nodamage at the first picture, leaves the call out (the buffer age path alone, as before). */
    void setDamageRegion (const std::vector<DamageRect>& boxes);
    /** true: the space separated list holds the token (an extension string). */
    static bool hasToken (const char* list, const char* token) noexcept;
    bool highpFs_ = false;
    bool fenceSync_ = false;
    EGLSyncKHR (*eglCreateSyncKHR_) (EGLDisplay, EGLenum, const EGLint*) = nullptr;
    EGLBoolean (*eglDestroySyncKHR_) (EGLDisplay, EGLSyncKHR) = nullptr;
    EGLint (*eglDupNativeFenceFDANDROID_) (EGLDisplay, EGLSyncKHR) = nullptr;
    struct AtomicPlaneProps
    {
        uint32_t fbId = 0, crtcId = 0, crtcX = 0, crtcY = 0, crtcW = 0, crtcH = 0;
        uint32_t srcX = 0, srcY = 0, srcW = 0, srcH = 0, inFenceFd = 0;
        bool complete() const noexcept
        {
            return fbId && crtcId && crtcX && crtcY && crtcW && crtcH && srcX && srcY && srcW && srcH && inFenceFd;
        }
    } atomicProps_;
    bool damageLooked_ = false;
    EGLBoolean (*eglSetDamageRegion_) (EGLDisplay, EGLSurface, EGLint*, EGLint) = nullptr;
    std::vector<EGLint> damageRects_;

    /** Diagnostics (a file once): what the display's EGL says (extensions) and the age of the back buffer of the first pictures (EGL_EXT_buffer_age): how many pictures ago the buffer was last drawn. */
    void probeBufferAge();
    int probed_ = 0, ages_[24] = {};

    void publishPace() noexcept;

    /** Debug (flag from the hello): while /tmp/synthyboy-overlay-gpu-dump exists, the finished frame is read back (glReadPixels, rows as GL returns them: bottom up) and written to
        /tmp/synthyboy-overlay-gpu-frame.raw (RGBA, premultiplied, bw x bh) with a text file of its numbers, once a second at most. */
    void maybeDump (const SceneData& s, uint32_t seq);

    // ---------------------------------------------------------------------------------------------------------------------------------------------------------
    // the loop
    void onShow (const Msg& m);

    /** The plugin chose another number of vblanks per picture. 1: the plane update follows the render at once (no slot wait): on a panel whose plane update lands on the next vblank wherever in the period it is called
        that is a picture per vblank; 2 and more: the pace grid. */
    void setStride (int s);

    void onHide();

    /** Reads every pending message. false: the helper should end (quit, closed socket). */
    bool drain();

    void loop();

    void cleanupAll();

    struct Pt { float x, y; };

    sbgpu::Api api_;
    SharedBlock* block_ = nullptr;
    int drmFd_ = -1, gbmFd_ = -1;
    uint32_t crtc_ = 0, plane_ = 0, flags_ = 0;
    struct gbm_device* gbm_ = nullptr;
    struct gbm_surface* gsurf_ = nullptr;
    struct gbm_bo* prevBo_ = nullptr;
    LayerBlock* layerBlock_ = nullptr;
    GuardWatcher guardWatcher_;                  // waits on the guard flag of the layer block (futex) and wakes the loop through an eventfd
    GuardGate gate_;
    LoopWakes wakes_;                            // the loop's wake-ups (shared block: loopWakes, loopWakesIdle)
    double lastLayerBlockProbeMs_ = -10000.0;
    int viewIndex_ = -1;
    EGLDisplay dpy_ = EGL_NO_DISPLAY;
    EGLConfig cfg_ = nullptr;
    EGLContext ctx_ = EGL_NO_CONTEXT;
    EGLSurface esurf_ = EGL_NO_SURFACE;
    GLuint layerTex_[2] = {}, layerFbo_[2] = {};
    LayerCache cache_;                           // gpu/cell_cache.h: what the cached layers hold, and the plan of the partial picture
    PartialPaint partial_;
    // Reuse transient frame storage instead of releasing it at every presentation.
    Plan planScratch_;
    std::vector<CellKey> layerKeysScratch_;
    std::vector<DamageRect> layerDamageScratch_, partialBoxesScratch_;
    int layerW_ = 0, layerH_ = 0;
    bool layersOk_ = true;
    int pictureTarget_ = -1;
    bool frameBoxOn_ = false;
    int frameBox_[4] = {};                       // the box (buffer pixels) of the part of the picture that is painted now
    /** The canvas bounding box of a draw's vertices (empty: x1 < x0). A draw that lies outside the box of the partial picture painted now is left out (runDraws). */
    struct DrawBox
    {
        float x0 = 1.0f, y0 = 1.0f, x1 = -1.0f, y1 = -1.0f;
        bool outside (const DamageRect& b) const noexcept
        {
            constexpr float m = 2.0f;           // the scissor box is rounded outward from the canvas box: a margin keeps every draw that can touch it
            return x1 >= x0 && y1 >= y0 && (x1 + m < static_cast<float> (b.x0) || x0 - m > static_cast<float> (b.x1) || y1 + m < static_cast<float> (b.y0) || y0 - m > static_cast<float> (b.y1));
        }
    };
    std::vector<DrawBox> drawBox_;               // per draw of draws_, filled by partialBoxes
    const DamageRect* cullBox_ = nullptr;        // the box of the partial picture painted now (runDraws), or none
    std::vector<DamageRect> layerDamage_, liveBoxes_;   // what changed in the layers this picture, where the live ops are
    uint32_t lastPaintedPx_ = 0;
    bool noSlot_ = true;                         // stride 1 without the slot wait
    bool partialOk_ = true;                      // switched off by /tmp/synthyboy-overlay-nopartial (diagnostics)   // where the picture of the ops being built goes: -1 the window, 2 / 3 a cached layer
    uint32_t lastCached_ = 0, lastRedrawn_ = 0;
    GLuint prog_[kPrograms] = {}, vbo_ = 0, atlasTex_ = 0, feedbackTex_ = 0, glowTex_[2] = {}, glowFbo_[2] = {};
    int glowW_ = 0, glowH_ = 0, curTarget_ = -2, curTex_ = -1;
    bool sceneFeedback_ = false, prevFeedback_ = false;
    struct Locs { GLint rowX = -1, rowY = -1, kind = -1, c0 = -1, c1 = -1, half = -1, r = -1, u = -1, soft = -1, e = -1, a = -1, len = -1, textK = -1, rr = -1, texel = -1, pm = -1, p0 = -1, p1 = -1, p2 = -1, p3 = -1, tex = -1; } u_;
    Locs locs_[kPrograms];
    int curProg_ = -1;
    Draw last_;
    bool haveLast_ = false;
    Import imports_[kMaxLedger];
    std::vector<Vtx> verts_;
    std::vector<Draw> draws_;
    std::vector<Pt> pts_, bandA_, bandB_;
    StyleState style_;
    PaintState paint_;
    int glowDivisor_ = 4, buildTarget_ = -1, wantSamples_ = 0, clipBox_[4] = {};
    bool clipOn_ = false;
    SceneData scene_ {};
    bool shown_ = false, dirty_ = false, planeOn_ = false;
    int w_ = 0, h_ = 0, bw_ = 0, bh_ = 0, panelX_ = 0, panelY_ = 0, rot_ = 90, exitCode_ = 0;
    char viewName_[32] = {};
    const char* endReason_ = "loop ended";
    unsigned long frames_ = 0, late_ = 0, skipped_ = 0;
    int pipe_ = 0, stride_ = 2;
    uint32_t planeChecks_ = 0, curFb_ = 0, planeRefreshes_ = 0;
    double lastVerifyMs_ = 0.0;
    double periodMs_ = 16.67, renderBudgetMs_ = 4.0;
    std::string renderNode_;
    std::unique_ptr<LinuxVblankClock> clock_;
    std::unique_ptr<FramePacer> pacer_;
    double startMs_ = 0.0, lastFrameMs_ = 0.0, lastDumpCheckMs_ = 0.0;
};

} // namespace gpuhelper
