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

#include <OIS.h>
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

const float WHEEL_STEP = 120.f; //!< What Windows and OIS count for one notch

const int MAX_OIS_JOYSTICKS = 10;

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
    const SDL_JoystickType type = SDL_GetJoystickTypeForID(id);
    return SDL_IsGamepad(id)
        && type != SDL_JOYSTICK_TYPE_WHEEL && type != SDL_JOYSTICK_TYPE_FLIGHT_STICK && type != SDL_JOYSTICK_TYPE_THROTTLE;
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
        JoystickAxis axis;
        axis.abs = std::clamp(axes[i], -JoystickState::MAX_AXIS, JoystickState::MAX_AXIS);
        axis.rel = (i < previous.axes.size()) ? axis.abs - previous.axes[i].abs : 0;
        result.axes.push_back(axis);
    }

    int pov = POV_CENTERED;
    if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_UP))    { pov |= POV_NORTH; }
    if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN))  { pov |= POV_SOUTH; }
    if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) { pov |= POV_EAST; }
    if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT))  { pov |= POV_WEST; }
    result.povs.push_back(pov);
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

int Convert(OIS::Pov const& pov)
{
    int result = POV_CENTERED;
    if (pov.direction & OIS::Pov::North) { result |= POV_NORTH; }
    if (pov.direction & OIS::Pov::South) { result |= POV_SOUTH; }
    if (pov.direction & OIS::Pov::East)  { result |= POV_EAST; }
    if (pov.direction & OIS::Pov::West)  { result |= POV_WEST; }
    return result;
}

JoystickState Convert(OIS::JoyStick& joystick, OIS::JoyStickState const& state)
{
    static_assert(OIS::JoyStick::MAX_AXIS == JoystickState::MAX_AXIS, "Axes must have the same range");

    JoystickState result;
    result.buttons = state.mButtons;
    for (OIS::Axis const& axis : state.mAxes)
    {
        result.axes.push_back({ axis.abs, axis.rel });
    }
    const int num_sliders = std::min(joystick.getNumberOfComponents(OIS::OIS_Slider), 4);
    for (int i = 0; i < num_sliders; i++)
    {
        result.sliders.push_back({ state.mSliders[i].abX, state.mSliders[i].abY });
    }
    const int num_povs = std::min(joystick.getNumberOfComponents(OIS::OIS_POV), 4);
    for (int i = 0; i < num_povs; i++)
    {
        result.povs.push_back(Convert(state.mPOV[i]));
    }
    return result;
}

class ForceFeedbackOis : public ForceFeedbackDevice
{
public:
    explicit ForceFeedbackOis(OIS::ForceFeedback* device): m_device(device) {}

    int  GetNumAxes() override { return m_device->getFFAxesNumber(); }
    void DisableAutoCenter() override { m_device->setAutoCenterMode(false); }
    void SetGain(float gain) override { m_device->setMasterGain(gain); }

    void SetForce(int force) override
    {
        const bool is_new = (m_effect == nullptr);
        if (is_new)
        {
            // We create the effect at the last moment, because it does not work otherwise
            m_effect = std::make_unique<OIS::Effect>(OIS::Effect::ConstantForce, OIS::Effect::Constant);
            m_effect->direction = OIS::Effect::North;
            m_effect->trigger_button = 0;
            m_effect->trigger_interval = 0;
            m_effect->replay_length = OIS::Effect::OIS_INFINITE; // Linux/Win32: Same behaviour as 0.
            m_effect->replay_delay = 0;
            m_effect->setNumAxes(1);
        }
        OIS::ConstantEffect* constant = static_cast<OIS::ConstantEffect*>(m_effect->getForceEffect());
        if (is_new)
        {
            constant->level = 0;
            constant->envelope.attackLength = 0;
            constant->envelope.attackLevel = 0;
            constant->envelope.fadeLength = 0;
            constant->envelope.fadeLevel = 0;
            m_device->upload(m_effect.get());
        }
        constant->level = static_cast<signed short>(force);
        m_device->modify(m_effect.get());
    }

private:
    OIS::ForceFeedback*          m_device;
    std::unique_ptr<OIS::Effect> m_effect;
};

} // anonymous namespace

/// Either a gamepad from SDL or something else from OIS: steering wheels stay there until the numbers of their axes in SDL are known,
/// otherwise the bindings which players have would mix up the pedals.
struct Joystick
{
    std::string    name;
    JoystickState  state;
    bool           is_connected = true;
    OIS::JoyStick* ois = nullptr;
    SDL_Gamepad*   gamepad = nullptr; //!< Only while it's connected
    SDL_GUID       guid = {};         //!< Of the gamepad
};

