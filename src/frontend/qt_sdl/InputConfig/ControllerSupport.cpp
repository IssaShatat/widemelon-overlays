// Controller names and the recommended controller layout.
// Copyright (C) 2026 WideMelon contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ControllerSupport.h"

#include "Config.h"
#include "EmuInstance.h"

namespace ControllerSupport
{

namespace
{

enum class Family { Xbox, PlayStation, Nintendo };

Family familyOf(SDL_GameController* pad)
{
    switch (SDL_GameControllerGetType(pad))
    {
    case SDL_CONTROLLER_TYPE_PS3:
    case SDL_CONTROLLER_TYPE_PS4:
    case SDL_CONTROLLER_TYPE_PS5:
        return Family::PlayStation;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
        return Family::Nintendo;
    default:
        break;
    }
    // Some drivers report PlayStation pads as "unknown"; the name still says.
    const QString name = QString::fromUtf8(SDL_GameControllerName(pad) ? SDL_GameControllerName(pad) : "").toLower();
    if (name.contains("ps3") || name.contains("ps4") || name.contains("ps5") ||
        name.contains("dualshock") || name.contains("dualsense") || name.contains("playstation") ||
        name.contains("wireless controller"))
        return Family::PlayStation;
    return Family::Xbox;
}

QString buttonName(SDL_GameControllerButton button, Family family, SDL_GameController* pad)
{
    const bool ps = family == Family::PlayStation;
    const bool nin = family == Family::Nintendo;
    switch (button)
    {
    case SDL_CONTROLLER_BUTTON_A: return ps ? "Cross" : nin ? "B" : "A";
    case SDL_CONTROLLER_BUTTON_B: return ps ? "Circle" : nin ? "A" : "B";
    case SDL_CONTROLLER_BUTTON_X: return ps ? "Square" : nin ? "Y" : "X";
    case SDL_CONTROLLER_BUTTON_Y: return ps ? "Triangle" : nin ? "X" : "Y";
    case SDL_CONTROLLER_BUTTON_BACK:
        if (ps) return SDL_GameControllerGetType(pad) == SDL_CONTROLLER_TYPE_PS5 ? "Create" : "Share";
        return nin ? "Minus" : "View";
    case SDL_CONTROLLER_BUTTON_GUIDE: return ps ? "PS button" : nin ? "Home" : "Guide";
    case SDL_CONTROLLER_BUTTON_START: return ps ? "Options" : nin ? "Plus" : "Menu";
    case SDL_CONTROLLER_BUTTON_LEFTSTICK: return ps ? "L3" : "Left stick click";
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return ps ? "R3" : "Right stick click";
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return ps ? "L1" : nin ? "L" : "LB";
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return ps ? "R1" : nin ? "R" : "RB";
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return "D-pad up";
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return "D-pad down";
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return "D-pad left";
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return "D-pad right";
#if SDL_VERSION_ATLEAST(2, 0, 14)
    case SDL_CONTROLLER_BUTTON_MISC1: return ps ? "Mute" : nin ? "Capture" : "Share";
    case SDL_CONTROLLER_BUTTON_TOUCHPAD: return "Touchpad";
#endif
    default: return QString();
    }
}

QString axisName(SDL_GameControllerAxis axis, int direction, Family family)
{
    const bool ps = family == Family::PlayStation;
    const bool nin = family == Family::Nintendo;
    // direction: 0 positive, 1 negative, 2 trigger
    switch (axis)
    {
    case SDL_CONTROLLER_AXIS_LEFTX: return direction == 1 ? "Left stick left" : "Left stick right";
    case SDL_CONTROLLER_AXIS_LEFTY: return direction == 1 ? "Left stick up" : "Left stick down";
    case SDL_CONTROLLER_AXIS_RIGHTX: return direction == 1 ? "Right stick left" : "Right stick right";
    case SDL_CONTROLLER_AXIS_RIGHTY: return direction == 1 ? "Right stick up" : "Right stick down";
    case SDL_CONTROLLER_AXIS_TRIGGERLEFT: return ps ? "L2" : nin ? "ZL" : "LT";
    case SDL_CONTROLLER_AXIS_TRIGGERRIGHT: return ps ? "R2" : nin ? "ZR" : "RT";
    default: return QString();
    }
}

// The part of a mapping value that names a joystick button or hat (low 16
// bits), or 0xFFFF when SDL binds the control to neither.
int buttonPart(const SDL_GameControllerButtonBind& bind)
{
    if (bind.bindType == SDL_CONTROLLER_BINDTYPE_BUTTON && bind.value.button >= 0 && bind.value.button < 0x100)
        return bind.value.button;
    if (bind.bindType == SDL_CONTROLLER_BINDTYPE_HAT && bind.value.hat.hat >= 0 && bind.value.hat.hat < 16)
    {
        const int mask = bind.value.hat.hat_mask;
        if (mask == SDL_HAT_UP || mask == SDL_HAT_RIGHT || mask == SDL_HAT_DOWN || mask == SDL_HAT_LEFT)
            return 0x100 | mask | (bind.value.hat.hat << 4);
    }
    return 0xFFFF;
}

// The part of a mapping value that names a joystick axis, or 0.
int axisPart(const SDL_GameControllerButtonBind& bind, int direction)
{
    if (bind.bindType != SDL_CONTROLLER_BINDTYPE_AXIS || bind.value.axis < 0 || bind.value.axis >= 16)
        return 0;
    return 0x10000 | (direction << 20) | (bind.value.axis << 24);
}

int combine(int button, int axis)
{
    if (button == 0xFFFF && axis == 0) return -1;
    if (axis == 0) return button;
    return button | axis;
}

int forButton(SDL_GameController* pad, SDL_GameControllerButton button)
{
    return combine(buttonPart(SDL_GameControllerGetBindForButton(pad, button)), 0);
}

// A trigger, whether the controller reports it as an axis or as a button.
int forTrigger(SDL_GameController* pad, SDL_GameControllerAxis trigger)
{
    const SDL_GameControllerButtonBind bind = SDL_GameControllerGetBindForAxis(pad, trigger);
    return combine(buttonPart(bind), axisPart(bind, 2));
}

// A direction: the D-pad and the left stick both move.
int forDirection(SDL_GameController* pad, SDL_GameControllerButton dpad,
                 SDL_GameControllerAxis stick, int direction)
{
    return combine(buttonPart(SDL_GameControllerGetBindForButton(pad, dpad)),
                   axisPart(SDL_GameControllerGetBindForAxis(pad, stick), direction));
}

QString genericText(int id)
{
    const bool hasbtn = ((id & 0xFFFF) != 0xFFFF);
    QString str;
    if (hasbtn)
    {
        if (id & 0x100)
        {
            static const char* dirs[] = {"", "up", "right", "", "down", "", "", "", "left"};
            const int dir = id & 0xF;
            str = QString("Hat %1 %2").arg(((id >> 4) & 0xF) + 1).arg(dir <= 8 ? dirs[dir] : "");
        }
        else
        {
            str = QString("Button %1").arg((id & 0xFFFF) + 1);
        }
    }
    if (id & 0x10000)
    {
        const int axisnum = ((id >> 24) & 0xF) + 1;
        if (hasbtn) str += " / ";
        switch ((id >> 20) & 0xF)
        {
        case 0: str += QString("Axis %1 +").arg(axisnum); break;
        case 1: str += QString("Axis %1 -").arg(axisnum); break;
        case 2: str += QString("Trigger %1").arg(axisnum); break;
        }
    }
    return str;
}

}

QString describeMapping(int id, SDL_GameController* pad)
{
    if (id == -1) return "Not set";
    if (!pad) return genericText(id);

    const Family family = familyOf(pad);
    const bool hasbtn = ((id & 0xFFFF) != 0xFFFF);
    QString button, axis;

    if (hasbtn)
    {
        const int part = id & 0xFFFF;
        for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX && button.isEmpty(); b++)
        {
            const auto cb = static_cast<SDL_GameControllerButton>(b);
            if (buttonPart(SDL_GameControllerGetBindForButton(pad, cb)) == part)
                button = buttonName(cb, family, pad);
        }
        // Triggers that the controller reports as buttons.
        for (int a = SDL_CONTROLLER_AXIS_TRIGGERLEFT; a <= SDL_CONTROLLER_AXIS_TRIGGERRIGHT && button.isEmpty(); a++)
        {
            const auto ca = static_cast<SDL_GameControllerAxis>(a);
            if (buttonPart(SDL_GameControllerGetBindForAxis(pad, ca)) == part)
                button = axisName(ca, 2, family);
        }
    }

