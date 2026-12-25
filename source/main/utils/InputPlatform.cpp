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

#include "InputPlatform.h"

#include "Application.h"
#include "AppWindow.h"
#include "JoystickLayout.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#   include <windows.h>
#   include <SDL3/SDL_system.h>
#endif

using namespace RoR;

namespace {

struct KeyMapping
{
    SDL_Scancode scancode;
    KeyCode      key;
};

/// Both are positions on the keyboard, so this doesn't depend on the layout. The key next to Enter has two numbers.
const KeyMapping KEY_MAPPINGS[] =
{
    { SDL_SCANCODE_ESCAPE, KC_ESCAPE }, { SDL_SCANCODE_1, KC_1 }, { SDL_SCANCODE_2, KC_2 }, { SDL_SCANCODE_3, KC_3 },
    { SDL_SCANCODE_4, KC_4 }, { SDL_SCANCODE_5, KC_5 }, { SDL_SCANCODE_6, KC_6 }, { SDL_SCANCODE_7, KC_7 }, { SDL_SCANCODE_8, KC_8 },
    { SDL_SCANCODE_9, KC_9 }, { SDL_SCANCODE_0, KC_0 }, { SDL_SCANCODE_MINUS, KC_MINUS }, { SDL_SCANCODE_EQUALS, KC_EQUALS },
    { SDL_SCANCODE_BACKSPACE, KC_BACK }, { SDL_SCANCODE_TAB, KC_TAB }, { SDL_SCANCODE_Q, KC_Q }, { SDL_SCANCODE_W, KC_W },
    { SDL_SCANCODE_E, KC_E }, { SDL_SCANCODE_R, KC_R }, { SDL_SCANCODE_T, KC_T }, { SDL_SCANCODE_Y, KC_Y }, { SDL_SCANCODE_U, KC_U },
    { SDL_SCANCODE_I, KC_I }, { SDL_SCANCODE_O, KC_O }, { SDL_SCANCODE_P, KC_P }, { SDL_SCANCODE_LEFTBRACKET, KC_LBRACKET },
    { SDL_SCANCODE_RIGHTBRACKET, KC_RBRACKET }, { SDL_SCANCODE_RETURN, KC_RETURN }, { SDL_SCANCODE_LCTRL, KC_LCONTROL },
    { SDL_SCANCODE_A, KC_A }, { SDL_SCANCODE_S, KC_S }, { SDL_SCANCODE_D, KC_D }, { SDL_SCANCODE_F, KC_F }, { SDL_SCANCODE_G, KC_G },
    { SDL_SCANCODE_H, KC_H }, { SDL_SCANCODE_J, KC_J }, { SDL_SCANCODE_K, KC_K }, { SDL_SCANCODE_L, KC_L },
    { SDL_SCANCODE_SEMICOLON, KC_SEMICOLON }, { SDL_SCANCODE_APOSTROPHE, KC_APOSTROPHE }, { SDL_SCANCODE_GRAVE, KC_GRAVE },
    { SDL_SCANCODE_LSHIFT, KC_LSHIFT }, { SDL_SCANCODE_BACKSLASH, KC_BACKSLASH }, { SDL_SCANCODE_NONUSHASH, KC_BACKSLASH },
    { SDL_SCANCODE_Z, KC_Z }, { SDL_SCANCODE_X, KC_X }, { SDL_SCANCODE_C, KC_C }, { SDL_SCANCODE_V, KC_V }, { SDL_SCANCODE_B, KC_B },
    { SDL_SCANCODE_N, KC_N }, { SDL_SCANCODE_M, KC_M }, { SDL_SCANCODE_COMMA, KC_COMMA }, { SDL_SCANCODE_PERIOD, KC_PERIOD },
    { SDL_SCANCODE_SLASH, KC_SLASH }, { SDL_SCANCODE_RSHIFT, KC_RSHIFT }, { SDL_SCANCODE_KP_MULTIPLY, KC_MULTIPLY },
    { SDL_SCANCODE_LALT, KC_LMENU }, { SDL_SCANCODE_SPACE, KC_SPACE }, { SDL_SCANCODE_CAPSLOCK, KC_CAPITAL }, { SDL_SCANCODE_F1, KC_F1 },
    { SDL_SCANCODE_F2, KC_F2 }, { SDL_SCANCODE_F3, KC_F3 }, { SDL_SCANCODE_F4, KC_F4 }, { SDL_SCANCODE_F5, KC_F5 },
    { SDL_SCANCODE_F6, KC_F6 }, { SDL_SCANCODE_F7, KC_F7 }, { SDL_SCANCODE_F8, KC_F8 }, { SDL_SCANCODE_F9, KC_F9 },
    { SDL_SCANCODE_F10, KC_F10 }, { SDL_SCANCODE_NUMLOCKCLEAR, KC_NUMLOCK }, { SDL_SCANCODE_SCROLLLOCK, KC_SCROLL },
    { SDL_SCANCODE_KP_7, KC_NUMPAD7 }, { SDL_SCANCODE_KP_8, KC_NUMPAD8 }, { SDL_SCANCODE_KP_9, KC_NUMPAD9 },
    { SDL_SCANCODE_KP_MINUS, KC_SUBTRACT }, { SDL_SCANCODE_KP_4, KC_NUMPAD4 }, { SDL_SCANCODE_KP_5, KC_NUMPAD5 },
    { SDL_SCANCODE_KP_6, KC_NUMPAD6 }, { SDL_SCANCODE_KP_PLUS, KC_ADD }, { SDL_SCANCODE_KP_1, KC_NUMPAD1 },
    { SDL_SCANCODE_KP_2, KC_NUMPAD2 }, { SDL_SCANCODE_KP_3, KC_NUMPAD3 }, { SDL_SCANCODE_KP_0, KC_NUMPAD0 },
    { SDL_SCANCODE_KP_PERIOD, KC_DECIMAL }, { SDL_SCANCODE_NONUSBACKSLASH, KC_OEM_102 }, { SDL_SCANCODE_F11, KC_F11 },
    { SDL_SCANCODE_F12, KC_F12 }, { SDL_SCANCODE_F13, KC_F13 }, { SDL_SCANCODE_F14, KC_F14 }, { SDL_SCANCODE_F15, KC_F15 },
    { SDL_SCANCODE_INTERNATIONAL2, KC_KANA }, { SDL_SCANCODE_INTERNATIONAL1, KC_ABNT_C1 }, { SDL_SCANCODE_INTERNATIONAL4, KC_CONVERT },
    { SDL_SCANCODE_INTERNATIONAL5, KC_NOCONVERT }, { SDL_SCANCODE_INTERNATIONAL3, KC_YEN }, { SDL_SCANCODE_KP_EQUALS, KC_NUMPADEQUALS },
    { SDL_SCANCODE_KP_COMMA, KC_NUMPADCOMMA }, { SDL_SCANCODE_MEDIA_PREVIOUS_TRACK, KC_PREVTRACK },
    { SDL_SCANCODE_MEDIA_NEXT_TRACK, KC_NEXTTRACK }, { SDL_SCANCODE_KP_ENTER, KC_NUMPADENTER }, { SDL_SCANCODE_RCTRL, KC_RCONTROL },
    { SDL_SCANCODE_MUTE, KC_MUTE }, { SDL_SCANCODE_MEDIA_PLAY_PAUSE, KC_PLAYPAUSE }, { SDL_SCANCODE_MEDIA_STOP, KC_MEDIASTOP },
    { SDL_SCANCODE_VOLUMEDOWN, KC_VOLUMEDOWN }, { SDL_SCANCODE_VOLUMEUP, KC_VOLUMEUP }, { SDL_SCANCODE_AC_HOME, KC_WEBHOME },
    { SDL_SCANCODE_KP_DIVIDE, KC_DIVIDE }, { SDL_SCANCODE_PRINTSCREEN, KC_SYSRQ }, { SDL_SCANCODE_RALT, KC_RMENU },
    { SDL_SCANCODE_PAUSE, KC_PAUSE }, { SDL_SCANCODE_HOME, KC_HOME }, { SDL_SCANCODE_UP, KC_UP }, { SDL_SCANCODE_PAGEUP, KC_PGUP },
    { SDL_SCANCODE_LEFT, KC_LEFT }, { SDL_SCANCODE_RIGHT, KC_RIGHT }, { SDL_SCANCODE_END, KC_END }, { SDL_SCANCODE_DOWN, KC_DOWN },
    { SDL_SCANCODE_PAGEDOWN, KC_PGDOWN }, { SDL_SCANCODE_INSERT, KC_INSERT }, { SDL_SCANCODE_DELETE, KC_DELETE },
    { SDL_SCANCODE_LGUI, KC_LWIN }, { SDL_SCANCODE_RGUI, KC_RWIN }, { SDL_SCANCODE_APPLICATION, KC_APPS }, { SDL_SCANCODE_POWER, KC_POWER },
    { SDL_SCANCODE_SLEEP, KC_SLEEP }, { SDL_SCANCODE_WAKE, KC_WAKE }, { SDL_SCANCODE_AC_SEARCH, KC_WEBSEARCH },
    { SDL_SCANCODE_AC_BOOKMARKS, KC_WEBFAVORITES }, { SDL_SCANCODE_AC_REFRESH, KC_WEBREFRESH }, { SDL_SCANCODE_AC_STOP, KC_WEBSTOP },
    { SDL_SCANCODE_AC_FORWARD, KC_WEBFORWARD }, { SDL_SCANCODE_AC_BACK, KC_WEBBACK }, { SDL_SCANCODE_MEDIA_SELECT, KC_MEDIASELECT },
};

KeyCode ToKeyCode(SDL_Scancode scancode)
{
    for (KeyMapping const& mapping : KEY_MAPPINGS)
    {
        if (mapping.scancode == scancode) { return mapping.key; }
    }
    return KC_UNASSIGNED;
}

bool ToMouseButton(Uint8 sdl_button, MouseButton& button)
{
    switch (sdl_button)
    {
    case SDL_BUTTON_LEFT:   button = MB_Left;    return true;
    case SDL_BUTTON_RIGHT:  button = MB_Right;   return true;
    case SDL_BUTTON_MIDDLE: button = MB_Middle;  return true;
    case SDL_BUTTON_X1:     button = MB_Button3; return true;
    case SDL_BUTTON_X2:     button = MB_Button4; return true;
    default:                return false;
    }
}

const float WHEEL_STEP = 120.f; //!< What Windows counts for one notch


// The order of the buttons and axes, see `InputPlatform`

const SDL_GamepadButton GAMEPAD_BUTTONS[] =
{
    SDL_GAMEPAD_BUTTON_SOUTH,
    SDL_GAMEPAD_BUTTON_EAST,
    SDL_GAMEPAD_BUTTON_WEST,
    SDL_GAMEPAD_BUTTON_NORTH,
    SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
    SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
    SDL_GAMEPAD_BUTTON_BACK,
    SDL_GAMEPAD_BUTTON_START,
    SDL_GAMEPAD_BUTTON_LEFT_STICK,
    SDL_GAMEPAD_BUTTON_RIGHT_STICK,
    SDL_GAMEPAD_BUTTON_GUIDE,
    SDL_GAMEPAD_BUTTON_MISC1,
    SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,
    SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,
    SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2,
    SDL_GAMEPAD_BUTTON_LEFT_PADDLE2,
    SDL_GAMEPAD_BUTTON_TOUCHPAD,
};

const SDL_GamepadAxis GAMEPAD_STICKS[] =
{
    SDL_GAMEPAD_AXIS_LEFTY,
    SDL_GAMEPAD_AXIS_LEFTX,
    SDL_GAMEPAD_AXIS_RIGHTY,
    SDL_GAMEPAD_AXIS_RIGHTX,
};

/// Steering wheels and flight sticks don't fit in the layout of a gamepad, but SDL has one for some of them
bool IsPlainGamepad(SDL_JoystickID id)
{
    if (!SDL_IsGamepad(id))
        return false;

    const char* path = SDL_GetJoystickPathForID(id);
    if (path != nullptr && std::strncmp(path, "XInput", 6) == 0)
        return true; // To Windows, everything is a gamepad there

    const SDL_JoystickType type = SDL_GetJoystickTypeForID(id);
    return type != SDL_JOYSTICK_TYPE_WHEEL && type != SDL_JOYSTICK_TYPE_FLIGHT_STICK && type != SDL_JOYSTICK_TYPE_THROTTLE;
}

JoystickAxis MakeAxis(int value, JoystickState const& previous, size_t number)
{
    JoystickAxis axis;
    axis.abs = std::clamp(value, -JoystickState::MAX_AXIS, JoystickState::MAX_AXIS);
    axis.rel = (number < previous.axes.size()) ? axis.abs - previous.axes[number].abs : 0;
    return axis;
}

/// @param previous For the movement since then
JoystickState ReadGamepad(SDL_Gamepad* gamepad, JoystickState const& previous)
{
    JoystickState result;
    for (SDL_GamepadButton button : GAMEPAD_BUTTONS)
    {
        result.buttons.push_back(SDL_GetGamepadButton(gamepad, button));
    }

    std::vector<int> axes;
    for (SDL_GamepadAxis axis : GAMEPAD_STICKS)
    {
        axes.push_back(SDL_GetGamepadAxis(gamepad, axis));
    }
    const int left_trigger = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    const int right_trigger = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    axes.push_back(left_trigger - right_trigger);
    axes.push_back(left_trigger);
    axes.push_back(right_trigger);
    for (size_t i = 0; i < axes.size(); i++)
    {
        result.axes.push_back(MakeAxis(axes[i], previous, i));
    }

    int pov = POV_CENTERED;
    if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_UP))    { pov |= POV_NORTH; }
    if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN))  { pov |= POV_SOUTH; }
    if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) { pov |= POV_EAST; }
    if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT))  { pov |= POV_WEST; }
    result.povs.push_back(pov);
    return result;
}

