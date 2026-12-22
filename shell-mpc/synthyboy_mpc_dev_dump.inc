// SynthyBoy - MPC VST2 shell: the developer parameter dump (builds with SYNTHYBOY_MPC_WRITE_FILES).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A textual part of synthyboy_mpc.cpp (one translation unit).
#if SYNTHYBOY_MPC_WRITE_FILES
/** The developer parameter dump: the request file `<tmp>/synthyboy-play-log-dump` holds "MODE SLOT" (MODE plain, vst or display; empty: plain, the slot on screen). The answer is `<request>.txt`, written before the
    request is removed: "p INDEX KEY PLAIN" for every engine parameter, for vst and display also "v INDEX NORMALISED" and "display INDEX TEXT" (what getParameter and effGetParamDisplay tell the host), then
    "chunk N", the N bytes of the state chunk and a newline. scripts/xl-ui-test/device.py reads it. Called by the overlay thread once a second; no request: one stat. */
static float pluginGetParameter (AEffect* e, VstInt32 hostIndex);
static VstIntPtr pluginDispatcher (AEffect* e, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt);

static void serveParameterDump()
{
    const std::string request = mpckit::tmpFile ("play-log-dump");
    struct stat st {};
    if (::lstat (request.c_str(), &st) != 0 || ! S_ISREG (st.st_mode))
        return;
    std::string text;
    synthyboy_mpc::safefile::readWholeBounded (request.c_str(), text, 256);
    std::istringstream in (text);
    std::string mode = "plain";
    int slot = -1;
    in >> mode >> slot;
    if (slot < 0)
        slot = synthyboy_mpc::overlay::Service::instance().shownSlot();
    std::string out;
    {
        DevDumpRegistry& reg = DevDumpRegistry::get();
        std::lock_guard<std::mutex> g (reg.m);
        PluginInstance* inst = slot >= 0 && slot < 16 ? reg.bySlot[static_cast<size_t> (slot)] : nullptr;
        if (inst == nullptr && slot < 0)   // no page of the plugin is on screen (a host list covers it): the only live instance, if there is exactly one
        {
            int live = 0;
            for (PluginInstance* p : reg.bySlot)
                if (p != nullptr)
                {
                    inst = p;
                    ++live;
                }
            if (live != 1)
                inst = nullptr;
        }
        if (inst != nullptr)
        {
            const bool wantVst = mode == "vst" || mode == "display", wantDisplay = mode == "display";
            const size_t n = synthyboy::paramCount();
            char line[256];
            std::vector<float> plain (n);
            for (size_t i = 0; i < n; ++i)
            {
                plain[i] = inst->paramMirror[i].load (std::memory_order_relaxed);
                std::snprintf (line, sizeof line, "p %zu %s %.9g\n", i, synthyboy::paramTable()[i].key, static_cast<double> (plain[i]));
                out += line;
            }
            AEffect* const host = inst->hostEffect;
            if (wantVst && host != nullptr)   // the lines of the host's parameter list (host numbers, the N of the skin's `Parameter N`), asked as the host asks
                for (int h = 0; h < synthyboy_mpc::hostmap::kHostCount; ++h)
                {
                    std::snprintf (line, sizeof line, "v %d %.9g\n", h, static_cast<double> (pluginGetParameter (host, h)));
                    out += line;
                }
            if (wantDisplay && host != nullptr)
                for (int h = 0; h < synthyboy_mpc::hostmap::kHostCount; ++h)
                {
                    char buf[synthyboy_mpc::kParamStrBytes] = {};
                    pluginDispatcher (host, effGetParamDisplay, h, 0, buf, 0.0f);
                    std::snprintf (line, sizeof line, "display %d %s\n", h, buf);
                    out += line;
                }
            const std::string chunk = buildStateChunk (inst);
            out += "chunk " + std::to_string (chunk.size()) + "\n";
            out += chunk;
            out += "\n";
        }
    }
    if (! out.empty())
        synthyboy_mpc::safefile::writeReplacing ((request + ".txt").c_str(), out.data(), out.size());
    std::remove (request.c_str());   // after the answer: the reader waits for the request to go
}
#endif
