// SynthyBoy - the GPU helper of the MPC overlay: render node, EGL / GBM / GLES set-up, the surface and the buffer-age probe.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "helper.h"

namespace gpuhelper
{
int Helper::programFor (int kind, bool painted) noexcept
{
    if (kind == 0)
        return painted ? 1 : 0;
    if (kind == 1 || kind == 2 || kind == 3 || kind == 9)
        return 1;
    if ((kind >= 4 && kind <= 6) || kind == 8)
        return 2;
    return kind == 7 ? 3 : 4;
}

GLuint Helper::compile (GLenum type, const char* src, std::string& error)
{
    GLuint s = api_.glCreateShader (type);
    api_.glShaderSource (s, 1, &src, nullptr);
    api_.glCompileShader (s);
    GLint ok = 0;
    api_.glGetShaderiv (s, GL_COMPILE_STATUS, &ok);
    if (! ok)
    {
        char log[512] = {};
        api_.glGetShaderInfoLog (s, sizeof log, nullptr, log);
        error = std::string ("shader: ") + log;
        return 0;
    }
    return s;
}

int Helper::driverRank (const std::string& path)
{
    const int fd = ::open (path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return 99;
    char name[64] = {};
    drm_version v;
    std::memset (&v, 0, sizeof v);
    v.name = name;
    v.name_len = sizeof name - 1;
    const int rc = ioctl (fd, DRM_IOCTL_VERSION, &v);
    ::close (fd);
    if (rc < 0)
        return 50;
    const std::string n (name, v.name_len < sizeof name ? v.name_len : sizeof name - 1);
    for (const char* gpu : { "panthor", "panfrost", "lima", "etnaviv", "v3d", "vc4" })
        if (n.compare (0, std::strlen (gpu), gpu) == 0)
            return 0;
    return n.compare (0, 6, "vgem") == 0 ? 90 : 10;
}

bool Helper::tryNode (const std::string& path, std::string& error)
{
    gbmFd_ = ::open (path.c_str(), O_RDWR | O_CLOEXEC);
    if (gbmFd_ < 0)
    {
        error = "open " + path + ": " + std::strerror (errno);
        return false;
    }
    gbm_ = api_.gbm_create_device (gbmFd_);
    if (! gbm_)
    {
        error = path + ": gbm_create_device failed";
        return false;
    }
    dpy_ = EGL_NO_DISPLAY;
    if (api_.eglGetPlatformDisplay)
        dpy_ = api_.eglGetPlatformDisplay (EGL_PLATFORM_GBM_KHR, gbm_, nullptr);
    if (dpy_ == EGL_NO_DISPLAY)
        dpy_ = api_.eglGetDisplay (reinterpret_cast<EGLNativeDisplayType> (gbm_));
    EGLint major = 0, minor = 0;
    if (dpy_ == EGL_NO_DISPLAY || ! api_.eglInitialize (dpy_, &major, &minor))
    {
        error = path + ": eglInitialize failed";
        dpy_ = EGL_NO_DISPLAY;
        return false;
    }
    api_.eglBindAPI (EGL_OPENGL_ES_API);
    EGLint n = 0;
    api_.eglGetConfigs (dpy_, nullptr, 0, &n);
    std::vector<EGLConfig> all (static_cast<size_t> (n > 0 ? n : 1));
    api_.eglGetConfigs (dpy_, all.data(), n, &n);
    cfg_ = nullptr;
    for (int i = 0; i < n && ! cfg_; ++i)
    {
        EGLint rt = 0, st = 0, r = 0, g = 0, b = 0, a = 0, s = 0, vis = 0;
        api_.eglGetConfigAttrib (dpy_, all[static_cast<size_t> (i)], EGL_RENDERABLE_TYPE, &rt);
        api_.eglGetConfigAttrib (dpy_, all[static_cast<size_t> (i)], EGL_SURFACE_TYPE, &st);
        api_.eglGetConfigAttrib (dpy_, all[static_cast<size_t> (i)], EGL_RED_SIZE, &r);
        api_.eglGetConfigAttrib (dpy_, all[static_cast<size_t> (i)], EGL_GREEN_SIZE, &g);
        api_.eglGetConfigAttrib (dpy_, all[static_cast<size_t> (i)], EGL_BLUE_SIZE, &b);
        api_.eglGetConfigAttrib (dpy_, all[static_cast<size_t> (i)], EGL_ALPHA_SIZE, &a);
        api_.eglGetConfigAttrib (dpy_, all[static_cast<size_t> (i)], EGL_SAMPLES, &s);
        api_.eglGetConfigAttrib (dpy_, all[static_cast<size_t> (i)], EGL_NATIVE_VISUAL_ID, &vis);
        if ((rt & EGL_OPENGL_ES2_BIT) && (st & EGL_WINDOW_BIT) && r == 8 && g == 8 && b == 8 && a == 8 && s == wantSamples_ && static_cast<uint32_t> (vis) == GBM_FORMAT_ARGB8888)
            cfg_ = all[static_cast<size_t> (i)];
    }
    if (! cfg_)
    {
        error = path + ": no EGL config (ES2, window, ARGB8888)";
        return false;
    }
    return true;
}

void Helper::dropNode()
{
    if (dpy_ != EGL_NO_DISPLAY)
        api_.eglTerminate (dpy_);
    dpy_ = EGL_NO_DISPLAY;
    if (gbm_)
        api_.gbm_device_destroy (gbm_);
    gbm_ = nullptr;
    if (gbmFd_ >= 0)
        ::close (gbmFd_);
    gbmFd_ = -1;
}

bool Helper::openRenderNode (std::string& error)
{
    std::vector<Node> nodes;
    if (const char* env = std::getenv ("SYNTHYBOY_OVERLAY_RENDER_NODE"))
        if (*env)
            nodes.push_back ({ env, -1 });
    if (DIR* d = opendir ("/dev/dri"))
    {
        while (dirent* e = readdir (d))
            if (std::strncmp (e->d_name, "renderD", 7) == 0)
            {
                const std::string path = std::string ("/dev/dri/") + e->d_name;
                nodes.push_back ({ path, driverRank (path) });
            }
        closedir (d);
    }
    std::sort (nodes.begin(), nodes.end(), [] (const Node& a, const Node& b) { return a.rank != b.rank ? a.rank < b.rank : a.path < b.path; });
    if (nodes.empty())
    {
        error = "no render node in /dev/dri";
        return false;
    }
    std::string all;
    for (const Node& n : nodes)
    {
        std::string why;
        if (tryNode (n.path, why))
        {
            renderNode_ = n.path;
            return true;
        }
        all += (all.empty() ? "" : "; ") + why;
        dropNode();
    }
    error = "no usable render node: " + all;
    return false;
}

bool Helper::initGl (std::string& error)
{
    if (const char* ms = std::getenv ("SYNTHYBOY_OVERLAY_MSAA"))   // a measurement switch: an EGL configuration with this many samples (0 = none, the default)
        wantSamples_ = std::atoi (ms);
#ifdef SYNTHYBOY_OVERLAY_BENCH
    if (FILE* f = std::fopen ("/tmp/sb-bench-msaa", "r"))   // the measuring build: the file names the number of samples (the helper is restarted to change it)
    {
        int n = 0;
        if (std::fscanf (f, "%d", &n) == 1)
            wantSamples_ = n;
        std::fclose (f);
    }
#endif
    if (! api_.load (error))
        return false;
    if (! openRenderNode (error))
        return false;
    const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    ctx_ = api_.eglCreateContext (dpy_, cfg_, EGL_NO_CONTEXT, ca);
    if (ctx_ == EGL_NO_CONTEXT)
    {
        error = "eglCreateContext failed";
        return false;
    }
    // without a surface (EGL_KHR_surfaceless_context): the shaders can be made before any region is known
    if (! api_.eglMakeCurrent (dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_))
    {
        error = "eglMakeCurrent without a surface failed (no surfaceless context)";
        return false;
    }
    GLuint vs = compile (GL_VERTEX_SHADER, kVs, error);
    if (! vs)
        return false;
    highpFs_ = ::access (mpckit::tmpFile ("overlay-highp").c_str(), F_OK) == 0;
    const char* fsPrec = highpFs_ ? "precision highp float;\n" : "precision mediump float;\n";
    for (int pi = 0; pi < kPrograms; ++pi)
    {
        const std::string src = std::string (kFsDefines[pi]) + fsPrec + kFs;
        GLuint fs = compile (GL_FRAGMENT_SHADER, src.c_str(), error);
        if (! fs)
            return false;
        prog_[pi] = api_.glCreateProgram();
        api_.glAttachShader (prog_[pi], vs);
        api_.glAttachShader (prog_[pi], fs);
        api_.glBindAttribLocation (prog_[pi], 0, "aPos");
        api_.glBindAttribLocation (prog_[pi], 1, "aD");
        api_.glLinkProgram (prog_[pi]);
        GLint ok = 0;
        api_.glGetProgramiv (prog_[pi], GL_LINK_STATUS, &ok);
        if (! ok)
        {
            char log[512] = {};
            api_.glGetProgramInfoLog (prog_[pi], sizeof log, nullptr, log);
            error = std::string ("link: ") + log;
            return false;
        }
        api_.glUseProgram (prog_[pi]);
        auto loc = [&] (const char* name) { return api_.glGetUniformLocation (prog_[pi], name); };
        Locs& u = locs_[pi];
        u.rowX = loc ("uRowX"); u.rowY = loc ("uRowY"); u.kind = loc ("uKind"); u.c0 = loc ("uC0"); u.c1 = loc ("uC1"); u.half = loc ("uHalf"); u.r = loc ("uR"); u.u = loc ("uU");
        u.soft = loc ("uSoft"); u.e = loc ("uE"); u.a = loc ("uA"); u.len = loc ("uLen"); u.textK = loc ("uTextK"); u.rr = loc ("uRR"); u.texel = loc ("uTexel"); u.pm = loc ("uPm");
        u.p0 = loc ("uP0"); u.p1 = loc ("uP1"); u.p2 = loc ("uP2"); u.p3 = loc ("uP3"); u.tex = loc ("uTex");
        api_.glUniform1i (u.tex, 0);
    }
    u_ = locs_[0];
    curProg_ = 0;
    // the font atlas (alpha, bilinear): the signed distance field of sdf_font_data.h
    api_.glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
    api_.glGenTextures (1, &atlasTex_);
    api_.glBindTexture (GL_TEXTURE_2D, atlasTex_);
    api_.glTexImage2D (GL_TEXTURE_2D, 0, GL_ALPHA, synthyboy_mpc::overlay::sdf::kAtlasW, synthyboy_mpc::overlay::sdf::kAtlasH * synthyboy_mpc::overlay::sdf::kNumFaces, 0, GL_ALPHA, GL_UNSIGNED_BYTE, synthyboy_mpc::overlay::sdf::kAtlas);
    setTexParams();
    api_.glGenBuffers (1, &vbo_);
    api_.glBindBuffer (GL_ARRAY_BUFFER, vbo_);
    api_.glEnableVertexAttribArray (0);
    api_.glEnableVertexAttribArray (1);
    api_.glVertexAttribPointer (0, 2, GL_FLOAT, 0, sizeof (Vtx), reinterpret_cast<const void*> (0));
    api_.glVertexAttribPointer (1, 2, GL_FLOAT, 0, sizeof (Vtx), reinterpret_cast<const void*> (8));
    api_.glEnable (GL_BLEND);
    api_.glBlendFunc (GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    verts_.reserve (8192);
    draws_.reserve (64);
    initFenceSync();
    return api_.glGetError() == 0;
}

bool Helper::createSurface (std::string& error)
{
    gsurf_ = api_.gbm_surface_create (gbm_, static_cast<uint32_t> (bw_), static_cast<uint32_t> (bh_), GBM_FORMAT_ARGB8888, GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT);
    if (! gsurf_)
    {
        error = "gbm_surface_create failed";
        return false;
    }
    esurf_ = api_.eglCreateWindowSurface (dpy_, cfg_, reinterpret_cast<EGLNativeWindowType> (gsurf_), nullptr);
    if (esurf_ == EGL_NO_SURFACE)
    {
        error = "eglCreateWindowSurface failed";
        return false;
    }
    if (! api_.eglMakeCurrent (dpy_, esurf_, esurf_, ctx_))
    {
        error = "eglMakeCurrent failed";
        return false;
    }
    api_.eglSwapInterval (dpy_, 0);
    api_.glViewport (0, 0, bw_, bh_);
    feedbackTex_ = makeTexture (bw_, bh_);      // the previous picture, for the Feedback op (copied after every picture that needs it)
    api_.glBindFramebuffer (GL_FRAMEBUFFER, 0);
    prevFeedback_ = false;
    return true;
}

void Helper::teardownSurface()
{
    if (planeOn_)
        hidePlane();
    dropImports();
    if (prevBo_)
    {
        api_.gbm_surface_release_buffer (gsurf_, prevBo_);
        prevBo_ = nullptr;
    }
    if (feedbackTex_ && esurf_ != EGL_NO_SURFACE)
    {
        api_.glBindFramebuffer (GL_FRAMEBUFFER, 0);
        api_.glDeleteTextures (1, &feedbackTex_);
        dropGlow();
        dropLayers();
    }
    feedbackTex_ = 0;
    if (dpy_ != EGL_NO_DISPLAY)
        api_.eglMakeCurrent (dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_);
    if (esurf_ != EGL_NO_SURFACE)
        api_.eglDestroySurface (dpy_, esurf_);
    esurf_ = EGL_NO_SURFACE;
    if (gsurf_)
        api_.gbm_surface_destroy (gsurf_);
    gsurf_ = nullptr;
    shown_ = false;
}

bool Helper::hasToken (const char* list, const char* token) noexcept
{
    const size_t n = std::strlen (token);
    for (const char* p = list; (p = std::strstr (p, token)) != nullptr; p += n)
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0'))
            return true;
    return false;
}

void Helper::probeBufferAge()
{
    if (probed_ >= 24)
        return;
    EGLint age = -1;
    const EGLBoolean ok = api_.eglQuerySurface (dpy_, esurf_, 0x313D /* EGL_BUFFER_AGE_EXT */, &age);
    ages_[probed_++] = ok ? age : -2;
    if (probed_ == 24)
    {
        {
            // one diagnostic file, written once: through the bounded writer (no symlink followed, mode 0644)
            char text[4096];
            const char* ext = api_.eglQueryString (dpy_, 0x3055 /* EGL_EXTENSIONS */);
            int n = std::snprintf (text, sizeof text, "extensions: %s\nbuffer age of pictures 1..24:", ext != nullptr ? ext : "(none)");
            for (int i = 0; i < 24 && n > 0 && static_cast<size_t> (n) < sizeof text - 16; ++i)
                n += std::snprintf (text + n, sizeof text - static_cast<size_t> (n), " %d", ages_[i]);
            if (n > 0 && static_cast<size_t> (n) < sizeof text - 2)
                text[n++] = '\n';
#if SYNTHYBOY_MPC_WRITE_FILES   // the release build (write_files.h) writes no probe file
            if (n > 0)
                synthyboy_mpc::safefile::writeSmall (mpckit::tmpFile ("overlay-gpu-egl.txt").c_str(), text, static_cast<size_t> (n < static_cast<int> (sizeof text) ? n : static_cast<int> (sizeof text) - 1));
#endif
        }
    }
}
} // namespace gpuhelper