/// @param previous For the movement since then
JoystickState ReadJoystick(SDL_Joystick* joystick, JoystickLayout const& layout, JoystickState const& previous)
{
    JoystickState result;
    for (int i = 0; i < SDL_GetNumJoystickButtons(joystick); i++)
    {
        result.buttons.push_back(SDL_GetJoystickButton(joystick, i));
    }

    for (size_t i = 0; i < layout.axes.size(); i++)
    {
        const bool is_there = layout.axes[i] != JoystickLayout::NO_AXIS;
        result.axes.push_back(MakeAxis(is_there ? SDL_GetJoystickAxis(joystick, layout.axes[i]) : 0, previous, i));
    }

    result.sliders.resize(layout.sliders.size());
    for (size_t i = 0; i < layout.sliders.size(); i++)
    {
        JoystickSlider& slider = result.sliders[i / 2];
        ((i % 2 == 0) ? slider.x : slider.y) = SDL_GetJoystickAxis(joystick, layout.sliders[i]);
    }

    for (int i = 0; i < SDL_GetNumJoystickHats(joystick); i++)
    {
        const Uint8 hat = SDL_GetJoystickHat(joystick, i);
        int pov = POV_CENTERED;
        if (hat & SDL_HAT_UP)    { pov |= POV_NORTH; }
        if (hat & SDL_HAT_DOWN)  { pov |= POV_SOUTH; }
        if (hat & SDL_HAT_RIGHT) { pov |= POV_EAST; }
        if (hat & SDL_HAT_LEFT)  { pov |= POV_WEST; }
        result.povs.push_back(pov);
    }
    return result;
}

