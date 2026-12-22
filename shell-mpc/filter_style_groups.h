// SynthyBoy - MPC native filter STYLE list: every filter model is a group, its styles are the rows.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The filter page has one dropdown that shows the style. Its list is two-level (the model is the group, the styles of the model are the rows; a model with one style is a
// final row of the first level), and the chosen row writes the model and the style together. A row's value is its flat index over all (model, style) pairs, normalised.
#pragma once

#include <algorithm>
#include <cmath>

#include "native_choice_list.h"
#include "synthyboy/filters/filter_types.h"

namespace synthyboy_mpc::nativeui::filterstyles
{
constexpr int kModels = synthyboy::filters::kLastExtraModel + 1;

/** The row index of (model, style): the number of styles of the models before it plus the style. */
inline int flatIndex (int model, int style) noexcept
{
    int index = 0;
    for (int m = 0; m < model; ++m)
        index += synthyboy::filters::filterModelStyleCount (m);
    return index + style;
}

inline int rowCount() noexcept { return flatIndex (kModels, 0); }

inline float rowValue (int model, int style) noexcept
{
    const int last = rowCount() - 1;
    return last > 0 ? static_cast<float> (flatIndex (model, style)) / static_cast<float> (last) : 0.0f;
}

/** The model and style of a row value (the nearest row); false when the table is empty. */
inline bool decode (float value, int& model, int& style) noexcept
{
    const int last = rowCount() - 1;
    if (last < 0)
        return false;
    int index = static_cast<int> (std::lround (std::clamp (value, 0.0f, 1.0f) * static_cast<float> (last)));
    for (model = 0; model < kModels; ++model)
    {
        const int count = synthyboy::filters::filterModelStyleCount (model);
        if (index < count)
        {
            style = index;
            return true;
        }
        index -= count;
    }
    return false;
}

/** Fills `items` with the grouped list; `modelName (m)` and `styleName (m, s)` give the row texts. Returns the row of the current (model, style). */
template <class ModelName, class StyleName>
inline int populate (choicelist::Items& items, int currentModel, int currentStyle, ModelName&& modelName, StyleName&& styleName) noexcept
{
    for (int model = 0; model < kModels; ++model)
    {
        const int count = synthyboy::filters::filterModelStyleCount (model);
        const int first = items.count;
        for (int style = 0; style < count; ++style)
            if (! items.add (count > 1 ? styleName (model, style) : modelName (model), rowValue (model, style)))
                return -1;
        if (count == 1)
            items.addRootItem (first);
        else if (count > 1)
            items.addGroupRange (modelName (model), first, items.count);
    }
    return flatIndex (currentModel, currentStyle);
}
} // namespace synthyboy_mpc::nativeui::filterstyles
