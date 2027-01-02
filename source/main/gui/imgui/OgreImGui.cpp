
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

#include "OgreImGui.h"

#include "Actor.h"
#include "AppContext.h"
#include "ContentManager.h"
#include "OgreImGuiOverlay.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <Ogre.h>
#include <algorithm>

using namespace RoR;

void OgreImGui::Init(float font_scale)
{
    m_imgui_overlay = std::unique_ptr<Ogre::ImGuiOverlay>(new Ogre::ImGuiOverlay());

    ImGuiIO& io = ImGui::GetIO();

    // Window positions and sizes are kept in 'imgui.ini' in the config directory. ImGui would read and write the file
    // itself, relative to the working directory - we go through OGRE's resource system instead (see `SaveSettings()`).
    io.IniFilename = nullptr;
    this->LoadSettings();

    // Keyboard mapping. ImGui will use those indices to peek into the io.KeyDown[] array that we will update during the application lifetime.
    io.KeyMap[ImGuiKey_Tab] = KC_TAB;
    io.KeyMap[ImGuiKey_LeftArrow] = KC_LEFT;
    io.KeyMap[ImGuiKey_RightArrow] = KC_RIGHT;
    io.KeyMap[ImGuiKey_UpArrow] = KC_UP;
    io.KeyMap[ImGuiKey_DownArrow] = KC_DOWN;
    io.KeyMap[ImGuiKey_PageUp] = KC_PGUP;
    io.KeyMap[ImGuiKey_PageDown] = KC_PGDOWN;
    io.KeyMap[ImGuiKey_Home] = KC_HOME;
    io.KeyMap[ImGuiKey_End] = KC_END;
    io.KeyMap[ImGuiKey_Delete] = KC_DELETE;
    io.KeyMap[ImGuiKey_Backspace] = KC_BACK;
    io.KeyMap[ImGuiKey_Enter] = KC_RETURN;
    io.KeyMap[ImGuiKey_Escape] = KC_ESCAPE;
    io.KeyMap[ImGuiKey_A] = KC_A;
    io.KeyMap[ImGuiKey_C] = KC_C;
    io.KeyMap[ImGuiKey_V] = KC_V;
    io.KeyMap[ImGuiKey_X] = KC_X;
    io.KeyMap[ImGuiKey_Y] = KC_Y;
    io.KeyMap[ImGuiKey_Z] = KC_Z;
    io.KeyMap[ImGuiKey_Slash] = KC_SLASH;

    // Load font
    this->AddFonts(font_scale);

    // Start rendering
    m_imgui_overlay->setZOrder(300);
    m_imgui_overlay->initialise(); // Build font texture
    m_imgui_overlay->show();
}

void OgreImGui::LoadSettings()
{
    try
    {
        if (Ogre::ResourceGroupManager::getSingleton().resourceExists(RGN_CONFIG, IMGUI_SETTINGS_FILE))
        {
            Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().openResource(IMGUI_SETTINGS_FILE, RGN_CONFIG);
            const std::string data = stream->getAsString();
            ImGui::LoadIniSettingsFromMemory(data.c_str(), data.size());
        }
    }
    catch (std::exception& e)
    {
        RoR::LogFormat("[RoR|GUI] Error reading file '%s' (resource group '%s'), message: '%s'",
            IMGUI_SETTINGS_FILE, RGN_CONFIG, e.what());
    }
}

void OgreImGui::KeepWindowsOnScreen()
{
    // Positions are saved in pixels. ImGui itself only makes sure that a small edge of a window can still be seen.
    // Each window is checked when it opens and when the display size changes; in between, the player may move it anywhere.
    const ImVec2 display_size = ImGui::GetIO().DisplaySize;
    if (display_size.x <= 0.f || display_size.y <= 0.f) // Minimized
        return;

    if (display_size.x != m_checked_display_size.x || display_size.y != m_checked_display_size.y)
    {
        m_checked_display_size = display_size;
        m_checked_windows.clear();
    }

    const ImVec2 padding = ImGui::GetStyle().DisplaySafeAreaPadding;
    std::vector<ImGuiID> open_windows;
    for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows)
    {
        if (!window->WasActive || (window->Flags & (ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip)) != 0)
            continue;

        if (std::find(m_checked_windows.begin(), m_checked_windows.end(), window->ID) == m_checked_windows.end())
        {
            if (window->AutoFitFramesX > 0 || window->AutoFitFramesY > 0 || window->HiddenFramesCanSkipItems > 0 || window->HiddenFramesCannotSkipItems > 0)
                continue; // It doesn't know its size yet

            const ImVec2 max_size(display_size.x - 2.f * padding.x, display_size.y - 2.f * padding.y);
            const ImVec2 size(std::min(window->Size.x, max_size.x), std::min(window->Size.y, max_size.y));
            if (window->SizeFull.x > max_size.x || window->SizeFull.y > max_size.y)
            {
                ImGui::SetWindowSize(window, ImVec2(std::min(window->SizeFull.x, max_size.x), std::min(window->SizeFull.y, max_size.y)));
            }
            const ImVec2 pos(
                std::max(padding.x, std::min(window->Pos.x, display_size.x - padding.x - size.x)),
                std::max(padding.y, std::min(window->Pos.y, display_size.y - padding.y - size.y)));
            if (pos.x != window->Pos.x || pos.y != window->Pos.y)
            {
                ImGui::SetWindowPos(window, pos);
                ImGui::MarkIniSettingsDirty(window);
            }
        }
        open_windows.push_back(window->ID);
    }
    m_checked_windows = open_windows;
}

