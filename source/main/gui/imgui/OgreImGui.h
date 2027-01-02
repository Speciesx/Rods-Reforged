
// -------------------------------------------
// OGRE-IMGUI bindings
// See file 'README-OgreImGui.txt' for details
// -------------------------------------------

/*
    This source file is part of Rigs of Rods
    Copyright 2016-2020 Petr Ohlidal

    For more information, see http://www.rigsofrods.org/

    Rigs of Rods is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 3, as
    published by the Free Software Foundation.

    Rigs of Rods is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
*/

#pragma once

#include "OgreImGuiOverlay.h" // RoR's ported version

#include "InputTypes.h"

#include <imgui.h>
#include <Ogre.h>
#include <memory>
#include <vector>

// DearIMGUI math functions, copypasted from <imgui_internal.h>
static inline ImVec2 operator*(const ImVec2& lhs, const float rhs)              { return ImVec2(lhs.x*rhs, lhs.y*rhs); }
static inline ImVec2 operator/(const ImVec2& lhs, const float rhs)              { return ImVec2(lhs.x/rhs, lhs.y/rhs); }
static inline ImVec2 operator+(const ImVec2& lhs, const ImVec2& rhs)            { return ImVec2(lhs.x+rhs.x, lhs.y+rhs.y); }
static inline ImVec2 operator-(const ImVec2& lhs, const ImVec2& rhs)            { return ImVec2(lhs.x-rhs.x, lhs.y-rhs.y); }
static inline ImVec2 operator*(const ImVec2& lhs, const ImVec2& rhs)            { return ImVec2(lhs.x*rhs.x, lhs.y*rhs.y); }
static inline ImVec2 operator/(const ImVec2& lhs, const ImVec2& rhs)            { return ImVec2(lhs.x/rhs.x, lhs.y/rhs.y); }
static inline ImVec2& operator+=(ImVec2& lhs, const ImVec2& rhs)                { lhs.x += rhs.x; lhs.y += rhs.y; return lhs; }
static inline ImVec2& operator-=(ImVec2& lhs, const ImVec2& rhs)                { lhs.x -= rhs.x; lhs.y -= rhs.y; return lhs; }
static inline ImVec2& operator*=(ImVec2& lhs, const float rhs)                  { lhs.x *= rhs; lhs.y *= rhs; return lhs; }
static inline ImVec2& operator/=(ImVec2& lhs, const float rhs)                  { lhs.x /= rhs; lhs.y /= rhs; return lhs; }

/// DearIMGUI integration.
/// Input handling is done by injecting events from RoR::InputListener to ImGUI
/// Rendering is done via port of Ogre::ImGuiOverlay; this is temporary until we migrate to OGRE 1.12.x
///   however, since our OGRE version doesn't have `OverlayManager::addOverlay()`,
///   we queue it for rendering ourselves via RenderQueueListener
///   (code is shamelessly copy-pasted from OGRE)
class OgreImGui: public Ogre::RenderQueueListener
{
public:
    void Init(float font_scale);
    void ReloadFonts(float font_scale); //!< Must not be called while an ImGui frame is in progress.
    void KeepWindowsOnScreen(); //!< Moves windows back which are outside, such as after the resolution was changed. Call it once per frame.
    void SaveSettings(); //!< Writes window positions and sizes to 'imgui.ini' (config directory) when ImGui asks for it.

    // Input-injecting functions
    void InjectMouseMoved(RoR::MouseState const& mouse);
    void SetMouseButtonState(RoR::MouseButton id, bool down);
    void ResetAllMouseButtons();
    void SetKeyState(RoR::KeyCode key, bool down);
    void InjectText(std::string const& text); //!< UTF-8

    // Ogre::RenderQueueListener
    virtual void renderQueueStarted(Ogre::uint8 queueGroupId,
        const Ogre::String& invocation, bool& skipThisInvocation) override;

private:
    void AddFonts(float font_scale);
    void LoadSettings(); //!< Reads window positions and sizes from 'imgui.ini' (config directory).

    static constexpr const char* IMGUI_SETTINGS_FILE = "imgui.ini";

    std::unique_ptr<Ogre::ImGuiOverlay> m_imgui_overlay;
    ImVec2               m_checked_display_size = ImVec2(0.f, 0.f); //!< See `KeepWindowsOnScreen()`
    std::vector<ImGuiID> m_checked_windows;                         //!< See `KeepWindowsOnScreen()`; the open ones
};
