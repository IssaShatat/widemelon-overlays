// WideMelon's home page: pick a game and set up the basics.
// Copyright (C) 2026 WideMelon contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QFrame;

// The page shown while no game is running. It holds no settings of its own:
// the main window hands it the current state and acts on its signals.
class HomePage : public QWidget
{
    Q_OBJECT

public:
    struct Game
    {
        QString path;  // as stored in the recent list
        QString title; // file name without its extension
        QString folder;
    };

    struct State
    {
        QList<Game> recent;

        // Picture settings as saved, and as this session started with.
        int viewWidth = 342;
        int scale = 4;
        bool fullscreen = false;
        int activeViewWidth = 342;
        int activeScale = 4;

        bool overlayEnabled = true;
        int overlaySize = 1;

        QString controllerName;        // empty when none is connected
        bool controllerMapped = false; // DS buttons are mapped to it
        bool controllerKnown = false;  // a recommended layout exists for it
    };

    explicit HomePage(QWidget* parent = nullptr);

    void setState(const State& state);

signals:
    void playRequested(const QString& path);
    void openRequested();
    void pictureChanged(int viewWidth, int scale, bool fullscreen);
    void restartRequested();
    void controlsRequested();
    void recommendedControlsRequested();
    void overlayEnabledChanged(bool enabled);
    void overlaySizeChanged(int size);
    void advancedPictureRequested();
    void phoneRequested();

private:
    void emitPicture();

    State state;
    bool applying = false;

    QWidget* continueBox;
    QLabel* continueTitle;
    QLabel* continueFolder;
    QPushButton* playButton;
    QLabel* recentHeading;
    QFrame* recentRule = nullptr;
    QWidget* playFiller = nullptr;
    QListWidget* recentList;
    QWidget* emptyBox;
    QPushButton* openButton;

    QComboBox* shapeBox;
    QComboBox* sharpnessBox;
    QCheckBox* fullscreenBox;
    QFrame* restartBar;

    QLabel* controllerDot;
    QLabel* controllerStatus;
    QLabel* controllerHint;
    QPushButton* controllerSetup;

    QCheckBox* overlayBox;
    QComboBox* overlaySizeBox;
};