/// Everything in the middle and nothing pressed
JoystickState Release(JoystickState state)
{
    std::fill(state.buttons.begin(), state.buttons.end(), false);
    std::fill(state.axes.begin(), state.axes.end(), JoystickAxis());
    std::fill(state.sliders.begin(), state.sliders.end(), JoystickSlider());
    std::fill(state.povs.begin(), state.povs.end(), static_cast<int>(POV_CENTERED));
    return state;
}

class ForceFeedbackSdl : public ForceFeedbackDevice
{
public:
    ForceFeedbackSdl() = default;
    ~ForceFeedbackSdl() { this->Close(); }
    ForceFeedbackSdl(ForceFeedbackSdl const&) = delete;
    ForceFeedbackSdl& operator=(ForceFeedbackSdl const&) = delete;

    bool Open(SDL_Joystick* joystick)
    {
        this->Close();
        m_haptic = SDL_IsJoystickHaptic(joystick) ? SDL_OpenHapticFromJoystick(joystick) : nullptr;
        if (m_haptic != nullptr && !(SDL_GetHapticFeatures(m_haptic) & SDL_HAPTIC_CONSTANT))
        {
            this->Close(); // It can only rumble
        }
        return this->IsOpen();
    }

    void Close()
    {
        if (m_haptic != nullptr) { SDL_CloseHaptic(m_haptic); } // Stops the effect, too
        m_haptic = nullptr;
        m_effect_id = NO_EFFECT;
        m_force = 0;
    }

