// WideMelon's home page: pick a game and set up the basics.
// Copyright (C) 2026 WideMelon contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "HomePage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QVBoxLayout>

namespace
{

const char* kStyle = R"(
    QWidget#home {
        background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #15181d, stop:1 #0c0e11);
    }
    QWidget#home QLabel { color: #e8eaed; background: transparent; }
    QLabel#brand { font-size: 26px; font-weight: 600; }
    QLabel#tagline { color: #8b929b; font-size: 13px; }

    QFrame[card="true"] {
        background: #1b1f25;
        border: 1px solid #2a3038;
        border-radius: 14px;
    }
    QLabel[role="cardTitle"] { font-size: 15px; font-weight: 600; }
    QLabel[role="eyebrow"] { color: #8b929b; font-size: 11px; font-weight: 600; }
    QLabel[role="body"] { color: #a9b0b9; font-size: 12px; }
    QLabel[role="field"] { color: #c9ced5; font-size: 13px; }
    QLabel#gameTitle { font-size: 24px; font-weight: 600; }
    QLabel#emptyTitle { font-size: 22px; font-weight: 600; }
    QLabel#footer { color: #6f7680; font-size: 12px; }

    QPushButton {
        color: #e8eaed;
        background: #2a3038;
        border: 1px solid #3a414b;
        border-radius: 8px;
        padding: 7px 14px;
        font-size: 13px;
    }
    QPushButton:hover { background: #333a44; border-color: #4a525d; }
    QPushButton:pressed { background: #232830; }
    QPushButton:focus { border-color: #7fbf5a; }
    QPushButton:disabled { color: #6f7680; background: #20242a; border-color: #2a3038; }
    QPushButton[primary="true"] {
        color: #0d1a08;
        background: #86c75f;
        border: 1px solid #9bd676;
        font-size: 15px;
        font-weight: 600;
        padding: 10px 26px;
    }
    QPushButton[primary="true"]:hover { background: #97d472; }
    QPushButton[primary="true"]:pressed { background: #73b24e; }
    QPushButton[quiet="true"] {
        color: #a9b0b9;
        background: transparent;
        border: 1px solid transparent;
        padding: 5px 10px;
    }
    QPushButton[quiet="true"]:hover { color: #e8eaed; background: #20242a; border-color: #2a3038; }

    QComboBox {
        color: #e8eaed;
        background: #232830;
        border: 1px solid #3a414b;
        border-radius: 7px;
        padding: 6px 10px;
        min-height: 22px;
        font-size: 13px;
    }
    QComboBox:hover, QComboBox:focus { border-color: #7fbf5a; }
    QComboBox::drop-down { border: none; width: 22px; }
    QComboBox QAbstractItemView {
        color: #e8eaed;
        background: #232830;
        border: 1px solid #3a414b;
        selection-background-color: #3f6b2a;
        outline: none;
    }
    QCheckBox { color: #e8eaed; font-size: 13px; spacing: 9px; background: transparent; }
    QCheckBox::indicator {
        width: 16px; height: 16px;
        border: 1px solid #4a525d;
        border-radius: 4px;
        background: #232830;
    }
    QCheckBox::indicator:hover { border-color: #7fbf5a; }
    QCheckBox::indicator:checked {
        background: #86c75f;
        border-color: #9bd676;
        image: url(:/home-check);
    }

    QListWidget {
        color: #dfe2e6;
        background: transparent;
        border: none;
        outline: none;
        font-size: 13px;
    }
    QListWidget::item { border-radius: 8px; padding: 9px 10px; }
    QListWidget::item:hover { background: #262b33; }
    QListWidget::item:selected { background: #2f4a22; color: #ffffff; }

    QFrame#restartBar {
        background: #2b2a19;
        border: 1px solid #5c5626;
        border-radius: 8px;
    }
    QFrame#restartBar QLabel { color: #e9dfa0; font-size: 12px; }
    QFrame#rule { background: #2a3038; border: none; max-height: 1px; min-height: 1px; }
)";

QLabel* makeLabel(const QString& text, const char* role, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", role);
    l->setWordWrap(true);
    return l;
}

QFrame* makeCard(QWidget* parent)
{
    auto* card = new QFrame(parent);
    card->setProperty("card", true);
    return card;
}

QPushButton* makeButton(const QString& text, QWidget* parent, const char* kind = nullptr)
{
    auto* b = new QPushButton(text, parent);
    if (kind) b->setProperty(kind, true);
    b->setCursor(Qt::PointingHandCursor);
    b->setAutoDefault(false);
    return b;
}

}

HomePage::HomePage(QWidget* parent) : QWidget(parent)
{
    setObjectName("home");
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(kStyle);

    auto* page = new QVBoxLayout(this);
    page->setContentsMargins(32, 28, 32, 20);
    page->addStretch(2);

    // The content column keeps a readable width however wide the window is.
    auto* content = new QWidget(this);
    content->setMaximumWidth(1120);
    content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(18);

    // Header
    {
        auto* row = new QHBoxLayout;
        row->setSpacing(12);
        auto* logo = new QLabel(content);
        const QPixmap pixmap(":/widemelon-logo");
        if (!pixmap.isNull())
            logo->setPixmap(pixmap.scaledToHeight(46, Qt::SmoothTransformation));
        row->addWidget(logo);

        auto* names = new QVBoxLayout;
        names->setSpacing(0);
        auto* brand = new QLabel("WideMelon", content);
        brand->setObjectName("brand");
        auto* tagline = new QLabel("Nintendo DS games in widescreen, on one screen", content);
        tagline->setObjectName("tagline");
        names->addWidget(brand);
        names->addWidget(tagline);
        row->addLayout(names);
        row->addStretch(1);

        auto* phone = makeButton("Use a phone as the touch screen", content, "quiet");
        connect(phone, &QPushButton::clicked, this, &HomePage::phoneRequested);
        row->addWidget(phone, 0, Qt::AlignVCenter);
        column->addLayout(row);
    }

    auto* body = new QHBoxLayout;
    body->setSpacing(18);

    // Play card
    {
        auto* card = makeCard(content);
        auto* layout = new QVBoxLayout(card);
        layout->setContentsMargins(24, 22, 24, 20);
        layout->setSpacing(10);

        continueBox = new QWidget(card);
        auto* cont = new QVBoxLayout(continueBox);
        cont->setContentsMargins(0, 0, 0, 0);
        cont->setSpacing(4);
        cont->addWidget(makeLabel("CONTINUE", "eyebrow", continueBox));
        continueTitle = new QLabel(continueBox);
        continueTitle->setObjectName("gameTitle");
        continueTitle->setWordWrap(true);
        cont->addWidget(continueTitle);
        continueFolder = makeLabel(QString(), "body", continueBox);
        continueFolder->setWordWrap(false);
        cont->addWidget(continueFolder);
        cont->addSpacing(10);
        auto* playRow = new QHBoxLayout;
        playButton = makeButton("Play", continueBox, "primary");
        playButton->setDefault(true);
        playRow->addWidget(playButton);
        playRow->addStretch(1);
        cont->addLayout(playRow);
        layout->addWidget(continueBox);

        emptyBox = new QWidget(card);
        auto* empty = new QVBoxLayout(emptyBox);
        empty->setContentsMargins(0, 0, 0, 0);
        empty->setSpacing(8);
        auto* emptyTitle = new QLabel("Pick a game to start", emptyBox);
        emptyTitle->setObjectName("emptyTitle");
        empty->addWidget(emptyTitle);
        empty->addWidget(makeLabel("WideMelon plays Nintendo DS game files (.nds) that you own. "
                                   "Your games will be listed here after you open them once.",
                                   "body", emptyBox));
        empty->addSpacing(8);
        auto* emptyRow = new QHBoxLayout;
        auto* emptyOpen = makeButton("Open a game...", emptyBox, "primary");
        connect(emptyOpen, &QPushButton::clicked, this, &HomePage::openRequested);
        emptyRow->addWidget(emptyOpen);
        emptyRow->addStretch(1);
        empty->addLayout(emptyRow);
        layout->addWidget(emptyBox);

        recentRule = new QFrame(card);
        recentRule->setObjectName("rule");
        layout->addSpacing(6);
        layout->addWidget(recentRule);
        layout->addSpacing(2);

        recentHeading = makeLabel("RECENT GAMES", "eyebrow", card);
        layout->addWidget(recentHeading);
        recentList = new QListWidget(card);
        recentList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        recentList->setTextElideMode(Qt::ElideMiddle);
        recentList->setCursor(Qt::PointingHandCursor);
        recentList->setMinimumHeight(150);
        layout->addWidget(recentList, 1);
        // Takes up the spare room when there is no list, so the card's
        // contents stay together at the top.
        playFiller = new QWidget(card);
        layout->addWidget(playFiller, 1);

        auto* openRow = new QHBoxLayout;
        openButton = makeButton("Open another game...", card);
        connect(openButton, &QPushButton::clicked, this, &HomePage::openRequested);
        openRow->addWidget(openButton);
        openRow->addStretch(1);
        layout->addLayout(openRow);

        connect(playButton, &QPushButton::clicked, this, [this] {
            if (!state.recent.isEmpty()) emit playRequested(state.recent.first().path);
        });
        connect(recentList, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
            const QString path = item->data(Qt::UserRole).toString();
            if (!path.isEmpty()) emit playRequested(path);
        });
        connect(recentList, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
            const QString path = item->data(Qt::UserRole).toString();
            if (!path.isEmpty()) emit playRequested(path);
        });

        body->addWidget(card, 5);
    }

    // Setup column
    {
        auto* side = new QVBoxLayout;
        side->setSpacing(14);

        // Picture
        {
            auto* card = makeCard(content);
            auto* layout = new QVBoxLayout(card);
            layout->setContentsMargins(20, 16, 20, 16);
            layout->setSpacing(10);

            auto* head = new QHBoxLayout;
            head->addWidget(makeLabel("Picture", "cardTitle", card));
            head->addStretch(1);
            auto* more = makeButton("More...", card, "quiet");
            connect(more, &QPushButton::clicked, this, &HomePage::advancedPictureRequested);
            head->addWidget(more);
            layout->addLayout(head);

            auto* grid = new QGridLayout;
            grid->setHorizontalSpacing(14);
            grid->setVerticalSpacing(10);
            grid->setColumnStretch(1, 1);

            shapeBox = new QComboBox(card);
            shapeBox->addItem("Original (4:3)", 256);
            shapeBox->addItem("16:10", 308);
            shapeBox->addItem("Widescreen (16:9)", 342);
            shapeBox->addItem("Ultrawide (21:9)", 448);
            shapeBox->addItem("Super ultrawide (32:9)", 682);
            grid->addWidget(makeLabel("Screen shape", "field", card), 0, 0);
            grid->addWidget(shapeBox, 0, 1);

            sharpnessBox = new QComboBox(card);
            static const char* names[] = {
                "1x  (DS original)", "2x", "3x", "4x  (720p)", "5x", "6x  (1080p)", "7x", "8x  (1440p and 4K)"
            };
            for (int i = 1; i <= 8; i++) sharpnessBox->addItem(names[i - 1], i);
            grid->addWidget(makeLabel("3D sharpness", "field", card), 1, 0);
            grid->addWidget(sharpnessBox, 1, 1);
            layout->addLayout(grid);

            fullscreenBox = new QCheckBox("Start in fullscreen", card);
            layout->addWidget(fullscreenBox);

            restartBar = new QFrame(card);
            restartBar->setObjectName("restartBar");
            auto* bar = new QHBoxLayout(restartBar);
            bar->setContentsMargins(12, 8, 8, 8);
            auto* barText = new QLabel("These take effect after a restart.", restartBar);
            bar->addWidget(barText, 1);
            auto* restart = makeButton("Restart now", restartBar);
            connect(restart, &QPushButton::clicked, this, &HomePage::restartRequested);
            bar->addWidget(restart);
            layout->addWidget(restartBar);

            connect(shapeBox, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { emitPicture(); });
            connect(sharpnessBox, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { emitPicture(); });
            connect(fullscreenBox, &QCheckBox::toggled, this, [this] { emitPicture(); });

            side->addWidget(card);
        }

        // Controller
        {
            auto* card = makeCard(content);
            auto* layout = new QVBoxLayout(card);
            layout->setContentsMargins(20, 16, 20, 16);
            layout->setSpacing(8);
            layout->addWidget(makeLabel("Controller", "cardTitle", card));

            auto* statusRow = new QHBoxLayout;
            statusRow->setSpacing(8);
            controllerDot = new QLabel(card);
            controllerDot->setFixedSize(10, 10);
            statusRow->addWidget(controllerDot, 0, Qt::AlignVCenter);
            controllerStatus = makeLabel(QString(), "field", card);
            statusRow->addWidget(controllerStatus, 1);
            layout->addLayout(statusRow);

            controllerHint = makeLabel(QString(), "body", card);
            layout->addWidget(controllerHint);

            auto* buttons = new QHBoxLayout;
            controllerSetup = makeButton("Set up automatically", card);
            connect(controllerSetup, &QPushButton::clicked, this, &HomePage::recommendedControlsRequested);
            buttons->addWidget(controllerSetup);
            auto* controls = makeButton("Change controls...", card);
            connect(controls, &QPushButton::clicked, this, &HomePage::controlsRequested);
            buttons->addWidget(controls);
            buttons->addStretch(1);
            layout->addLayout(buttons);

            side->addWidget(card);
        }

        // Touch screen
        {
            auto* card = makeCard(content);
            auto* layout = new QVBoxLayout(card);
            layout->setContentsMargins(20, 16, 20, 16);
            layout->setSpacing(8);
            layout->addWidget(makeLabel("Touch screen", "cardTitle", card));

            overlayBox = new QCheckBox("Show it over the game, on one screen", card);
            layout->addWidget(overlayBox);

            auto* sizeRow = new QHBoxLayout;
            sizeRow->setSpacing(14);
            sizeRow->addWidget(makeLabel("Size", "field", card));
            overlaySizeBox = new QComboBox(card);
            overlaySizeBox->addItems({"Small", "Medium", "Large", "Extra large"});
            sizeRow->addWidget(overlaySizeBox, 1);
            layout->addLayout(sizeRow);

            layout->addWidget(makeLabel("It comes up beside the game when a screen needs it and stays away "
                                        "while you walk around. Right-click the game to choose how a "
                                        "screen looks.", "body", card));

            connect(overlayBox, &QCheckBox::toggled, this, [this](bool on) {
                overlaySizeBox->setEnabled(on);
                if (!applying) emit overlayEnabledChanged(on);
            });
            connect(overlaySizeBox, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
                if (!applying) emit overlaySizeChanged(index);
            });

            side->addWidget(card);
        }

        side->addStretch(1);
        body->addLayout(side, 4);
    }

    column->addLayout(body);

    auto* footer = new QLabel("F11 fullscreen      Tab fast forward      Right-click the game for touch screen options", content);
    footer->setObjectName("footer");
    footer->setAlignment(Qt::AlignCenter);
    column->addWidget(footer);

    auto* centred = new QHBoxLayout;
    centred->addStretch(1);
    centred->addWidget(content, 100);
    centred->addStretch(1);
    page->addLayout(centred);
    page->addStretch(3);

    setState(State());
}

void HomePage::emitPicture()
{
    if (applying) return;
    state.viewWidth = shapeBox->currentData().toInt();
    state.scale = sharpnessBox->currentData().toInt();
    state.fullscreen = fullscreenBox->isChecked();
    restartBar->setVisible(state.viewWidth != state.activeViewWidth || state.scale != state.activeScale);
    emit pictureChanged(state.viewWidth, state.scale, state.fullscreen);
}

void HomePage::setState(const State& newState)
{
    state = newState;
    applying = true;

    // Play card
    const bool hasGames = !state.recent.isEmpty();
    continueBox->setVisible(hasGames);
    emptyBox->setVisible(!hasGames);
    openButton->setVisible(hasGames);
    if (hasGames)
    {
        continueTitle->setText(state.recent.first().title);
        continueFolder->setText(state.recent.first().folder);
        continueFolder->setToolTip(state.recent.first().path);
    }

    recentList->clear();
    for (int i = 1; i < state.recent.size(); i++)
    {
        auto* item = new QListWidgetItem(state.recent.at(i).title, recentList);
        item->setData(Qt::UserRole, state.recent.at(i).path);
        item->setToolTip(state.recent.at(i).path);
    }
    const bool hasMore = state.recent.size() > 1;
    recentRule->setVisible(hasMore);
    recentHeading->setVisible(hasMore);
    recentList->setVisible(hasMore);
    playFiller->setVisible(!hasMore);

    // Picture
    {
        int shape = shapeBox->findData(state.viewWidth);
        if (shape < 0)
        {
            // A custom width set in the full settings dialog.
            const int custom = shapeBox->findText("Custom", Qt::MatchStartsWith);
            if (custom >= 0) shapeBox->removeItem(custom);
            shapeBox->addItem(QString("Custom (%1 wide)").arg(state.viewWidth), state.viewWidth);
            shape = shapeBox->count() - 1;
        }
        shapeBox->setCurrentIndex(shape);
        sharpnessBox->setCurrentIndex(qBound(0, state.scale - 1, 7));
        fullscreenBox->setChecked(state.fullscreen);
        restartBar->setVisible(state.viewWidth != state.activeViewWidth || state.scale != state.activeScale);
    }

    // Controller
    {
        const bool connected = !state.controllerName.isEmpty();
        const char* color = !connected ? "#5b626c" : state.controllerMapped ? "#86c75f" : "#e0b84a";
        controllerDot->setStyleSheet(QString("background: %1; border-radius: 5px;").arg(color));
        if (!connected)
        {
            controllerStatus->setText("No controller connected");
            controllerHint->setText("Plug one in, or play with the keyboard: arrows move, X is A, Z is B, "
                                    "S is X, A is Y, Enter is Start.");
        }
        else if (!state.controllerMapped)
        {
            controllerStatus->setText(state.controllerName + " connected, not set up yet");
            controllerHint->setText(state.controllerKnown
                ? "One click maps the DS buttons, zoom on L2 and R2, and the touch screen on the stick clicks."
                : "Map its buttons in Change controls.");
        }
        else
        {
            controllerStatus->setText(state.controllerName + " ready");
            controllerHint->setText("Zoom, the touch screen and every DS button can be moved to other "
                                    "buttons in Change controls.");
        }
        controllerSetup->setVisible(connected && state.controllerKnown);
        controllerSetup->setText(state.controllerMapped ? "Reset to recommended" : "Set up automatically");
        // The one thing left to do stands out until it is done.
        const bool needsSetup = connected && !state.controllerMapped;
        if (controllerSetup->property("primary").toBool() != needsSetup)
        {
            controllerSetup->setProperty("primary", needsSetup);
            controllerSetup->style()->unpolish(controllerSetup);
            controllerSetup->style()->polish(controllerSetup);
        }
    }

    // Touch screen
    overlayBox->setChecked(state.overlayEnabled);
    overlaySizeBox->setCurrentIndex(qBound(0, state.overlaySize, 3));
    overlaySizeBox->setEnabled(state.overlayEnabled);

    applying = false;
}
