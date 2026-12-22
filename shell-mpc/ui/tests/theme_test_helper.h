// SynthyBoy - host test helper: loads the repository's components/{colors,sizes}.json into ui::theme before drawing.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "../theme_loader.h"

namespace synthyboy_mpc { namespace ui { namespace theme {

inline std::string findRepoComponentsDir()
{
    namespace fs = std::filesystem;
    auto hasBoth = [] (const fs::path& dir) -> bool
    {
        std::error_code ec;
        return fs::is_regular_file (dir / "colors.json", ec) && ! ec
            && fs::is_regular_file (dir / "sizes.json", ec) && ! ec;
    };
    auto walkUp = [&] (fs::path base) -> std::string
    {
        std::error_code ec;
        if (base.empty())
            return {};
        base = fs::weakly_canonical (base, ec);
        while (! base.empty())
        {
            const fs::path cand = base / "components";
            if (hasBoth (cand))
                return cand.string();
            const fs::path parent = base.parent_path();
            if (parent == base)
                break;
            base = parent;
        }
        return {};
    };

#ifdef SYNTHYBOY_REPO_ROOT
    if (hasBoth (fs::path (SYNTHYBOY_REPO_ROOT) / "components"))
        return (fs::path (SYNTHYBOY_REPO_ROOT) / "components").string();
#endif
    if (const char* env = std::getenv ("SYNTHYBOY_REPO_ROOT"); env && env[0] != '\0')
    {
        const fs::path cand = fs::path (env) / "components";
        if (hasBoth (cand))
            return cand.string();
    }
    std::error_code ec;
    const fs::path cwd = fs::current_path (ec);
    if (! ec)
    {
        if (const std::string found = walkUp (cwd); ! found.empty())
            return found;
    }
    const fs::path filePath (__FILE__);
    if (filePath.is_absolute())
    {
        if (const std::string found = walkUp (filePath.parent_path()); ! found.empty())
            return found;
    }
    else if (! ec)
    {
        if (const std::string found = walkUp ((cwd / filePath).parent_path()); ! found.empty())
            return found;
    }
    return {};
}

inline bool initThemeFromRepo()
{
    const std::string dir = findRepoComponentsDir();
    std::string err;
    if (dir.empty())
    {
        std::fprintf (stderr, "theme_test_helper: cannot locate components/{colors,sizes}.json\n");
        std::abort();
    }
    if (! ensureLoaded (dir, err))
    {
        std::fprintf (stderr, "theme_test_helper: %s\n", err.c_str());
        std::abort();
    }
    return true;
}

#ifndef SYNTHYBOY_THEME_NO_AUTOINIT
inline const bool kAutoThemeInit = initThemeFromRepo();
#endif

}}} // namespace synthyboy_mpc::ui::theme