    bool IsOpen() const { return m_haptic != nullptr; }

    int GetNumAxes() override { return SDL_GetNumHapticAxes(m_haptic); }

    void DisableAutoCenter() override
    {
        if (SDL_GetHapticFeatures(m_haptic) & SDL_HAPTIC_AUTOCENTER) { SDL_SetHapticAutocenter(m_haptic, 0); }
    }

    void SetGain(float gain) override
    {
        if (SDL_GetHapticFeatures(m_haptic) & SDL_HAPTIC_GAIN)
        {
            SDL_SetHapticGain(m_haptic, static_cast<int>(std::clamp(gain, 0.f, 1.f) * 100.f));
        }
    }

    void SetForce(int force) override
    {
        if (!this->IsOpen() || (m_effect_id != NO_EFFECT && force == m_force))
            return;

        m_force = force;
        SDL_HapticEffect effect = {};
        effect.type = SDL_HAPTIC_CONSTANT;
        effect.constant.direction.type = SDL_HAPTIC_STEERING_AXIS;
        effect.constant.length = SDL_HAPTIC_INFINITY;
        effect.constant.level = static_cast<Sint16>(force * SDL_MAX_SINT16 / MAX_FORCE);
        if (m_effect_id == NO_EFFECT)
        {
            m_effect_id = SDL_CreateHapticEffect(m_haptic, &effect);
            if (m_effect_id == NO_EFFECT || !SDL_RunHapticEffect(m_haptic, m_effect_id, SDL_HAPTIC_INFINITY))
            {
                LOG(fmt::format("[RoR|Input] Force feedback failed: {}", SDL_GetError()));
                this->Close();
            }
        }
        else
        {
            SDL_UpdateHapticEffect(m_haptic, m_effect_id, &effect);
        }
    }

private:
    static constexpr SDL_HapticEffectID NO_EFFECT = -1;

