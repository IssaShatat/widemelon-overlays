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

#include <QGroupBox>
#include <QLabel>
#include <QKeyEvent>
#include <QDebug>

#include <SDL2/SDL.h>

#include "types.h"
#include "Platform.h"

#include <QMessageBox>
#include <QScrollArea>

#include "InputConfigDialog.h"
#include "ui_InputConfigDialog.h"
#include "MapButton.h"
#include "ControllerSupport.h"


using namespace melonDS;
InputConfigDialog* InputConfigDialog::currentDlg = nullptr;

const int dskeyorder[12] = {0, 1, 10, 11, 5, 4, 6, 7, 9, 8, 2, 3};
const char* dskeylabels[12] = {"A", "B", "X", "Y", "Left", "Right", "Up", "Down", "L", "R", "Select", "Start"};

InputConfigDialog::InputConfigDialog(QWidget* parent) : QDialog(parent), ui(new Ui::InputConfigDialog)
{
    ui->setupUi(this);
    setAttribute(Qt::WA_DeleteOnClose);

    emuInstance = ((MainWindow*)parent)->getEmuInstance();

    Config::Table& instcfg = emuInstance->getLocalConfig();
    Config::Table keycfg = instcfg.GetTable("Keyboard");
    Config::Table joycfg = instcfg.GetTable("Joystick");

    for (int i = 0; i < keypad_num; i++)
    {
        const char* btn = EmuInstance::buttonNames[dskeyorder[i]];
        keypadKeyMap[i] = keycfg.GetInt(btn);
        keypadJoyMap[i] = joycfg.GetInt(btn);
    }

    int i = 0;
    for (int hotkey : hk_addons)
    {
        const char* btn = EmuInstance::hotkeyNames[hotkey];
        addonsKeyMap[i] = keycfg.GetInt(btn);
        addonsJoyMap[i] = joycfg.GetInt(btn);
        i++;
    }

    i = 0;
    for (int hotkey : hk_general)
    {
        const char* btn = EmuInstance::hotkeyNames[hotkey];
        hkGeneralKeyMap[i] = keycfg.GetInt(btn);
        hkGeneralJoyMap[i] = joycfg.GetInt(btn);
        i++;
    }

    for (int m = 0; m < hk_mods_num; m++)
    {
        const char* btn = EmuInstance::hotkeyNames[hk_mods[m].hotkey];
        hkModsKeyMap[m] = keycfg.GetInt(btn);
        hkModsJoyMap[m] = joycfg.GetInt(btn);
    }

    setWindowTitle("Controls");
    ui->label->setText("Controller:");
    ui->tabWidget->setTabText(ui->tabWidget->indexOf(ui->tabInput), "DS buttons");
    ui->tabWidget->setTabText(ui->tabWidget->indexOf(ui->tabHotkeysGeneral), "Emulator hotkeys");

    populatePage(ui->tabAddons, hk_addons_labels, addonsKeyMap, addonsJoyMap);
    populatePage(ui->tabHotkeysGeneral, hk_general_labels, hkGeneralKeyMap, hkGeneralJoyMap);

    joystickID = instcfg.GetInt("JoystickID");

    int njoy = SDL_NumJoysticks();
    if (njoy > 0)
    {
        for (int i = 0; i < njoy; i++)
        {
            const char* name = SDL_JoystickNameForIndex(i);
            ui->cbxJoystick->addItem(QString(name));
        }
        ui->cbxJoystick->setCurrentIndex(joystickID);
    }
    else
    {
        ui->cbxJoystick->addItem("(no controller connected)");
        ui->cbxJoystick->setEnabled(false);
    }

    setupKeypadPage();
    setupModsPage();

    // One click maps every DS button and WideMelon function to the controller.
    auto* preset = new QPushButton("Use recommended layout");
    preset->setToolTip("Maps the DS buttons where they sit on a DS, zoom to the triggers, "
                       "and the touch screen functions to the stick clicks.");
    preset->setEnabled(ui->cbxJoystick->isEnabled());
    preset->setAutoDefault(false);
    connect(preset, &QPushButton::clicked, this, [this] { applyRecommendedLayout(); });
    for (QHBoxLayout* row : findChildren<QHBoxLayout*>())
    {
        if (row->indexOf(ui->cbxJoystick) >= 0)
        {
            row->addWidget(preset);
            break;
        }
    }

    int inst = emuInstance->getInstanceID();
    if (inst > 0)
        ui->lblInstanceNum->setText(QString("Configuring mappings for instance %1").arg(inst+1));
    else
        ui->lblInstanceNum->hide();
}

InputConfigDialog::~InputConfigDialog()
{
    delete ui;
}

