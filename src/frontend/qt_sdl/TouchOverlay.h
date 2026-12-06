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
// memory around (e.g. Boundless Black 2) still work.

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
using Thumb = std::array<uint8_t, kThumbW * kThumbH>;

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
};

// One panel ready to draw, in logical window pixels.
struct DrawItem
{
    QRectF dst;
    QRectF src;
    float radius;
    float alpha;
    float hover;  // 0..1
    float press;  // 0..1
    QColor accent;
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

class Overlay
{
public:
    Overlay();

    // Settings directory holds overlay_layouts.json, overlay_screens.json and snapshots/.
    void setDirectory(const QString& dir);

    // Called from the render thread with a 32x24 BGRA thumbnail of the touchscreen.
    void submitThumbnail(const uint32_t* bgra, qint64 nowMs);
    // Called from the render thread with the full 256x192 BGRA touchscreen when a
    // snapshot was requested (see requestSnapshot()).
    void submitFullFrame(const uint32_t* bgra);
    bool wantsFullFrame();

    Frame frame(float winW, float winH, qint64 nowMs);

    // Input, in logical window pixels. Returns true and DS coords if the point is on a panel.
    bool hitTest(QPointF pt, float winW, float winH, int& dsX, int& dsY);
    void setHover(QPointF pt, bool inside);
    void setPressed(bool pressed);

    // Controller cursor: stick axes in -1..1. Returns true and DS coords when
    // the cursor is over a panel.
    void stickInput(float ax, float ay, float dt, float winW, float winH, qint64 nowMs);
    bool cursorTarget(float winW, float winH, int& dsX, int& dsY);
    void setCursorPressed(bool pressed);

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

    std::vector<Layout> layouts;
    std::vector<Signature> signatures;

    Thumb current{};
    Thumb previous{};
    bool haveCurrent = false;
    qint64 lastChangeMs = -100000;
    int matchedLayout = -1;      // index into layouts, -1 = generic
    bool matchedHidden = false;
    int lastMatchedSig = -2;

    enum class Force { None, Show, Hide };
    Force force = Force::None;

    float alpha = 0.f;
    qint64 lastFrameMs = 0;
    int shownLayout = -1;        // layout currently drawn (kept while fading out)

    QPointF hoverPt;
    bool hoverInside = false;
    bool pressed = false;
    float pressAnim = 0.f;

    bool cursorActive = false;
    QPointF cursorPos{-1, -1};
    qint64 cursorLastMs = 0;
    float cursorAlpha = 0.f;
    bool cursorPressed = false;

    bool snapshotRequested = false;
    QString message;

    void loadDefaults();
    void loadFiles();
    void saveSignatures();
    void writeDefaultLayoutFile(const QString& path);
    int findLayout(const QString& id) const;
    const Layout& activeLayout(int index) const;
    std::vector<QRectF> placePanels(const Layout& layout, float winW, float winH) const;
    bool wantVisible(qint64 nowMs) const;
    bool hitTestLocked(QPointF pt, float winW, float winH, int& dsX, int& dsY);
    static int distance(const Thumb& a, const Thumb& b);
};

} // namespace TouchOverlay

#endif // TOUCHOVERLAY_H