    SDL_Haptic*        m_haptic = nullptr;
    SDL_HapticEffectID m_effect_id = NO_EFFECT;
    int                m_force = 0;
};

} // anonymous namespace

struct Joystick
{
    std::string    name;
    JoystickState  state;
    bool           is_gamepad = false;
    bool           is_connected = false;
    SDL_GUID       guid = {};
    // Only while it's connected
    SDL_JoystickID id = 0;
    SDL_Joystick*  device = nullptr;
    SDL_Gamepad*   gamepad = nullptr; //!< The same as `device`
    JoystickLayout layout;            //!< Unless it's a gamepad
};

struct InputPlatform::Impl
{
    explicit Impl(AppWindow& w): window(w) {}

    AppWindow&                  window;
    InputListener*              listener = nullptr;
    std::vector<Joystick>       joysticks;
    ForceFeedbackSdl            force_feedback;
    SDL_JoystickID              force_feedback_id = 0; //!< Which joystick has it?

    bool                        is_mouse_locked = false;
    MouseState                  mouse;
    float                       moved_x = 0.f; //!< Not told the listener yet
    float                       moved_y = 0.f; //!< Not told the listener yet
    float                       wheel = 0.f;   //!< Not told the listener yet
    bool                        is_mouse_moved = false;
    bool                        is_mouse_raw = false; //!< Do we get the movement from `OnWindowsMessage()`?

#ifdef _WIN32
    /// The camera has to turn on when the cursor is stopped by the edge of the screen, so we need the movement of the mouse itself.
    /// SDL has it only when the mouse is locked.
    void EnableRawMouse(bool is_enabled)
    {
        RAWINPUTDEVICE device = {};
        device.usUsagePage = 0x01; // Generic desktop
        device.usUsage = 0x02; // Mouse
        device.dwFlags = is_enabled ? 0 : RIDEV_REMOVE;
        device.hwndTarget = is_enabled ? reinterpret_cast<HWND>(window.GetNativeHandle()) : nullptr;
        if (!RegisterRawInputDevices(&device, 1, sizeof(device)))
        {
            LOG(fmt::format("[RoR|Input] RegisterRawInputDevices() failed (error {})", GetLastError()));
        }
        SDL_SetWindowsMessageHook(is_enabled ? &Impl::OnWindowsMessage : nullptr, this);
    }

