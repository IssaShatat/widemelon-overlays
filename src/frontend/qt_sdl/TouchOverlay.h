/*
    Copyright 2026 WideMelon contributors

    This file is part of WideMelon, a derivative of melonDS.

    WideMelon is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    WideMelon is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with WideMelon. If not, see http://www.gnu.org/licenses/.
*/

#ifndef TOUCHOVERLAY_H
#define TOUCHOVERLAY_H

// Touch overlay: draws the DS touchscreen as styled floating panels over a
// full-window top screen. Which panels appear (and where) depends on what the
// touchscreen currently shows. Screens are recognised from a small thumbnail
// of the touchscreen image, never from game memory, so ROM hacks that move
// memory around still work. Taught screens are stored per game.
//
// Threading: the render thread calls submitThumbnail(), frame() and the
// cursor functions; the GUI thread calls the input, teaching and settings
// functions. Every public function takes the internal lock.

#include <array>
#include <cstdint>
#include <vector>

#include <QColor>
#include <QImage>
#include <QMutex>
#include <QPointF>
#include <QRectF>
#include <QString>

namespace TouchOverlay
{

constexpr int kThumbW = 32;
constexpr int kThumbH = 24;
constexpr int kThumbSize = kThumbW * kThumbH;
using Thumb = std::array<uint8_t, kThumbSize>;
using Normalized = std::array<float, kThumbSize>;

struct Panel
{
    QString name;
    QRectF src;          // region of the 256x192 touchscreen, in DS pixels
    QString anchor;      // bottom, bottom-left, bottom-right, left, right, top, top-left, top-right, center
    float dx = 0.f;      // offset from the anchor, in units of window height
    float dy = 0.f;
    float height = 0.3f; // panel height as a fraction of window height
    float radius = 18.f; // corner radius in logical pixels at 1080p
    QColor accent = QColor(255, 255, 255);
};

struct Layout
{
    QString id;
    QString label;
    bool hidden = false;   // a screen taught as "hide" (e.g. the overworld C-Gear)
    bool dim = false;      // darken the game behind (keyboards, big menus)
    std::vector<Panel> panels;
};

struct Signature
{
    QString layout;
    Thumb thumb;
    Normalized norm;
};

// One panel ready to draw, in logical window pixels.
struct DrawItem
{
    QRectF dst;
    QRectF src;
    float radius;
    float alpha;
    float hover;    // 0..1
    float press;    // 0..1
    QColor accent;
    QPointF ripple; // tap ripple centre, logical pixels
    float rippleT;  // 0..1 while a ripple runs, otherwise -1
};

struct Frame
{
    std::vector<DrawItem> items;
    float dim = 0.f;
    bool visible = false;

    // Controller cursor (right stick), in logical window pixels.
    bool cursor = false;
    QPointF cursorPos;
    float cursorAlpha = 0.f;
    float cursorPress = 0.f;
};

struct Options
{
    float scale = 1.f;  // panel size multiplier
    bool mirror = false; // swap left and right anchors
};

class Overlay
{
public:
    Overlay();

    // Settings directory: holds overlay_layouts.json (user overrides),
    // overlay_layouts.defaults.json (reference copy), layouts/<GAMECODE>.json,
    // screens/<game>.json (taught screens) and snapshots/.
    void setDirectory(const QString& dir);
    void setOptions(const Options& options);
    // Game identity, e.g. "IREO-1A2B" (game code and header CRC). Empty when no game runs.
    void setGame(const QString& gameKey, const QString& gameCode);
    QString game();

    // Render thread: 32x24 BGRA thumbnail of the touchscreen.
    void submitThumbnail(const uint32_t* bgra, qint64 nowMs);
    // Render thread: full 256x192 BGRA touchscreen, when a snapshot was requested.
    void submitFullFrame(const uint32_t* bgra);
    bool wantsFullFrame();

    Frame frame(float winW, float winH, qint64 nowMs);

    // Changes whenever the panels a touch could be on go away (layout switch
    // or hide). A touch started under an older epoch must be released.
    int epoch();

    // Input, in logical window pixels. Returns true and DS coords if the point is on a panel.
    bool hitTest(QPointF pt, float winW, float winH, int& dsX, int& dsY);
    void setHover(QPointF pt, bool inside);
    void setPressed(bool pressed, QPointF pt, qint64 nowMs);

    // Controller cursor: stick axes in -1..1.
    void stickInput(float ax, float ay, float dt, float winW, float winH, qint64 nowMs);
    bool cursorTarget(float winW, float winH, int& dsX, int& dsY);
    void setCursorPressed(bool pressed, qint64 nowMs);

    void toggleVisibility(qint64 nowMs);
    void teach(const QString& layoutId);
    void forgetAll();
    void requestSnapshot();
    QString lastMessage();

    std::vector<std::pair<QString, QString>> layoutChoices(); // id, label
    QString currentLayoutLabel();

private:
    QMutex lock;
    QString directory;
    QString gameKey, gameCode;
    Options options;

    std::vector<Layout> layouts;
    std::vector<Signature> signatures;

    Thumb current{};
    Normalized currentNorm{};
    bool haveCurrent = false;
    bool currentBlank = false;
    qint64 lastChangeMs = -100000;
    int matchedLayout = -1;      // index into layouts, -1 = generic
    bool matchedHidden = false;
    int lastMatchedSig = -2;

    enum class Force { None, Show, Hide };
    Force force = Force::None;

    float alpha = 0.f;
    qint64 lastFrameMs = 0;
    int shownLayout = -1;        // layout currently drawn (kept while fading out)
    int touchEpoch = 0;
    bool epochArmed = true;      // epoch bumps once per hide

    QPointF hoverPt;
    bool hoverInside = false;
    bool pressed = false;
    float pressAnim = 0.f;

    bool cursorActive = false;
    QPointF cursorPos{-1, -1};
    qint64 cursorLastMs = 0;
    float cursorAlpha = 0.f;
    bool cursorPressed = false;

    QPointF ripplePt;
    qint64 rippleMs = -100000;

    bool snapshotRequested = false;
    QString message;

    void loadDefaults();
    void loadLayoutFile(const QString& path);
    void loadFiles();
    void loadSignatures();
    void saveSignatures();
    void writeLayoutFile(const QString& path, const std::vector<Layout>& list);
    QString signaturePath() const;
    int findLayout(const QString& id) const;
    const Layout& activeLayout(int index) const;
    std::vector<QRectF> placePanels(const Layout& layout, float winW, float winH) const;
    bool wantVisible(qint64 nowMs) const;
    void rematch();
    bool hitTestLocked(QPointF pt, float winW, float winH, int& dsX, int& dsY);
    static Normalized normalize(const Thumb& t);
    static float distance(const Normalized& a, const Normalized& b);
};

} // namespace TouchOverlay

#endif // TOUCHOVERLAY_H
