/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2020 Petr Ohlidal

    For more information, see http://www.rigsofrods.org/

    Rigs of Rods is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 3, as
    published by the Free Software Foundation.

    Rigs of Rods is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
*/

/// @file
/// @brief Live settings for the active water (Hydrax or the standard water), Tools menu.

#pragma once

#include "Application.h"
#include "HydraxPreset.h"

#include <OgreVector2.h>

#include <string>
#include <vector>

namespace RoR {

class HydraxWater;

namespace GUI {

/// Controls that exist for several backends share one widget, controls that the active backend lacks are not shown.
class WaterControlsPanel
{
public:
    void SetVisible(bool visible)
    {
        m_is_visible = visible;
        if (visible)
        {
            // Re-read the edit fields of the 'Apply' buttons from the live objects
            m_grid_complexity_valid = false;
            m_components_valid = false;
            m_are_presets_valid = false;
        }
    }
    bool IsVisible() const { return m_is_visible; }
    bool IsHovered() const { return IsVisible() && m_is_hovered; }

    void Draw();

private:
    bool m_is_visible = false;
    bool m_is_hovered = false;

    int m_grid_complexity = 200;                                  //!< applied by button
    bool m_grid_complexity_valid = false;

    int m_components = 0;                                         //!< Hydrax components to apply (bit mask)
    bool m_components_valid = false;

    Ogre::Vector2 m_hydrax_size = Ogre::Vector2::ZERO;               //!< window size while Hydrax is active (player can resize)
    bool m_was_fitted = false;                                    //!< last frame the window fitted its content (no Hydrax)

    std::vector<HydraxPreset> m_presets;                          //!< Hydrax presets (.hdx): built-in and own
    bool m_are_presets_valid = false;
    int m_preset_index = 0;
    std::string m_preset_select_after_refresh;                    //!< select this preset (file name) when the list is read again
    char m_save_name[65] = {};
    bool m_is_save_overwrite_allowed = false;
    std::string m_preset_status;
    bool m_is_preset_status_error = false;

    void DrawPresets(HydraxWater* hx_water);
};

} // namespace GUI
} // namespace RoR
