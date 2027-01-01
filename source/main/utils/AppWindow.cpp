/*
    This source file is part of Rigs of Rods
    Copyright 2026 Rigs of Rods contributors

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

#include "AppWindow.h"

#include "Application.h"

#define SDL_MAIN_HANDLED // We have our own `main()`
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>

using namespace RoR;

namespace {

const Resolution SMALLEST_RESOLUTION = { 800, 600 }; // The menus need that much

Resolution ToPixels(SDL_DisplayMode const& mode)
{
    return { static_cast<int>(std::lround(mode.w * mode.pixel_density)), static_cast<int>(std::lround(mode.h * mode.pixel_density)) };
}

} // namespace

std::string Resolution::ToString() const
{
    return fmt::format("{} x {}", width, height);
}

Resolution Resolution::FromString(std::string const& text)
{
    std::istringstream stream(text);
    Resolution result;
    char separator = 0;
    if (stream >> result.width >> separator >> result.height && separator == 'x')
    {
        return result;
    }
    return Resolution();
}

void AppWindow::InitVideo()
{
    if (SDL_WasInit(SDL_INIT_VIDEO) != 0)
    {
        return;
    }

    SDL_SetMainReady();
#ifdef _WIN32
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON, "101"); // See 'ror.rc'
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON_SMALL, "101");
#else
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11"); // OGRE would have to be built for Wayland
#endif

    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        throw std::runtime_error(fmt::format("SDL_Init() failed: {}", SDL_GetError()));
    }
    const int version = SDL_GetVersion();
    LOG(fmt::format("[RoR|Window] SDL {}.{}.{}, video driver '{}'",
        SDL_VERSIONNUM_MAJOR(version), SDL_VERSIONNUM_MINOR(version), SDL_VERSIONNUM_MICRO(version), SDL_GetCurrentVideoDriver()));
}

Resolution AppWindow::GetDesktopResolution()
{
    AppWindow::InitVideo();
    SDL_DisplayMode const* desktop = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
    return desktop != nullptr ? ToPixels(*desktop) : SMALLEST_RESOLUTION;
}

std::vector<Resolution> AppWindow::GetResolutions() const
{
    std::vector<Resolution> result;
    int count = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(SDL_GetDisplayForWindow(m_window), &count); // Largest first
    for (int i = 0; i < count; i++)
    {
        const Resolution resolution = ToPixels(*modes[i]);
        if (resolution.width >= SMALLEST_RESOLUTION.width && resolution.height >= SMALLEST_RESOLUTION.height
            && std::find(result.begin(), result.end(), resolution) == result.end()) // Comes again for each refresh rate
        {
            result.push_back(resolution);
        }
    }
    SDL_free(modes);
    return result;
}

AppWindow::AppWindow(std::string const& title, int width, int height, bool is_fullscreen, bool is_resizable):
    m_width(std::max(width, SMALLEST_RESOLUTION.width)),
    m_height(std::max(height, SMALLEST_RESOLUTION.height))
{
    AppWindow::InitVideo();

    // OGRE draws into it on its own, whichever render system
    SDL_WindowFlags flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (is_resizable) { flags |= SDL_WINDOW_RESIZABLE; }
    m_window = SDL_CreateWindow(title.c_str(), m_width, m_height, flags);
    if (m_window == nullptr)
    {
        throw std::runtime_error(fmt::format("SDL_CreateWindow() failed: {}", SDL_GetError()));
    }

    if (is_fullscreen)
    {
        this->SetFullscreen(true);
    }
    else
    {
        this->FitToDesktop();
    }
    SDL_ShowWindow(m_window);
    SDL_RaiseWindow(m_window);
    SDL_SyncWindow(m_window);
    LOG(fmt::format("[RoR|Window] Created with {}x{} pixels, fullscreen: {}", this->GetWidth(), this->GetHeight(), this->IsFullscreen()));
}

AppWindow::~AppWindow()
{
    SDL_DestroyWindow(m_window);
    SDL_Quit(); // Also restores the resolution of the desktop
}

void AppWindow::HandleEvent(SDL_Event const& event)
{
    if (m_listener == nullptr)
        return;

    switch (event.type)
    {
    case SDL_EVENT_WINDOW_MOVED:
        m_listener->OnWindowMoved();
        break;

    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        m_listener->OnWindowResized();
        break;

    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        m_listener->OnWindowFocusChanged(event.type == SDL_EVENT_WINDOW_FOCUS_GAINED);
        break;

    case SDL_EVENT_QUIT: // Also sent when the window is closed
        m_listener->OnWindowCloseRequested();
        break;

    default:
        break;
    }
}

void AppWindow::SetFullscreen(bool is_fullscreen)
{
    if (is_fullscreen)
    {
        // The desktop only changes its resolution if ours is another one
        const SDL_DisplayID display = SDL_GetDisplayForWindow(m_window);
        SDL_DisplayMode const* desktop = SDL_GetDesktopDisplayMode(display);
        SDL_DisplayMode mode;
        const bool is_other_mode = desktop != nullptr && (desktop->w != m_width || desktop->h != m_height)
            && SDL_GetClosestFullscreenDisplayMode(display, m_width, m_height, 0.f, /*include_high_density_modes:*/true, &mode);
        SDL_SetWindowFullscreenMode(m_window, is_other_mode ? &mode : nullptr);
    }

    if (!SDL_SetWindowFullscreen(m_window, is_fullscreen))
    {
        LOG(fmt::format("[RoR|Window] Can't switch fullscreen to {}: {}", is_fullscreen, SDL_GetError()));
    }
    SDL_SyncWindow(m_window);

    if (!is_fullscreen)
    {
        this->FitToDesktop();
    }
}

void AppWindow::FitToDesktop()
{
    SDL_Rect area;
    if (!SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(m_window), &area)) // Without the taskbar
        return;

    int top = 0, left = 0, bottom = 0, right = 0;
    SDL_GetWindowBordersSize(m_window, &top, &left, &bottom, &right);
    area.x += left;
    area.y += top;
    area.w -= left + right;
    area.h -= top + bottom;

    const int width = std::min(m_width, area.w);
    const int height = std::min(m_height, area.h);
    SDL_SetWindowSize(m_window, width, height);
    SDL_SetWindowPosition(m_window, area.x + (area.w - width) / 2, area.y + (area.h - height) / 2);
    SDL_SyncWindow(m_window);
}

bool AppWindow::HasFocus() const
{
    return (SDL_GetWindowFlags(m_window) & SDL_WINDOW_INPUT_FOCUS) != 0;
}

bool AppWindow::IsFullscreen() const
{
    return (SDL_GetWindowFlags(m_window) & SDL_WINDOW_FULLSCREEN) != 0;
}

int AppWindow::GetWidth() const
{
    int width = 0;
    SDL_GetWindowSizeInPixels(m_window, &width, nullptr);
    return width;
}

int AppWindow::GetHeight() const
{
    int height = 0;
    SDL_GetWindowSizeInPixels(m_window, nullptr, &height);
    return height;
}

size_t AppWindow::GetNativeHandle() const
{
    const SDL_PropertiesID properties = SDL_GetWindowProperties(m_window);
#ifdef _WIN32
    return reinterpret_cast<size_t>(SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
#else
    return static_cast<size_t>(SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
#endif
}
