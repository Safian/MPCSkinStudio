// SynthyBoy - core: ContentPack format, manifest parser, and verification (docs/ARCHITECTURE.md 6).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace synthyboy
{
struct ContentPackFile
{
    std::string path;
    std::string sha256;
    size_t size = 0;
    /** Optional, for the wavetable browser: the category the file is listed under and the name it is shown with. Empty: the browser takes the first folder of
        `path` as the category ("Analog/saw_stack.wav" -> "Analog"; a file in the root of the pack: the pack's `name`) and the file name without its extension as the title. A manifest without
        these keys reads as before; a longer text than 63 bytes is cut. */
    std::string category;
    std::string title;
};

struct ContentPackInfo
{
    int schemaVersion = 1;
    std::string id;
    std::string name;
    std::string version;
    std::string license;
    std::string attribution;
    std::string kind; // "presets" | "wavetables" | "samples"
    std::string requiresPlugin;
    std::string description;
    std::vector<ContentPackFile> files;
};

/** Parses a contentpack.json document into out. Returns true on success. */
bool parseContentPackManifest (const void* data, size_t size, ContentPackInfo& out) noexcept;

/** Serializes a ContentPackInfo into a valid contentpack.json string. */
std::string serializeContentPackManifest (const ContentPackInfo& info);
} // namespace synthyboy
