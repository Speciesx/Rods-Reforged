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

#include <OIS.h>

#include <algorithm>

#ifdef _WIN32
#   include <windows.h>
#endif

using namespace RoR;

namespace {

// Same numbers on both sides, so the codes need no table
static_assert(int(OIS::KC_ESCAPE) == int(KC_ESCAPE) && int(OIS::KC_OEM_102) == int(KC_OEM_102)
    && int(OIS::KC_DELETE) == int(KC_DELETE) && int(OIS::KC_MEDIASELECT) == int(KC_MEDIASELECT), "Key codes must be the same");
static_assert(int(OIS::MB_Left) == int(MB_Left) && int(OIS::MB_Right) == int(MB_Right)
    && int(OIS::MB_Middle) == int(MB_Middle) && int(OIS::MB_Button7) == int(MB_Button7), "Mouse buttons must be the same");

const int MAX_OIS_JOYSTICKS = 10;

const char* const DEVICE_TYPES[] = { "Unknown Device", "Keyboard", "Mouse", "JoyStick", "Tablet", "Other Device" };

MouseState Convert(OIS::MouseState const& mouse)
{
    MouseState result;
    result.width = mouse.width;
    result.height = mouse.height;
    result.X = { mouse.X.abs, mouse.X.rel };
    result.Y = { mouse.Y.abs, mouse.Y.rel };
    result.Z = { mouse.Z.abs, mouse.Z.rel };
    result.buttons = mouse.buttons;
    return result;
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

struct InputPlatform::Impl: public OIS::KeyListener, public OIS::MouseListener, public OIS::JoyStickListener
{
    OIS::InputManager*          manager = nullptr;
    OIS::Keyboard*              keyboard = nullptr;
    OIS::Mouse*                 mouse = nullptr;
    std::vector<OIS::JoyStick*> joysticks;
    std::unique_ptr<ForceFeedbackOis> force_feedback;
    InputListener*              listener = nullptr;

    // OIS WORKAROUND: After a window focus is restored for the 2nd+ time, OIS delivers a fabricated 'LMB pressed' event,
    //    without ever sending matching 'LMB released', see analysis: https://github.com/RigsOfRods/rigs-of-rods/pull/3184#issuecomment-2380397463
    // This has a very prominent negative effect, see https://github.com/RigsOfRods/rigs-of-rods/issues/2468
    // There's no way to recognize the event as fake, we must track if there was a frame or a LMB press since the focus changed.
    bool                        is_lmb_suspicious = true;

    // OIS::KeyListener
    bool keyPressed(OIS::KeyEvent const& arg) override
    {
        if (listener) { listener->OnKeyPressed({ static_cast<KeyCode>(arg.key), arg.text }); }
        return true;
    }
    bool keyReleased(OIS::KeyEvent const& arg) override
    {
        if (listener) { listener->OnKeyReleased({ static_cast<KeyCode>(arg.key), arg.text }); }
        return true;
    }

    // OIS::MouseListener
    bool mouseMoved(OIS::MouseEvent const& arg) override
    {
        if (listener) { listener->OnMouseMoved(Convert(arg.state)); }
        return true;
    }
    bool mousePressed(OIS::MouseEvent const&, OIS::MouseButtonID id) override
    {
        if (id == OIS::MB_Left && is_lmb_suspicious) { return true; }
        if (listener) { listener->OnMousePressed(static_cast<MouseButton>(id)); }
        return true;
    }
    bool mouseReleased(OIS::MouseEvent const&, OIS::MouseButtonID id) override
    {
        if (listener) { listener->OnMouseReleased(static_cast<MouseButton>(id)); }
        return true;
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
            if (listener && joysticks[i] == arg.device)
            {
                listener->OnJoystickChanged(static_cast<int>(i), Convert(*joysticks[i], arg.state));
            }
        }
        return true;
    }

    void CreateJoysticks()
    {
        const int num_joysticks = std::min(manager->getNumberOfDevices(OIS::OISJoyStick), MAX_OIS_JOYSTICKS);
        for (int i = 0; i < num_joysticks; i++)
        {
            OIS::JoyStick* joystick = static_cast<OIS::JoyStick*>(manager->createInputObject(OIS::OISJoyStick, true));
            joysticks.push_back(joystick);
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

InputPlatform::InputPlatform(size_t window, int width, int height, bool is_exclusive):
    m_impl(std::make_unique<Impl>())
{
    LOG("*** Initializing OIS ***");

    OIS::ParamList params;
    params.insert({ "WINDOW", std::to_string(window) });
    if (!is_exclusive)
    {
#ifdef _WIN32
        params.insert({ "w32_mouse", "DISCL_FOREGROUND" });
        params.insert({ "w32_mouse", "DISCL_NONEXCLUSIVE" });
        params.insert({ "w32_keyboard", "DISCL_FOREGROUND" });
        params.insert({ "w32_keyboard", "DISCL_NONEXCLUSIVE" });
#else
        params.insert({ "x11_mouse_hide", "true" });
        params.insert({ "XAutoRepeatOn", "false" });
        params.insert({ "x11_mouse_grab", "false" });
        params.insert({ "x11_keyboard_grab", "false" });
#endif
    }

#ifdef _WIN32
    ShowCursor(is_exclusive ? TRUE : FALSE); // TRUE to make `MSG_APP_REINIT_INPUT_REQUESTED` work correctly
#endif

    m_impl->manager = OIS::InputManager::createInputSystem(params);

    //Print debugging information
    const unsigned int version = m_impl->manager->getVersionNumber();
    LOG(fmt::format("OIS Version: {}.{}.{}", version >> 16, (version >> 8) & 0xFF, version & 0xFF));
    LOG("+ Release Name: " + m_impl->manager->getVersionName());
    LOG("+ Manager: " + m_impl->manager->inputSystemName());
    LOG(fmt::format("+ Total Keyboards: {}", m_impl->manager->getNumberOfDevices(OIS::OISKeyboard)));
    LOG(fmt::format("+ Total Mice: {}", m_impl->manager->getNumberOfDevices(OIS::OISMouse)));
    LOG(fmt::format("+ Total JoySticks: {}", m_impl->manager->getNumberOfDevices(OIS::OISJoyStick)));
    for (auto const& device : m_impl->manager->listFreeDevices())
    {
        LOG(fmt::format("* Device: {} Vendor: {}", DEVICE_TYPES[device.first], device.second));
    }

    try
    {
        m_impl->keyboard = static_cast<OIS::Keyboard*>(m_impl->manager->createInputObject(OIS::OISKeyboard, true));
        m_impl->keyboard->setTextTranslation(OIS::Keyboard::Unicode);
        m_impl->keyboard->setEventCallback(m_impl.get());
    }
    catch (OIS::Exception& ex)
    {
        LOG(fmt::format("Exception raised on keyboard creation: {}", ex.eText));
    }

    try
    {
        m_impl->CreateJoysticks();
    }
    catch (OIS::Exception& ex)
    {
        LOG(fmt::format("Exception raised on joystick creation: {}", ex.eText));
    }

    try
    {
        m_impl->mouse = static_cast<OIS::Mouse*>(m_impl->manager->createInputObject(OIS::OISMouse, true));
        m_impl->mouse->setEventCallback(m_impl.get());
    }
    catch (OIS::Exception& ex)
    {
        LOG(fmt::format("Exception raised on mouse creation: {}", ex.eText));
    }

    this->SetWindowSize(width, height);

    // set the mouse to the middle of the screen, hackish!
#ifdef _WIN32
    // under linux, this will not work and the cursor will never reach (0,0)
    if (m_impl->mouse != nullptr)
    {
        OIS::MouseState& mouse = const_cast<OIS::MouseState&>(m_impl->mouse->getMouseState());
        mouse.X.abs = width / 2;
        mouse.Y.abs = height / 2;
    }
#endif
}

InputPlatform::~InputPlatform()
{
    LOG("*** Terminating OIS ***");
    if (m_impl->mouse != nullptr) { m_impl->manager->destroyInputObject(m_impl->mouse); }
    if (m_impl->keyboard != nullptr) { m_impl->manager->destroyInputObject(m_impl->keyboard); }
    m_impl->force_feedback.reset();
    for (OIS::JoyStick* joystick : m_impl->joysticks)
    {
        m_impl->manager->destroyInputObject(joystick);
    }
    OIS::InputManager::destroyInputSystem(m_impl->manager);
}

void InputPlatform::SetListener(InputListener* listener)
{
    m_impl->listener = listener;
}

void InputPlatform::SetWindowSize(int width, int height)
{
    if (m_impl->mouse == nullptr)
        return;

    OIS::MouseState const& mouse = m_impl->mouse->getMouseState();
    mouse.width = width;
    mouse.height = height;
}

void InputPlatform::OnWindowFocusChanged()
{
    m_impl->is_lmb_suspicious = true;
}

void InputPlatform::Capture()
{
    if (m_impl->keyboard != nullptr) { m_impl->keyboard->capture(); }
    if (m_impl->mouse != nullptr) { m_impl->mouse->capture(); }
    for (OIS::JoyStick* joystick : m_impl->joysticks)
    {
        joystick->capture();
    }
    m_impl->is_lmb_suspicious = false;
}

bool InputPlatform::IsKeyDown(KeyCode key) const
{
    return m_impl->keyboard != nullptr && m_impl->keyboard->isKeyDown(static_cast<OIS::KeyCode>(key));
}

std::string InputPlatform::GetKeyLabel(KeyCode key) const
{
    return (m_impl->keyboard != nullptr) ? m_impl->keyboard->getAsString(static_cast<OIS::KeyCode>(key)) : std::string();
}

MouseState InputPlatform::GetMouseState() const
{
    return (m_impl->mouse != nullptr) ? Convert(m_impl->mouse->getMouseState()) : MouseState();
}

int InputPlatform::GetNumJoysticks() const
{
    return static_cast<int>(m_impl->joysticks.size());
}

std::string InputPlatform::GetJoystickName(int joystick) const
{
    return m_impl->joysticks.at(joystick)->vendor();
}

JoystickState InputPlatform::GetJoystickState(int joystick) const
{
    OIS::JoyStick* device = m_impl->joysticks.at(joystick);
    return Convert(*device, device->getJoyStickState());
}

ForceFeedbackDevice* InputPlatform::GetForceFeedbackDevice() const
{
    return m_impl->force_feedback.get();
}