struct InputPlatform::Impl: public OIS::JoyStickListener
{
    explicit Impl(AppWindow& w): window(w) {}

    AppWindow&                  window;
    InputListener*              listener = nullptr;
    OIS::InputManager*          manager = nullptr;
    std::vector<Joystick>       joysticks;
    std::unique_ptr<ForceFeedbackOis> force_feedback;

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

        case SDL_EVENT_GAMEPAD_ADDED:
        {
            const int joystick = this->ConnectGamepad(event.gdevice.which);
            if (joystick != -1 && listener != nullptr) { listener->OnJoystickConnected(joystick); }
            return;
        }

        case SDL_EVENT_GAMEPAD_REMOVED:
            this->DisconnectGamepad(event.gdevice.which);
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

    // OIS::JoyStickListener
    bool buttonPressed(OIS::JoyStickEvent const& arg, int) override { return this->JoystickChanged(arg); }
    bool buttonReleased(OIS::JoyStickEvent const& arg, int) override { return this->JoystickChanged(arg); }
    bool axisMoved(OIS::JoyStickEvent const& arg, int) override { return this->JoystickChanged(arg); }
    bool sliderMoved(OIS::JoyStickEvent const& arg, int) override { return this->JoystickChanged(arg); }
    bool povMoved(OIS::JoyStickEvent const& arg, int) override { return this->JoystickChanged(arg); }

    bool JoystickChanged(OIS::JoyStickEvent const& arg)
    {
        for (size_t i = 0; i < joysticks.size(); i++)
        {
            if (joysticks[i].ois == arg.device)
            {
                joysticks[i].state = Convert(*joysticks[i].ois, arg.state);
                if (listener != nullptr) { listener->OnJoystickChanged(static_cast<int>(i), joysticks[i].state); }
            }
        }
        return true;
    }

    /// @return Number of the joystick, -1 if there is no new one
    int ConnectGamepad(SDL_JoystickID id)
    {
        if (!IsPlainGamepad(id) || SDL_GetGamepadFromID(id) != nullptr)
            return -1;

        SDL_Gamepad* gamepad = SDL_OpenGamepad(id);
        if (gamepad == nullptr)
        {
            LOG(fmt::format("[RoR|Input] SDL_OpenGamepad() failed: {}", SDL_GetError()));
            return -1;
        }

        // Is it back again?
        const SDL_GUID guid = SDL_GetJoystickGUIDForID(id);
        auto found = std::find_if(joysticks.begin(), joysticks.end(), [&guid](Joystick const& joystick)
            {
                return !joystick.is_connected && std::memcmp(&joystick.guid, &guid, sizeof(guid)) == 0;
            });
        if (found == joysticks.end())
        {
            found = joysticks.insert(joysticks.end(), Joystick());
        }
        const char* name = SDL_GetGamepadName(gamepad);
        found->name = (name != nullptr) ? name : "Gamepad";
        found->guid = guid;
        found->gamepad = gamepad;
        found->is_connected = true;
        found->state = ReadGamepad(gamepad, JoystickState());

        const int number = static_cast<int>(found - joysticks.begin());
        LOG(fmt::format("[RoR|Input] Joystick {}: gamepad '{}' connected ({:04x}:{:04x})",
            number, found->name, SDL_GetGamepadVendor(gamepad), SDL_GetGamepadProduct(gamepad)));
        return number;
    }

    void DisconnectGamepad(SDL_JoystickID id)
    {
        SDL_Gamepad* gamepad = SDL_GetGamepadFromID(id);
        for (size_t i = 0; i < joysticks.size(); i++)
        {
            if (gamepad == nullptr || joysticks[i].gamepad != gamepad)
                continue;

            SDL_CloseGamepad(gamepad);
            joysticks[i].gamepad = nullptr;
            joysticks[i].is_connected = false;
            joysticks[i].state = Release(joysticks[i].state);
            LOG(fmt::format("[RoR|Input] Joystick {}: gamepad '{}' disconnected", i, joysticks[i].name));
            if (listener != nullptr)
            {
                listener->OnJoystickChanged(static_cast<int>(i), joysticks[i].state);
                listener->OnJoystickDisconnected(static_cast<int>(i));
            }
            return;
        }
    }

    void CaptureGamepads()
    {
        for (size_t i = 0; i < joysticks.size(); i++)
        {
            if (joysticks[i].gamepad == nullptr)
                continue;

            joysticks[i].state = ReadGamepad(joysticks[i].gamepad, joysticks[i].state);
            if (listener != nullptr) { listener->OnJoystickChanged(static_cast<int>(i), joysticks[i].state); }
        }
    }

