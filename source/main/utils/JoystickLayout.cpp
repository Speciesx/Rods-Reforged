/*
    This source file is part of Rigs of Rods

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

#include "JoystickLayout.h"

#include "Application.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <numeric>

#ifdef _WIN32
#   define DIRECTINPUT_VERSION 0x0800
#   include <windows.h>
#   include <dinput.h>
#   include <wrl/client.h>
#endif

using namespace RoR;

int JoystickLayout::CountSdlAxes() const
{
    return static_cast<int>(std::count_if(axes.begin(), axes.end(), [](int axis) { return axis != NO_AXIS; }) + sliders.size());
}

JoystickLayout RoR::MakeJoystickLayout(std::vector<AxisKind> const& kinds)
{
    // The order in SDL
    std::vector<int> sorted;
    for (size_t i = 0; i < kinds.size(); i++)
    {
        if (kinds[i] != AxisKind::UNKNOWN) { sorted.push_back(static_cast<int>(i)); }
    }
    std::stable_sort(sorted.begin(), sorted.end(), [&kinds](int a, int b) { return kinds[a] < kinds[b]; });

    JoystickLayout result;
    for (size_t i = 0; i < kinds.size(); i++)
    {
        const auto found = std::find(sorted.begin(), sorted.end(), static_cast<int>(i));
        const int sdl_axis = (found != sorted.end()) ? static_cast<int>(found - sorted.begin()) : JoystickLayout::NO_AXIS;
        if (kinds[i] == AxisKind::SLIDER) { result.sliders.push_back(sdl_axis); }
        else                              { result.axes.push_back(sdl_axis); }
    }
    return result;
}

#ifdef _WIN32

namespace {

using Microsoft::WRL::ComPtr;

struct DeviceSearch
{
    IDirectInput8W*       direct_input;
    DWORD                 vendor_and_product;
    bool                  is_found = false;
    std::wstring          name;
    std::vector<AxisKind> kinds;
};

BOOL CALLBACK OnAxis(LPCDIDEVICEOBJECTINSTANCEW object, LPVOID context)
{
    AxisKind kind = AxisKind::UNKNOWN;
    if      (IsEqualGUID(object->guidType, GUID_XAxis))  { kind = AxisKind::X; }
    else if (IsEqualGUID(object->guidType, GUID_YAxis))  { kind = AxisKind::Y; }
    else if (IsEqualGUID(object->guidType, GUID_ZAxis))  { kind = AxisKind::Z; }
    else if (IsEqualGUID(object->guidType, GUID_RxAxis)) { kind = AxisKind::RX; }
    else if (IsEqualGUID(object->guidType, GUID_RyAxis)) { kind = AxisKind::RY; }
    else if (IsEqualGUID(object->guidType, GUID_RzAxis)) { kind = AxisKind::RZ; }
    else if (IsEqualGUID(object->guidType, GUID_Slider)) { kind = AxisKind::SLIDER; }
    static_cast<DeviceSearch*>(context)->kinds.push_back(kind);
    return DIENUM_CONTINUE;
}

BOOL CALLBACK OnDevice(LPCDIDEVICEINSTANCEW instance, LPVOID context)
{
    DeviceSearch* search = static_cast<DeviceSearch*>(context);
    if (instance->guidProduct.Data1 != search->vendor_and_product)
        return DIENUM_CONTINUE;

    ComPtr<IDirectInputDevice8W> device;
    if (FAILED(search->direct_input->CreateDevice(instance->guidInstance, &device, nullptr))
        || FAILED(device->EnumObjects(&OnAxis, search, DIDFT_AXIS)))
    {
        return DIENUM_CONTINUE;
    }
    search->name = instance->tszProductName;
    search->is_found = true;
    return DIENUM_STOP;
}

std::string ToUtf8(std::wstring const& text)
{
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), &result[0], size, nullptr, nullptr);
    return result;
}

/// Asks DirectInput, where the numbers and names in the binding files come from
bool FindInDirectInput(SDL_Joystick* joystick, JoystickLayout& layout)
{
    ComPtr<IDirectInput8W> direct_input;
    if (FAILED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, &direct_input, nullptr)))
        return false;

    DeviceSearch search;
    search.direct_input = direct_input.Get();
    search.vendor_and_product = MAKELONG(SDL_GetJoystickVendor(joystick), SDL_GetJoystickProduct(joystick));
    direct_input->EnumDevices(DI8DEVCLASS_GAMECTRL, &OnDevice, &search, DIEDFL_ATTACHEDONLY);
    if (!search.is_found)
        return false;

    layout = MakeJoystickLayout(search.kinds);
    layout.name = ToUtf8(search.name);
    return true;
}

} // anonymous namespace

#endif // _WIN32

JoystickLayout RoR::FindJoystickLayout(SDL_Joystick* joystick)
{
    const int num_axes = std::max(0, SDL_GetNumJoystickAxes(joystick));
    JoystickLayout layout;
#ifdef _WIN32
    if (FindInDirectInput(joystick, layout))
    {
        if (layout.CountSdlAxes() == num_axes)
            return layout;

        LOG(fmt::format("[RoR|Input] '{}' has {} axes in SDL, but {} in DirectInput: the numbers in its binding file may not fit",
            layout.name, num_axes, layout.CountSdlAxes()));
    }
#endif
    // Elsewhere the numbers are the same
    layout.axes.resize(num_axes);
    std::iota(layout.axes.begin(), layout.axes.end(), 0);
    layout.sliders.clear();
    if (layout.name.empty())
    {
        const char* name = SDL_GetJoystickName(joystick);
        layout.name = (name != nullptr) ? name : "Joystick";
    }
    return layout;
}
