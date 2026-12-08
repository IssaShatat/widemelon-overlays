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

// Touch overlay: draws the DS touchscreen over a full-window top screen.
//
// The model is deliberately small:
//  - The touchscreen shows as a panel unless the current screen is "Hidden".
//  - Each screen can have a style (side panel, small corner, large centre,
//    hidden). The style is remembered per screen and per game.
//  - The screen shown while walking around is learned as Hidden automatically.
//  - Battle menus are cut into their separate buttons. That happens only while
//    the touchscreen is checked, pixel by pixel, to be showing that menu, so
//    the pieces can never be cut from a different screen.
//
// Screens are recognised from the touchscreen image, never from game memory,
// so ROM hacks that move memory around still work.
//
// Threading: the render thread calls submitScreen(), submitThumbnail(),
// frame(), the cursor functions and noteMovement(); the GUI thread calls the
// input, style and settings functions. Every public function takes the
// internal lock.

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
    QRectF src; // region of the 256x192 touchscreen, in DS pixels
    bool optional = false; // drawn only while the region holds a button
};

// A style: one or more regions of the touchscreen, drawn at one place on the
// window, either stacked as a column or keeping the places they have on the
// touchscreen. Every region uses the same pixel scale, so the pieces look like
// parts of one interface.
struct Layout
{
    QString id;
    QString label;
    bool hidden = false;  // the touchscreen is not drawn
    bool dim = false;     // darken the game behind (keyboards)
    QString anchor = "right"; // bottom, bottom-left, bottom-right, left, right, top, top-left, top-right, center
    float dx = 0.f;       // offset from the anchor, in units of window height
    float dy = 0.f;
    float size = 0.36f;   // touchscreen height as a fraction of window height, before snapping
    float gap = 0.012f;   // space between panels, fraction of window height
    float radius = 10.f;  // corner radius in logical pixels at 1080p
    bool keep = false;    // panels keep their places relative to each other
    QString detect;       // built-in screen check; such a style is automatic
    std::vector<Panel> panels;
};

struct Signature
{
    QString layout;
    Thumb thumb;
    Normalized norm;
    bool automatic = false; // learned while walking around, not chosen by hand
    bool explore = false;   // the player walks around on this screen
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
    QPointF ripple; // tap ripple centre, logical pixels
    float rippleT;  // 0..1 while a ripple runs, otherwise -1
};

struct Frame
{
    std::vector<DrawItem> items;
    bool visible = false;
    float dim = 0.f;        // full-window vignette, for focus screens

    // Soft dark backdrop behind the whole column, so the pieces read as one
    // part of the HUD.
    QRectF backdrop;
    float backdropAlpha = 0.f;
    float backdropRadius = 0.f;

    // Controller cursor (right stick), in logical window pixels.
    bool cursor = false;
    QPointF cursorPos;
    float cursorAlpha = 0.f;
    float cursorPress = 0.f;
};

struct Options
{
    float scale = 1.f;   // panel size multiplier
    bool mirror = false; // swap left and right
    bool battleButtons = true; // cut battle menus into their buttons
};

class Overlay
{
public:
    Overlay();

    // Settings directory: holds overlay_layouts.json (user overrides),
    // overlay_layouts.defaults.json (reference copy), layouts/<GAMECODE>.json,
    // screens/<game>.json (remembered screens) and snapshots/.
    void setDirectory(const QString& dir);
    void setOptions(const Options& options);
    // Game identity, e.g. "IREO-1A2B" (game code and header CRC). Empty when no game runs.
    void setGame(const QString& gameKey, const QString& gameCode);
    QString game();

    // Render thread: the whole 256x192 BGRA touchscreen, top row first. Checks
    // it for the screens that have an automatic style.
    void submitScreen(const uint32_t* bgra, qint64 nowMs);
    // Render thread: 32x24 BGRA thumbnail of the touchscreen.
    void submitThumbnail(const uint32_t* bgra, qint64 nowMs);
    // Render thread: full 256x192 BGRA touchscreen, when a snapshot was requested.
    void submitFullFrame(const uint32_t* bgra);
    bool wantsFullFrame();

