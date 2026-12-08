/*
    Copyright 2016-2026 melonDS team

    This file is part of melonDS.

    melonDS is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    melonDS is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with melonDS. If not, see http://www.gnu.org/licenses/.
*/

#ifndef INPUTCONFIGDIALOG_H
#define INPUTCONFIGDIALOG_H

#include <QDialog>
#include <QPushButton>
#include <initializer_list>

#include "Config.h"
#include "EmuInstance.h"

static constexpr int keypad_num = 12;

static constexpr std::initializer_list<int> hk_addons =
{
    HK_SolarSensorIncrease,
    HK_SolarSensorDecrease,
    HK_GuitarGripGreen,
    HK_GuitarGripRed,
    HK_GuitarGripYellow,
    HK_GuitarGripBlue,
};

static constexpr std::initializer_list<const char*> hk_addons_labels =
{
    "[Boktai] Sunlight + ",
    "[Boktai] Sunlight - ",
    "[Guitar Grip] Green",
    "[Guitar Grip] Red",
    "[Guitar Grip] Yellow",
    "[Guitar Grip] Blue",
};

static_assert(hk_addons.size() == hk_addons_labels.size());

static constexpr std::initializer_list<int> hk_general =
{
    HK_Reset,
    HK_FrameStep,
    HK_SlowMo,
    HK_SlowMoToggle,
    HK_FrameLimitToggle,
    HK_Lid,
    HK_Mic,
    HK_SwapScreens,
    HK_SwapScreenEmphasis,
    HK_PowerButton,
    HK_VolumeUp,
    HK_VolumeDown,
    HK_AudioMuteToggle
};

static constexpr std::initializer_list<const char*> hk_general_labels =
{
    "Reset",
    "Frame step",
    "Slow mo",
    "Toggle slow mo",
    "Toggle FPS limit",
    "Close/open lid",
    "Microphone",
    "Swap screens",
    "Swap screen emphasis",
    "DSi Power button",
    "DSi Volume up",
    "DSi Volume down",
    "Toggle audio mute"
};

static_assert(hk_general.size() == hk_general_labels.size());

// WideMelon's own functions: the touch screen overlay and the 3D zoom.
struct ModFunction
{
    int hotkey;
    const char* label;
    const char* help;
};

static constexpr ModFunction hk_mods[] =
{
    {HK_ZoomIn, "Zoom in", "Hold to move the camera closer."},
    {HK_ZoomOut, "Zoom out", "Hold to see more of the world. Press with Zoom in to reset."},
    {HK_ZoomReset, "Reset zoom", "Back to the game's own view."},
    {HK_TouchOverlayToggle, "Show / hide touch screen", "Brings the touch screen up, or puts it away."},
    {HK_TouchOverlayTap, "Tap at the pointer", "Touches where the right-stick pointer is."},
    {HK_TouchOverlayStyle, "Change this screen's style", "Steps through side panel, corner, battle buttons, large and hidden."},
    {HK_TouchOverlayTeachHide, "Hide on this screen", "Keeps the touch screen away whenever this screen is up."},
    {HK_FastForward, "Fast forward", "Hold to speed the game up."},
    {HK_FastForwardToggle, "Fast forward on / off", "Keeps the game sped up until pressed again."},
    {HK_FullscreenToggle, "Fullscreen", "Switches between a window and fullscreen."},
    {HK_Pause, "Pause", "Pauses and resumes the game."},
};
static constexpr int hk_mods_num = sizeof(hk_mods) / sizeof(hk_mods[0]);


namespace Ui { class InputConfigDialog; }
class InputConfigDialog;

class InputConfigDialog : public QDialog
{
    Q_OBJECT

public:
    explicit InputConfigDialog(QWidget* parent);
    ~InputConfigDialog();

    SDL_Joystick* getJoystick();
    SDL_GameController* getController();
    std::shared_ptr<SDL_mutex> getJoyMutex();

    static InputConfigDialog* currentDlg;
    static InputConfigDialog* openDlg(QWidget* parent)
    {
        if (currentDlg)
        {
            currentDlg->activateWindow();
            return currentDlg;
        }

        currentDlg = new InputConfigDialog(parent);
        currentDlg->open();
        return currentDlg;
    }
    static void closeDlg()
    {
        currentDlg = nullptr;
    }

private slots:
    void on_InputConfigDialog_accepted();
    void on_InputConfigDialog_rejected();

    void on_btnKeyMapSwitch_clicked();
    void on_btnJoyMapSwitch_clicked();
    void on_cbxJoystick_currentIndexChanged(int id);

private:
    void populatePage(QWidget* page,
        const std::initializer_list<const char*>& labels,
        int* keymap, int* joymap);
    void setupKeypadPage();
    void setupModsPage();
    void applyRecommendedLayout();
    void refreshJoyButtons();

    Ui::InputConfigDialog* ui;

    EmuInstance* emuInstance;

    int keypadKeyMap[12], keypadJoyMap[12];
    int addonsKeyMap[hk_addons.size()], addonsJoyMap[hk_addons.size()];
    int hkGeneralKeyMap[hk_general.size()], hkGeneralJoyMap[hk_general.size()];
    int hkModsKeyMap[hk_mods_num], hkModsJoyMap[hk_mods_num];
    int joystickID;
};


#endif // INPUTCONFIGDIALOG_H