    void InitGamepads()
    {
        // SDL would switch steering wheels to another mode, while we still read them with OIS
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_LG4FF, "0");
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
        {
            LOG(fmt::format("[RoR|Input] No gamepads, SDL_InitSubSystem() failed: {}", SDL_GetError()));
        }
    }

    void CreateGamepads()
    {
        int num_gamepads = 0;
        SDL_JoystickID* gamepads = SDL_GetGamepads(&num_gamepads);
        for (int i = 0; i < num_gamepads; i++)
        {
            this->ConnectGamepad(gamepads[i]);
        }
        SDL_free(gamepads);
    }

    /// Would OIS only show the gamepads once more?
    static bool HasOnlyGamepads()
    {
        int num_joysticks = 0;
        SDL_JoystickID* ids = SDL_GetJoysticks(&num_joysticks);
        const bool result = num_joysticks > 0 && std::all_of(ids, ids + num_joysticks, &IsPlainGamepad);
        SDL_free(ids);
        return result;
    }

    void CreateJoysticks()
    {
        if (HasOnlyGamepads())
            return;

        const int num_joysticks = std::min(manager->getNumberOfDevices(OIS::OISJoyStick), MAX_OIS_JOYSTICKS);
        for (int i = 0; i < num_joysticks; i++)
        {
            OIS::JoyStick* joystick = static_cast<OIS::JoyStick*>(manager->createInputObject(OIS::OISJoyStick, true));
            joysticks.push_back(Joystick());
            joysticks.back().name = joystick->vendor();
            joysticks.back().state = Convert(*joystick, joystick->getJoyStickState());
            joysticks.back().ois = joystick;
            joystick->setEventCallback(this);

            //here, we take the first device we can get, but we could take a device index
            if (!force_feedback)
            {
                OIS::Interface* device = joystick->queryInterface(OIS::Interface::ForceFeedback);
                if (device != nullptr)
                {
                    force_feedback = std::make_unique<ForceFeedbackOis>(static_cast<OIS::ForceFeedback*>(device));
                }
            }

            LOG(fmt::format("Creating Joystick {} ({})", i + 1, joystick->vendor()));
            LOG(fmt::format("* Axes: {}", joystick->getNumberOfComponents(OIS::OIS_Axis)));
            LOG(fmt::format("* Sliders: {}", joystick->getNumberOfComponents(OIS::OIS_Slider)));
            LOG(fmt::format("* POV/HATs: {}", joystick->getNumberOfComponents(OIS::OIS_POV)));
            LOG(fmt::format("* Buttons: {}", joystick->getNumberOfComponents(OIS::OIS_Button)));
            LOG(fmt::format("* Vector3: {}", joystick->getNumberOfComponents(OIS::OIS_Vector3)));
        }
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

    m_impl->InitGamepads();

    LOG("*** Initializing OIS ***");

    OIS::ParamList params;
    params.insert({ "WINDOW", std::to_string(window.GetNativeHandle()) });
    m_impl->manager = OIS::InputManager::createInputSystem(params);

    //Print debugging information
    const unsigned int version = m_impl->manager->getVersionNumber();
    LOG(fmt::format("OIS Version: {}.{}.{}", version >> 16, (version >> 8) & 0xFF, version & 0xFF));
    LOG("+ Release Name: " + m_impl->manager->getVersionName());
    LOG("+ Manager: " + m_impl->manager->inputSystemName());
    LOG(fmt::format("+ Total JoySticks: {}", m_impl->manager->getNumberOfDevices(OIS::OISJoyStick)));

    try
    {
        m_impl->CreateJoysticks();
    }
    catch (OIS::Exception& ex)
    {
        LOG(fmt::format("Exception raised on joystick creation: {}", ex.eText));
    }

    m_impl->CreateGamepads();
}

InputPlatform::~InputPlatform()
{
    LOG("*** Terminating OIS ***");
    m_impl->force_feedback.reset();
    for (Joystick const& joystick : m_impl->joysticks)
    {
        if (joystick.ois != nullptr)     { m_impl->manager->destroyInputObject(joystick.ois); }
        if (joystick.gamepad != nullptr) { SDL_CloseGamepad(joystick.gamepad); }
    }
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    OIS::InputManager::destroyInputSystem(m_impl->manager);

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

    m_impl->CaptureGamepads();

    for (Joystick const& joystick : m_impl->joysticks)
    {
        if (joystick.ois != nullptr) { joystick.ois->capture(); }
    }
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
    return m_impl->joysticks.at(joystick).ois == nullptr;
}

ForceFeedbackDevice* InputPlatform::GetForceFeedbackDevice() const
{
    return m_impl->force_feedback.get();
}