    // Render thread: whether a left/right and an up/down direction are held.
    // The screen that stays up while the player walks around is learned as Hidden.
    void noteMovement(bool horizontal, bool vertical, float dt);

    Frame frame(float winW, float winH, qint64 nowMs);

    // Changes whenever the panels a touch could be on go away (style switch
    // or hide). A touch started under an older epoch must be released.
    int epoch();

    // True while the game shows the screen the player walks around on, or
    // while no such screen is known yet; never during a battle. Used to limit
    // the 3D zoom to exploration.
    bool exploring(qint64 nowMs);

    // Input, in logical window pixels. Returns true and DS coords if the point is on a panel.
    bool hitTest(QPointF pt, float winW, float winH, int& dsX, int& dsY);
    void setHover(QPointF pt, bool inside);
    void setPressed(bool pressed, QPointF pt, qint64 nowMs);

    // Controller cursor: stick axes in -1..1.
    void stickInput(float ax, float ay, float dt, float winW, float winH, qint64 nowMs);
    bool cursorTarget(float winW, float winH, int& dsX, int& dsY);
    void setCursorPressed(bool pressed, qint64 nowMs);

    void toggleVisibility(qint64 nowMs);
    // Sets the style of the screen that is showing now and remembers it.
    void setStyle(const QString& layoutId);
    // Moves the current screen to the next style.
    void cycleStyle();
    void forgetAll();
    void requestSnapshot();
    QString lastMessage();

    std::vector<std::pair<QString, QString>> styles(); // id, label; the ones a screen can be given
    QString currentStyleId();
    QString currentStyleLabel();
    // True while an automatic style (battle buttons) is in charge of the screen.
    bool automaticNow();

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
    int matchedLayout = -1;      // index into layouts, -1 = default style
    bool matchedHidden = false;
    int lastMatchedSig = -2;
    bool lastExploring = true;
    int blankRun = 0;

    // Auto-learning of the exploration screen.
    Thumb candidate{};
    Normalized candidateNorm{};
    bool haveCandidate = false;
    float holdH = 0.f, holdV = 0.f;
    float walkedH = 0.f, walkedV = 0.f;

    enum class Force { None, Show, Hide };
    Force force = Force::None;

    // Automatic styles: the one whose check passes now, and which of its
    // optional panels hold something.
    int autoLayout = -1;
    int autoCandidate = -1;
    int autoCandidateRuns = 0;
    qint64 autoSeenMs = 0;
    qint64 autoHoldUntilMs = 0;
    qint64 battleUntilMs = 0;    // a battle menu was up a moment ago
    int presentLayout = -1;
    std::vector<bool> panelPresent;

    float alpha = 0.f;
    qint64 lastFrameMs = 0;
    int shownLayout = -1;        // style currently drawn (kept while fading out)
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
    bool announceSnapshot = false;
    QString message;

    struct Placement
    {
        std::vector<QRectF> rects;
        QRectF bounds;
        QString anchor;
        float radius = 0.f;
    };

    void loadDefaults();
    void loadLayoutFile(const QString& path);
    void loadFiles();
    void loadSignatures();
    void saveSignatures();
    void writeLayoutFile(const QString& path, const std::vector<Layout>& list);
    QString signaturePath() const;
    int findLayout(const QString& id) const;
    int defaultLayout() const;
    const Layout& activeLayout(int index) const;
    Placement place(const Layout& layout, float winW, float winH) const;
    struct Target { bool want; int layout; };
    Target resolve(qint64 nowMs) const;
    bool panelShown(const Layout& layout, size_t index) const;
    void rematch();
    void remember(const QString& layoutId, const Thumb& thumb, const Normalized& norm, bool automatic);
    bool hitTestLocked(QPointF pt, float winW, float winH, int& dsX, int& dsY);
    static Normalized normalize(const Thumb& t);
    static float distance(const Normalized& a, const Normalized& b);
};

} // namespace TouchOverlay

#endif // TOUCHOVERLAY_H