    if (id & 0x10000)
    {
        const int axisnum = (id >> 24) & 0xF;
        const int direction = (id >> 20) & 0xF;
        for (int a = 0; a < SDL_CONTROLLER_AXIS_MAX && axis.isEmpty(); a++)
        {
            const auto ca = static_cast<SDL_GameControllerAxis>(a);
            const SDL_GameControllerButtonBind bind = SDL_GameControllerGetBindForAxis(pad, ca);
            if (bind.bindType == SDL_CONTROLLER_BINDTYPE_AXIS && bind.value.axis == axisnum)
                axis = axisName(ca, direction, family);
        }
    }

    // If SDL cannot name either half, show the raw numbers for the whole
    // mapping rather than half a name.
    if ((hasbtn && button.isEmpty()) || ((id & 0x10000) && axis.isEmpty()))
        return genericText(id);
    if (!button.isEmpty() && !axis.isEmpty()) return button + " / " + axis;
    return button.isEmpty() ? axis : button;
}

QString controllerName(EmuInstance* instance)
{
    if (!instance) return QString();
    QString name;
    auto mutex = instance->getJoyMutex();
    SDL_LockMutex(mutex.get());
    if (SDL_GameController* pad = instance->getController())
    {
        if (const char* n = SDL_GameControllerName(pad)) name = QString::fromUtf8(n);
    }
    else if (SDL_Joystick* joy = instance->getJoystick())
    {
        if (const char* n = SDL_JoystickName(joy)) name = QString::fromUtf8(n);
    }
    SDL_UnlockMutex(mutex.get());
    return name.left(64);
}