void OgreImGui::SaveSettings()
{
    ImGuiIO& io = ImGui::GetIO();
    if (!io.WantSaveIniSettings)
    {
        return;
    }
    io.WantSaveIniSettings = false;

    try
    {
        size_t size = 0;
        const char* data = ImGui::SaveIniSettingsToMemory(&size);
        Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().createResource(
            IMGUI_SETTINGS_FILE, RGN_CONFIG, /*overwrite=*/true);
        stream->write(data, size);
    }
    catch (std::exception& e)
    {
        RoR::LogFormat("[RoR|GUI] Error writing file '%s' (resource group '%s'), message: '%s'",
            IMGUI_SETTINGS_FILE, RGN_CONFIG, e.what());
    }
}

void OgreImGui::ReloadFonts(float font_scale)
{
    ImGui::GetIO().Fonts->Clear();
    this->AddFonts(font_scale);
    m_imgui_overlay->rebuildFontTexture();
}

void OgreImGui::AddFonts(float font_scale)
{
    m_imgui_overlay->addFont("rigsofrods/fonts/Roboto-Medium",
        ContentManager::ResourcePack::FONTS.resource_group_name, font_scale);

    // Large copy for big text (dashboard gauges): drawing the normal font 3x larger looks blocky.
    // Latin-1 only, to keep the font texture small. Picked by `ImDrawList::AddText(..., font_size)` in AngelScript.
    static const ImWchar LARGE_FONT_RANGES[] = { 0x0020, 0x00FF, 0 };
    m_imgui_overlay->addFont("rigsofrods/fonts/Roboto-Medium",
        ContentManager::ResourcePack::FONTS.resource_group_name, font_scale * 3.f, LARGE_FONT_RANGES);
}

void OgreImGui::InjectMouseMoved(RoR::MouseState const& mouse)
{

    ImGuiIO& io = ImGui::GetIO();

    io.MousePos.x = mouse.X.abs;
    io.MousePos.y = mouse.Y.abs;
    io.MouseWheel = Ogre::Math::Clamp((float)mouse.Z.rel, -1/3.f, 1/3.f);
}

void OgreImGui::SetMouseButtonState(RoR::MouseButton id, bool down)
{
    ImGuiIO& io = ImGui::GetIO();
    if (id >= 0 && id < 5)
    {
        io.MouseDown[id] = down;
    }
}

void OgreImGui::ResetAllMouseButtons()
{
    ImGuiIO& io = ImGui::GetIO();
    io.MouseDown[0] = false;
    io.MouseDown[1] = false;
    io.MouseDown[2] = false;
    io.MouseDown[3] = false;
    io.MouseDown[4] = false;
}

void OgreImGui::SetKeyState(RoR::KeyCode key, bool down)
{
    ImGui::GetIO().KeysDown[key] = down;
}

void OgreImGui::InjectText(std::string const& text)
{
    ImGui::GetIO().AddInputCharactersUTF8(text.c_str());
}

void OgreImGui::renderQueueStarted(Ogre::uint8 queueGroupId,
        const Ogre::String& invocation, bool& skipThisInvocation)
{
    // Shamelessly copy-pasted from `Ogre::OverlaySystem::renderQueueStarted()`
    if(queueGroupId == Ogre::RENDER_QUEUE_OVERLAY)
    {
        Ogre::Viewport* vp = Ogre::Root::getSingletonPtr()->getRenderSystem()->_getViewport();
        if(vp != NULL)
        {
            Ogre::SceneManager* sceneMgr = vp->getCamera()->getSceneManager();
            if (vp->getOverlaysEnabled() && sceneMgr->_getCurrentRenderStage() != Ogre::SceneManager::IRS_RENDER_TO_TEXTURE)
            {
                // Checking `sceneMgr->_getCurrentRenderStage() == Ogre::SceneManager::IRS_RENDER_TO_TEXTURE`)
                // doesn't do the trick if the RTT is updated by calling `Ogre::RenderTarget::update()` by hand,
                // which we do frequently.
                // To compensate, we also check if the active viewport matches our screen viewport.
                Ogre::Viewport* vp_target = App::GetAppContext()->GetViewport();
                if (vp == vp_target)
                {
                    m_imgui_overlay->_findVisibleObjects(vp->getCamera(), sceneMgr->getRenderQueue(), vp);
                }
            }
        }
    }
}