    static bool SDLCALL OnWindowsMessage(void* userdata, MSG* message)
    {
        if (message->message == WM_INPUT)
        {
            Impl* self = static_cast<Impl*>(userdata);
            RAWINPUT input;
            UINT size = sizeof(input);
            const UINT result = GetRawInputData(reinterpret_cast<HRAWINPUT>(message->lParam), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER));
            if (result != static_cast<UINT>(-1) && input.header.dwType == RIM_TYPEMOUSE
                && (input.data.mouse.lLastX != 0 || input.data.mouse.lLastY != 0))
            {
                self->is_mouse_raw = !(input.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE); // Remote desktops only send positions
                if (self->is_mouse_raw)
                {
                    self->moved_x += input.data.mouse.lLastX;
                    self->moved_y += input.data.mouse.lLastY;
                    self->is_mouse_moved = true;
                }
            }
        }
        return true; // Let SDL see it, too
    }
#endif

    void HandleEvent(SDL_Event const& event)
    {
        switch (event.type)
        {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
        {
            const KeyCode key = ToKeyCode(event.key.scancode);
            if (listener == nullptr || key == KC_UNASSIGNED || event.key.repeat)
                return;
            if (event.key.down) { listener->OnKeyPressed(key); }
            else                { listener->OnKeyReleased(key); }
            return;
        }

        case SDL_EVENT_TEXT_INPUT:
            if (listener != nullptr) { listener->OnTextInput(event.text.text); }
            return;

        case SDL_EVENT_MOUSE_MOTION:
            this->HandleMouseMotion(event.motion);
            return;

        case SDL_EVENT_MOUSE_WHEEL:
            wheel += event.wheel.y * ((event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -WHEEL_STEP : WHEEL_STEP);
            is_mouse_moved = true;
            return;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        {
            MouseButton button;
            if (listener == nullptr || !ToMouseButton(event.button.button, button))
                return;
            this->FlushMouse(); // It has to be where it was when the button was pressed
            if (event.button.down) { listener->OnMousePressed(button); }
            else                   { listener->OnMouseReleased(button); }
            return;
        }

        case SDL_EVENT_JOYSTICK_ADDED:
        {
            const int joystick = this->Connect(event.jdevice.which);
            if (joystick != -1 && listener != nullptr) { listener->OnJoystickConnected(joystick); }
            return;
        }

        case SDL_EVENT_JOYSTICK_REMOVED:
            this->Disconnect(event.jdevice.which);
            return;

        default:
            window.HandleEvent(event);
            return;
        }
    }

    void HandleMouseMotion(SDL_MouseMotionEvent const& motion)
    {
        is_mouse_moved = true;
        if (!is_mouse_raw)
        {
            moved_x += motion.xrel;
            moved_y += motion.yrel;
        }
        if (!is_mouse_locked) // Otherwise there is no cursor and we move our own
        {
            const float density = SDL_GetWindowPixelDensity(window.GetSdlWindow());
            mouse.X.abs = static_cast<int>(motion.x * density);
            mouse.Y.abs = static_cast<int>(motion.y * density);
        }
    }

    /// Tells the listener once what may have been many small movements
    void FlushMouse()
    {
        if (!is_mouse_moved)
            return;

        is_mouse_moved = false;
        mouse.width = window.GetWidth();
        mouse.height = window.GetHeight();
        mouse.X.rel = TakeWholePart(moved_x);
        mouse.Y.rel = TakeWholePart(moved_y);
        mouse.Z.rel = TakeWholePart(wheel);
        mouse.Z.abs += mouse.Z.rel;
        if (is_mouse_locked)
        {
            mouse.X.abs += mouse.X.rel;
            mouse.Y.abs += mouse.Y.rel;
        }
        mouse.X.abs = std::clamp(mouse.X.abs, 0, mouse.width);
        mouse.Y.abs = std::clamp(mouse.Y.abs, 0, mouse.height);
        if (listener != nullptr) { listener->OnMouseMoved(mouse); }
    }

    static int TakeWholePart(float& value)
    {
        const float whole = std::trunc(value);
        value -= whole;
        return static_cast<int>(whole);
    }

    /// @return Number of the joystick, -1 if there is no new one
    int Connect(SDL_JoystickID id)
    {
        if (std::any_of(joysticks.begin(), joysticks.end(), [id](Joystick const& j) { return j.is_connected && j.id == id; }))
            return -1;

        const bool is_gamepad = IsPlainGamepad(id);
        SDL_Gamepad* gamepad = is_gamepad ? SDL_OpenGamepad(id) : nullptr;
        SDL_Joystick* device = is_gamepad ? SDL_GetGamepadJoystick(gamepad) : SDL_OpenJoystick(id);
        if (device == nullptr)
        {
            LOG(fmt::format("[RoR|Input] A controller can't be opened: {}", SDL_GetError()));
            return -1;
        }

        // Is it back again?
        const SDL_GUID guid = SDL_GetJoystickGUIDForID(id);
        auto joystick = std::find_if(joysticks.begin(), joysticks.end(), [&guid](Joystick const& j)
            {
                return !j.is_connected && std::memcmp(&j.guid, &guid, sizeof(guid)) == 0;
            });
        if (joystick == joysticks.end())
        {
            joystick = joysticks.insert(joysticks.end(), Joystick());
        }
        joystick->is_gamepad = is_gamepad;
        joystick->is_connected = true;
        joystick->guid = guid;
        joystick->id = id;
        joystick->device = device;
        joystick->gamepad = gamepad;
        if (is_gamepad)
        {
            const char* name = SDL_GetGamepadName(gamepad);
            joystick->name = (name != nullptr) ? name : "Gamepad";
        }
        else
        {
            joystick->layout = FindJoystickLayout(device);
            joystick->name = joystick->layout.name;
        }
        joystick->state = JoystickState();
        this->Read(*joystick);

        const int number = static_cast<int>(joystick - joysticks.begin());
        LOG(fmt::format("[RoR|Input] {} {}: '{}' connected ({:04x}:{:04x}), {} buttons, {} axes, {} sliders, {} POVs",
            is_gamepad ? "Gamepad" : "Joystick", number, joystick->name, SDL_GetJoystickVendor(device), SDL_GetJoystickProduct(device),
            joystick->state.buttons.size(), joystick->state.axes.size(), joystick->state.sliders.size(), joystick->state.povs.size()));

        if (!force_feedback.IsOpen() && force_feedback.Open(device)) // We take the first one
        {
            force_feedback_id = id;
            LOG(fmt::format("[RoR|Input] Force feedback on '{}'", joystick->name));
        }
        return number;
    }

    void Disconnect(SDL_JoystickID id)
    {
        for (size_t i = 0; i < joysticks.size(); i++)
        {
            Joystick& joystick = joysticks[i];
            if (!joystick.is_connected || joystick.id != id)
                continue;

            LOG(fmt::format("[RoR|Input] '{}' disconnected", joystick.name));
            this->Close(joystick);
            joystick.state = Release(joystick.state);
            if (listener != nullptr)
            {
                listener->OnJoystickChanged(static_cast<int>(i), joystick.state);
                listener->OnJoystickDisconnected(static_cast<int>(i));
            }
            return;
        }
    }

    void Close(Joystick& joystick)
    {
        if (force_feedback.IsOpen() && force_feedback_id == joystick.id) { force_feedback.Close(); }

        if (joystick.gamepad != nullptr)     { SDL_CloseGamepad(joystick.gamepad); }
        else if (joystick.device != nullptr) { SDL_CloseJoystick(joystick.device); }
        joystick.gamepad = nullptr;
        joystick.device = nullptr;
        joystick.is_connected = false;
    }

    void Read(Joystick& joystick)
    {
        joystick.state = joystick.is_gamepad
            ? ReadGamepad(joystick.gamepad, joystick.state)
            : ReadJoystick(joystick.device, joystick.layout, joystick.state);
    }

    void CaptureJoysticks()
    {
        for (size_t i = 0; i < joysticks.size(); i++)
        {
            if (!joysticks[i].is_connected)
                continue;

            this->Read(joysticks[i]);
            if (listener != nullptr) { listener->OnJoystickChanged(static_cast<int>(i), joysticks[i].state); }
        }
    }

    void CreateJoysticks()
    {
        // SDL would switch steering wheels to another mode, where their axes have other numbers than in the binding files
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_LG4FF, "0");
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) // Includes joysticks
        {
            LOG(fmt::format("[RoR|Input] No controllers: {}", SDL_GetError()));
        }
        if (!SDL_InitSubSystem(SDL_INIT_HAPTIC))
        {
            LOG(fmt::format("[RoR|Input] No force feedback: {}", SDL_GetError()));
        }

        int num_joysticks = 0;
        SDL_JoystickID* ids = SDL_GetJoysticks(&num_joysticks);
        for (int i = 0; i < num_joysticks; i++)
        {
            this->Connect(ids[i]);
        }
        SDL_free(ids);
    }
};