bool hasControllerMappings(EmuInstance* instance)
{
    if (!instance) return false;
    Config::Table joycfg = instance->getLocalConfig().GetTable("Joystick");
    for (int i = 0; i < 12; i++)
        if (joycfg.GetInt(EmuInstance::buttonNames[i]) != -1) return true;
    return false;
}

std::map<std::string, int> recommendedLayout(SDL_GameController* pad)
{
    std::map<std::string, int> out;
    if (!pad) return out;

    // DS buttons, by position: the DS's A is on the right and B at the bottom.
    out["A"] = forButton(pad, SDL_CONTROLLER_BUTTON_B);
    out["B"] = forButton(pad, SDL_CONTROLLER_BUTTON_A);
    out["X"] = forButton(pad, SDL_CONTROLLER_BUTTON_Y);
    out["Y"] = forButton(pad, SDL_CONTROLLER_BUTTON_X);
    out["L"] = forButton(pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    out["R"] = forButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    out["Start"] = forButton(pad, SDL_CONTROLLER_BUTTON_START);
    out["Select"] = forButton(pad, SDL_CONTROLLER_BUTTON_BACK);
    out["Up"] = forDirection(pad, SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_AXIS_LEFTY, 1);
    out["Down"] = forDirection(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_AXIS_LEFTY, 0);
    out["Left"] = forDirection(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_AXIS_LEFTX, 1);
    out["Right"] = forDirection(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_AXIS_LEFTX, 0);

    // A controller SDL cannot describe gives no usable layout.
    if (out["A"] == -1 || out["B"] == -1 || out["Up"] == -1) return {};

    out["HK_ZoomOut"] = forTrigger(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
    out["HK_ZoomIn"] = forTrigger(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    out["HK_TouchOverlayToggle"] = forButton(pad, SDL_CONTROLLER_BUTTON_LEFTSTICK);
    out["HK_TouchOverlayTap"] = forButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK);
#if SDL_VERSION_ATLEAST(2, 0, 14)
    out["HK_TouchOverlayStyle"] = forButton(pad, SDL_CONTROLLER_BUTTON_TOUCHPAD);
#endif
    return out;
}

bool applyRecommendedLayout(EmuInstance* instance)
{
    if (!instance) return false;

    std::map<std::string, int> layout;
    auto mutex = instance->getJoyMutex();
    SDL_LockMutex(mutex.get());
    layout = recommendedLayout(instance->getController());
    SDL_UnlockMutex(mutex.get());
    if (layout.empty()) return false;

    // Every controller mapping is replaced, so no button ends up doing two things.
    Config::Table joycfg = instance->getLocalConfig().GetTable("Joystick");
    for (int i = 0; i < HK_MAX; i++)
        joycfg.SetInt(EmuInstance::hotkeyNames[i], -1);
    for (const auto& [key, value] : layout)
        joycfg.SetInt(key, value);
    Config::Save();
    instance->inputLoadConfig();
    return true;
}

}