void InputConfigDialog::setupKeypadPage()
{
    for (int i = 0; i < keypad_num; i++)
    {
        QPushButton* pushButtonKey = this->findChild<QPushButton*>(QStringLiteral("btnKey") + dskeylabels[i]);
        QPushButton* pushButtonJoy = this->findChild<QPushButton*>(QStringLiteral("btnJoy") + dskeylabels[i]);

        KeyMapButton* keyMapButtonKey = new KeyMapButton(&keypadKeyMap[i], false);
        JoyMapButton* keyMapButtonJoy = new JoyMapButton(&keypadJoyMap[i], false);

        pushButtonKey->parentWidget()->layout()->replaceWidget(pushButtonKey, keyMapButtonKey);
        pushButtonJoy->parentWidget()->layout()->replaceWidget(pushButtonJoy, keyMapButtonJoy);

        delete pushButtonKey;
        delete pushButtonJoy;

        if (ui->cbxJoystick->isEnabled())
        {
            ui->stackMapping->setCurrentIndex(1);
        }
    }
}

void InputConfigDialog::setupModsPage()
{
    // WideMelon's own functions get their own tab, right after the DS
    // buttons: one row per function, keyboard and controller side by side.
    auto* page = new QWidget;
    auto* outer = new QVBoxLayout(page);

    auto* intro = new QLabel("Click a box, then press the key or controller button to use. "
                             "Backspace clears a box; Escape cancels.");
    intro->setWordWrap(true);
    outer->addWidget(intro);

    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(6);
    grid->setColumnStretch(0, 3);
    grid->setColumnStretch(1, 2);
    grid->setColumnStretch(2, 2);

    auto header = [](const QString& text) {
        auto* l = new QLabel(text);
        QFont f = l->font();
        f.setBold(true);
        l->setFont(f);
        return l;
    };
    grid->addWidget(header("Function"), 0, 0);
    grid->addWidget(header("Keyboard"), 0, 1);
    grid->addWidget(header("Controller"), 0, 2);

    for (int m = 0; m < hk_mods_num; m++)
    {
        auto* name = new QLabel(QString("%1<br><span style=\"color: gray; font-size: small;\">%2</span>")
                                .arg(hk_mods[m].label, hk_mods[m].help));
        name->setTextFormat(Qt::RichText);
        name->setWordWrap(true);

        auto* key = new KeyMapButton(&hkModsKeyMap[m], true);
        auto* joy = new JoyMapButton(&hkModsJoyMap[m], true);
        key->setMinimumWidth(150);
        joy->setMinimumWidth(150);

        grid->addWidget(name, m + 1, 0);
        grid->addWidget(key, m + 1, 1);
        grid->addWidget(joy, m + 1, 2);
    }
    outer->addLayout(grid);
    outer->addStretch(1);

    ui->tabWidget->insertTab(ui->tabWidget->indexOf(ui->tabInput) + 1, page, "Zoom and touch screen");
}

void InputConfigDialog::refreshJoyButtons()
{
    for (JoyMapButton* button : findChildren<JoyMapButton*>())
        button->refresh();
}

void InputConfigDialog::applyRecommendedLayout()
{
    std::map<std::string, int> layout;
    {
        auto mutex = emuInstance->getJoyMutex();
        SDL_LockMutex(mutex.get());
        layout = ControllerSupport::recommendedLayout(emuInstance->getController());
        SDL_UnlockMutex(mutex.get());
    }
    if (layout.empty())
    {
        QMessageBox::information(this, "Controls",
            "This controller has no standard layout that WideMelon knows. "
            "Map the buttons one by one instead.");
        return;
    }

    auto value = [&layout](const char* name) {
        const auto it = layout.find(name);
        return it == layout.end() ? -1 : it->second;
    };

    // Every controller mapping is replaced, so no button ends up doing two things.
    for (int i = 0; i < keypad_num; i++)
        keypadJoyMap[i] = value(EmuInstance::buttonNames[dskeyorder[i]]);
    int i = 0;
    for (int hotkey : hk_addons) { Q_UNUSED(hotkey); addonsJoyMap[i++] = -1; }
    i = 0;
    for (int hotkey : hk_general) { Q_UNUSED(hotkey); hkGeneralJoyMap[i++] = -1; }
    for (int m = 0; m < hk_mods_num; m++)
        hkModsJoyMap[m] = value(EmuInstance::hotkeyNames[hk_mods[m].hotkey]);

    refreshJoyButtons();
}