InputPlatform::InputPlatform(AppWindow& window, bool is_mouse_locked):
    m_impl(std::make_unique<Impl>(window))
{
    // The game draws its own cursor
    SDL_HideCursor();
    m_impl->is_mouse_locked = is_mouse_locked;
    m_impl->mouse.width = window.GetWidth();
    m_impl->mouse.height = window.GetHeight();
    m_impl->mouse.X.abs = m_impl->mouse.width / 2;
    m_impl->mouse.Y.abs = m_impl->mouse.height / 2;
    if (!SDL_SetWindowRelativeMouseMode(window.GetSdlWindow(), is_mouse_locked))
    {
        LOG(fmt::format("[RoR|Input] SDL_SetWindowRelativeMouseMode() failed: {}", SDL_GetError()));
    }
#ifdef _WIN32
    if (!is_mouse_locked) { m_impl->EnableRawMouse(true); }
#endif
    SDL_StartTextInput(window.GetSdlWindow());

    m_impl->CreateJoysticks();
}

InputPlatform::~InputPlatform()
{
    for (Joystick& joystick : m_impl->joysticks)
    {
        m_impl->Close(joystick);
    }
    SDL_QuitSubSystem(SDL_INIT_HAPTIC);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);

    SDL_StopTextInput(m_impl->window.GetSdlWindow());