void InputConfigDialog::populatePage(QWidget* page,
    const std::initializer_list<const char*>& labels,
    int* keymap, int* joymap)
{
    // kind of a hack
    bool ishotkey = (page != ui->tabInput);

    QHBoxLayout* main_layout = new QHBoxLayout();

    QGroupBox* group;
    QGridLayout* group_layout;

    group = new QGroupBox("Keyboard mappings:");
    main_layout->addWidget(group);
    group_layout = new QGridLayout();
    group_layout->setSpacing(1);
    int i = 0;
    for (const char* labelStr : labels)
    {
        QLabel* label = new QLabel(QString(labelStr)+":");
        KeyMapButton* btn = new KeyMapButton(&keymap[i], ishotkey);

        group_layout->addWidget(label, i, 0);
        group_layout->addWidget(btn, i, 1);
        i++;
    }
    group_layout->setRowStretch(labels.size(), 1);
    group->setLayout(group_layout);
    group->setMinimumWidth(275);

    group = new QGroupBox("Controller mappings:");
    main_layout->addWidget(group);
    group_layout = new QGridLayout();
    group_layout->setSpacing(1);
    i = 0;
    for (const char* labelStr : labels)
    {
        QLabel* label = new QLabel(QString(labelStr)+":");
        JoyMapButton* btn = new JoyMapButton(&joymap[i], ishotkey);

        group_layout->addWidget(label, i, 0);
        group_layout->addWidget(btn, i, 1);
        i++;
    }
    group_layout->setRowStretch(labels.size(), 1);
    group->setLayout(group_layout);
    group->setMinimumWidth(275);

    page->setLayout(main_layout);
}

void InputConfigDialog::on_InputConfigDialog_accepted()
{
    Config::Table& instcfg = emuInstance->getLocalConfig();
    Config::Table keycfg = instcfg.GetTable("Keyboard");
    Config::Table joycfg = instcfg.GetTable("Joystick");

    for (int i = 0; i < keypad_num; i++)
    {
        const char* btn = EmuInstance::buttonNames[dskeyorder[i]];
        keycfg.SetInt(btn, keypadKeyMap[i]);
        joycfg.SetInt(btn, keypadJoyMap[i]);
    }

    int i = 0;
    for (int hotkey : hk_addons)
    {
        const char* btn = EmuInstance::hotkeyNames[hotkey];
        keycfg.SetInt(btn, addonsKeyMap[i]);
        joycfg.SetInt(btn, addonsJoyMap[i]);
        i++;
    }

    i = 0;
    for (int hotkey : hk_general)
    {
        const char* btn = EmuInstance::hotkeyNames[hotkey];
        keycfg.SetInt(btn, hkGeneralKeyMap[i]);
        joycfg.SetInt(btn, hkGeneralJoyMap[i]);
        i++;
    }

    for (int m = 0; m < hk_mods_num; m++)
    {
        const char* btn = EmuInstance::hotkeyNames[hk_mods[m].hotkey];
        keycfg.SetInt(btn, hkModsKeyMap[m]);
        joycfg.SetInt(btn, hkModsJoyMap[m]);
    }

    instcfg.SetInt("JoystickID", joystickID);
    Config::Save();

    emuInstance->inputLoadConfig();

    closeDlg();
}

void InputConfigDialog::on_InputConfigDialog_rejected()
{
    Config::Table& instcfg = emuInstance->getLocalConfig();
    emuInstance->setJoystick(instcfg.GetInt("JoystickID"));

    closeDlg();
}

void InputConfigDialog::on_btnKeyMapSwitch_clicked()
{
    ui->stackMapping->setCurrentIndex(0);
}

void InputConfigDialog::on_btnJoyMapSwitch_clicked()
{
    ui->stackMapping->setCurrentIndex(1);
}

void InputConfigDialog::on_cbxJoystick_currentIndexChanged(int id)
{
    // prevent a spurious change
    if (ui->cbxJoystick->count() < 2) return;

    joystickID = id;
    emuInstance->setJoystick(id);
    refreshJoyButtons(); // button names follow the controller
}

SDL_GameController* InputConfigDialog::getController()
{
    return emuInstance->getController();
}

QString JoyMapButton::mappingText()
{
    SDL_GameController* pad = nullptr;
    std::shared_ptr<SDL_mutex> mutex;
    if (parentDialog)
    {
        mutex = parentDialog->getJoyMutex();
        SDL_LockMutex(mutex.get());
        pad = parentDialog->getController();
    }
    const QString text = ControllerSupport::describeMapping(*mapping, pad);
    if (mutex) SDL_UnlockMutex(mutex.get());
    return text;
}

SDL_Joystick* InputConfigDialog::getJoystick()
{
    return emuInstance->getJoystick();
}

std::shared_ptr<SDL_mutex> InputConfigDialog::getJoyMutex()
{
    return emuInstance->getJoyMutex();
}