#ifdef _WIN32
    if (!m_impl->is_mouse_locked) { m_impl->EnableRawMouse(false); }
#endif
    SDL_SetWindowRelativeMouseMode(m_impl->window.GetSdlWindow(), false);
    SDL_ShowCursor();
}

void InputPlatform::SetListener(InputListener* listener)
{
    m_impl->listener = listener;
}

void InputPlatform::Capture()
{
    SDL_Event event;
    while (SDL_PollEvent(&event))
    {
        m_impl->HandleEvent(event);
    }
    m_impl->FlushMouse();

    m_impl->CaptureJoysticks();
}

bool InputPlatform::IsKeyDown(KeyCode key) const
{
    bool const* states = SDL_GetKeyboardState(nullptr);
    for (KeyMapping const& mapping : KEY_MAPPINGS)
    {
        if (mapping.key == key && states[mapping.scancode]) { return true; }
    }
    return false;
}

std::string InputPlatform::GetKeyLabel(KeyCode key) const
{
    for (KeyMapping const& mapping : KEY_MAPPINGS)
    {
        if (mapping.key == key)
        {
            return SDL_GetKeyName(SDL_GetKeyFromScancode(mapping.scancode, SDL_KMOD_NONE, /*key_event:*/false));
        }
    }
    return "";
}

int InputPlatform::GetNumJoysticks() const
{
    return static_cast<int>(m_impl->joysticks.size());
}

std::string InputPlatform::GetJoystickName(int joystick) const
{
    return m_impl->joysticks.at(joystick).name;
}

JoystickState InputPlatform::GetJoystickState(int joystick) const
{
    return m_impl->joysticks.at(joystick).state;
}

bool InputPlatform::IsJoystickConnected(int joystick) const
{
    return m_impl->joysticks.at(joystick).is_connected;
}

bool InputPlatform::IsJoystickGamepad(int joystick) const
{
    return m_impl->joysticks.at(joystick).is_gamepad;
}

ForceFeedbackDevice* InputPlatform::GetForceFeedbackDevice() const
{
    return m_impl->force_feedback.IsOpen() ? &m_impl->force_feedback : nullptr;
}
