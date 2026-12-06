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

#include "TouchOverlay.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>

namespace TouchOverlay
{

namespace
{

constexpr int kMatchThreshold = 16;   // mean absolute luma difference, 0..255
constexpr int kChangeThreshold = 5;
constexpr qint64 kUntaughtLingerMs = 5000;
constexpr float kFadeInPerSec = 1.f / 0.18f;
constexpr float kFadeOutPerSec = 1.f / 0.14f;
constexpr float kMargin = 0.035f;     // window edge margin, fraction of height
constexpr float kStickDeadzone = 0.22f;
constexpr qint64 kCursorIdleMs = 4000;

QColor parseColor(const QJsonValue& v, const QColor& fallback)
{
    const QColor c(v.toString());
    return c.isValid() ? c : fallback;
}

QJsonObject panelToJson(const Panel& p)
{
    QJsonObject o;
    o["name"] = p.name;
    o["src"] = QJsonArray{p.src.x(), p.src.y(), p.src.width(), p.src.height()};
    o["anchor"] = p.anchor;
    o["dx"] = p.dx;
    o["dy"] = p.dy;
    o["height"] = p.height;
    o["radius"] = p.radius;
    o["accent"] = p.accent.name();
    return o;
}

Panel panelFromJson(const QJsonObject& o)
{
    Panel p;
    p.name = o["name"].toString();
    const QJsonArray s = o["src"].toArray();
    if (s.size() == 4)
    {
        // Clamp to the 256x192 touchscreen; file contents are untrusted.
        const double x = std::clamp(s[0].toDouble(), 0.0, 255.0);
        const double y = std::clamp(s[1].toDouble(), 0.0, 191.0);
        const double w = std::clamp(s[2].toDouble(), 1.0, 256.0 - x);
        const double h = std::clamp(s[3].toDouble(), 1.0, 192.0 - y);
        p.src = QRectF(x, y, w, h);
    }
    else
    {
        p.src = QRectF(0, 0, 256, 192);
    }
    p.anchor = o["anchor"].toString("bottom");
    p.dx = std::clamp((float)o["dx"].toDouble(0.0), -2.f, 2.f);
    p.dy = std::clamp((float)o["dy"].toDouble(0.0), -2.f, 2.f);
    p.height = std::clamp((float)o["height"].toDouble(0.3), 0.03f, 1.f);
    p.radius = std::clamp((float)o["radius"].toDouble(18.0), 0.f, 64.f);
    p.accent = parseColor(o["accent"], QColor(255, 255, 255));
    return p;
}

Panel makePanel(const char* name, QRectF src, const char* anchor, float dx, float dy,
                float height, float radius, QColor accent)
{
    Panel p;
    p.name = name;
    p.src = src;
    p.anchor = anchor;
    p.dx = dx;
    p.dy = dy;
    p.height = height;
    p.radius = radius;
    p.accent = accent;
    return p;
}

float easeOutCubic(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    const float u = 1.f - t;
    return 1.f - u * u * u;
}

} // namespace

Overlay::Overlay()
{
    loadDefaults();
}

void Overlay::loadDefaults()
{
    layouts.clear();

    // Generic card: the whole touchscreen, used for any screen not taught yet.
    {
        Layout l;
        l.id = "generic";
        l.label = "Generic card";
        // Top-right keeps it off the text box and the player's HP box.
        l.panels.push_back(makePanel("screen", QRectF(0, 0, 256, 192), "top-right",
                                     0.f, 0.f, 0.36f, 20.f, QColor("#ffffff")));
        layouts.push_back(l);
    }

    // Battle commands. Regions follow Black 2's battle touchscreen and can be
    // tuned in overlay_layouts.json from a snapshot.
    {
        Layout l;
        l.id = "battle";
        l.label = "Battle: commands";
        // Stacked in the right-hand widescreen band, clear of the HP boxes.
        l.panels.push_back(makePanel("fight", QRectF(40, 26, 176, 104), "right",
                                     0.f, -0.19f, 0.13f, 22.f, QColor("#ff5a4f")));
        l.panels.push_back(makePanel("pokemon", QRectF(170, 146, 82, 44), "right",
                                     0.f, -0.045f, 0.085f, 16.f, QColor("#5fd37a")));
        l.panels.push_back(makePanel("bag", QRectF(4, 146, 82, 44), "right",
                                     0.f, 0.065f, 0.085f, 16.f, QColor("#ffc940")));
        l.panels.push_back(makePanel("run", QRectF(94, 152, 68, 38), "right",
                                     0.f, 0.17f, 0.075f, 14.f, QColor("#5aa9ff")));
        layouts.push_back(l);
    }

    // Move selection: four moves in a 2x2 grid plus cancel.
    {
        Layout l;
        l.id = "battle_moves";
        l.label = "Battle: moves";
        const QColor accent("#ff7a59");
        l.panels.push_back(makePanel("move1", QRectF(2, 22, 124, 56), "right",
                                     0.f, -0.235f, 0.085f, 16.f, accent));
        l.panels.push_back(makePanel("move2", QRectF(130, 22, 124, 56), "right",
                                     0.f, -0.125f, 0.085f, 16.f, accent));
        l.panels.push_back(makePanel("move3", QRectF(2, 82, 124, 56), "right",
                                     0.f, -0.015f, 0.085f, 16.f, accent));
        l.panels.push_back(makePanel("move4", QRectF(130, 82, 124, 56), "right",
                                     0.f, 0.095f, 0.085f, 16.f, accent));
        l.panels.push_back(makePanel("cancel", QRectF(88, 150, 80, 40), "right",
                                     0.f, 0.2f, 0.07f, 14.f, QColor("#c9d1d9")));
        layouts.push_back(l);
    }

    // Main menu, Pokedex, bag and party: a tall card beside the action.
    {
        Layout l;
        l.id = "menu";
        l.label = "Menu";
        l.panels.push_back(makePanel("menu", QRectF(0, 0, 256, 192), "right",
                                     0.f, 0.f, 0.52f, 22.f, QColor("#8ab4ff")));
        layouts.push_back(l);
    }
    {
        Layout l;
        l.id = "pokedex";
        l.label = "Pokedex / summary";
        l.panels.push_back(makePanel("pokedex", QRectF(0, 0, 256, 192), "left",
                                     0.f, 0.f, 0.56f, 22.f, QColor("#ff6b6b")));
        layouts.push_back(l);
    }

    // Naming screens: a big centred keyboard with the game dimmed behind.
    {
        Layout l;
        l.id = "keyboard";
        l.label = "Keyboard";
        l.dim = true;
        l.panels.push_back(makePanel("keyboard", QRectF(0, 0, 256, 192), "center",
                                     0.f, 0.08f, 0.62f, 24.f, QColor("#ffffff")));
        layouts.push_back(l);
    }

    // Screens to keep hidden (overworld C-Gear, idle screens).
    {
        Layout l;
        l.id = "hide";
        l.label = "Hide (idle screen)";
        l.hidden = true;
        layouts.push_back(l);
    }
}

void Overlay::writeDefaultLayoutFile(const QString& path)
{
    QJsonArray arr;
    for (const Layout& l : layouts)
    {
        QJsonObject o;
        o["id"] = l.id;
        o["label"] = l.label;
        o["hidden"] = l.hidden;
        o["dim"] = l.dim;
        QJsonArray panels;
        for (const Panel& p : l.panels) panels.append(panelToJson(p));
        o["panels"] = panels;
        arr.append(o);
    }
    QJsonObject root;
    root["version"] = 1;
    root["note"] = "Touch overlay layouts. src is a region of the 256x192 touchscreen in DS pixels. "
                   "anchor places the panel; dx/dy and height are fractions of the window height.";
    root["layouts"] = arr;

    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

void Overlay::setDirectory(const QString& dir)
{
    QMutexLocker locker(&lock);
    directory = dir;
    QDir().mkpath(directory);
    QDir().mkpath(directory + "/snapshots");
    loadFiles();
}

void Overlay::loadFiles()
{
    loadDefaults();

    const QString layoutPath = directory + "/overlay_layouts.json";
    QFile lf(layoutPath);
    if (!lf.exists())
    {
        writeDefaultLayoutFile(layoutPath);
    }
    else if (lf.open(QIODevice::ReadOnly) && lf.size() < 4 * 1024 * 1024)
    {
        const QJsonDocument doc = QJsonDocument::fromJson(lf.readAll());
        const QJsonArray arr = doc.object()["layouts"].toArray();
        for (const QJsonValue& v : arr)
        {
            const QJsonObject o = v.toObject();
            Layout l;
            l.id = o["id"].toString().left(64);
            if (l.id.isEmpty()) continue;
            l.label = o["label"].toString(l.id).left(64);
            l.hidden = o["hidden"].toBool(false);
            l.dim = o["dim"].toBool(false);
            const QJsonArray panels = o["panels"].toArray();
            for (int i = 0; i < panels.size() && i < 16; i++)
                l.panels.push_back(panelFromJson(panels[i].toObject()));

            const int existing = findLayout(l.id);
            if (existing >= 0) layouts[existing] = l;
            else if (layouts.size() < 64) layouts.push_back(l);
        }
    }

    signatures.clear();
    QFile sf(directory + "/overlay_screens.json");
    if (sf.open(QIODevice::ReadOnly) && sf.size() < 4 * 1024 * 1024)
    {
        const QJsonArray arr = QJsonDocument::fromJson(sf.readAll()).object()["screens"].toArray();
        for (const QJsonValue& v : arr)
        {
            const QJsonObject o = v.toObject();
            const QByteArray bytes = QByteArray::fromBase64(o["thumb"].toString().toLatin1());
            if (bytes.size() != kThumbW * kThumbH) continue;
            Signature s;
            s.layout = o["layout"].toString().left(64);
            std::copy(bytes.begin(), bytes.end(), s.thumb.begin());
            signatures.push_back(s);
            if (signatures.size() >= 512) break;
        }
    }
    lastMatchedSig = -2;
}

void Overlay::saveSignatures()
{
    if (directory.isEmpty()) return;
    QJsonArray arr;
    for (const Signature& s : signatures)
    {
        QJsonObject o;
        o["layout"] = s.layout;
        o["thumb"] = QString::fromLatin1(
            QByteArray(reinterpret_cast<const char*>(s.thumb.data()), (int)s.thumb.size()).toBase64());
        arr.append(o);
    }
    QJsonObject root;
    root["version"] = 1;
    root["screens"] = arr;
    QFile f(directory + "/overlay_screens.json");
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

int Overlay::findLayout(const QString& id) const
{
    for (size_t i = 0; i < layouts.size(); i++)
        if (layouts[i].id == id) return (int)i;
    return -1;
}

const Layout& Overlay::activeLayout(int index) const
{
    if (index >= 0 && index < (int)layouts.size()) return layouts[index];
    const int generic = findLayout("generic");
    return layouts[generic >= 0 ? generic : 0];
}

int Overlay::distance(const Thumb& a, const Thumb& b)
{
    int sum = 0;
    for (size_t i = 0; i < a.size(); i++) sum += std::abs((int)a[i] - (int)b[i]);
    return sum / (int)a.size();
}

void Overlay::submitThumbnail(const uint32_t* bgra, qint64 nowMs)
{
    QMutexLocker locker(&lock);

    Thumb t;
    int total = 0;
    for (int i = 0; i < kThumbW * kThumbH; i++)
    {
        const uint32_t px = bgra[i];
        const int b = px & 0xFF, g = (px >> 8) & 0xFF, r = (px >> 16) & 0xFF;
        t[i] = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
        total += t[i];
    }

    if (!haveCurrent) lastChangeMs = nowMs; // first sighting counts as a change
    previous = haveCurrent ? current : t;
    current = t;
    haveCurrent = true;

    if (distance(current, previous) > kChangeThreshold) lastChangeMs = nowMs;

    // A black touchscreen (fades, transitions) never gets a panel.
    if (total / (kThumbW * kThumbH) < 6)
    {
        matchedHidden = true;
        matchedLayout = findLayout("hide");
        return;
    }

    int best = -1, bestDist = 1 << 30;
    for (size_t i = 0; i < signatures.size(); i++)
    {
        const int d = distance(current, signatures[i].thumb);
        if (d < bestDist) { bestDist = d; best = (int)i; }
    }

    const int sig = (best >= 0 && bestDist <= kMatchThreshold) ? best : -1;
    if (sig != lastMatchedSig)
    {
        // A new screen cancels a manual show/hide.
        force = Force::None;
        lastMatchedSig = sig;
    }

    if (sig >= 0)
    {
        matchedLayout = findLayout(signatures[sig].layout);
        matchedHidden = matchedLayout >= 0 && layouts[matchedLayout].hidden;
    }
    else
    {
        matchedLayout = -1;
        matchedHidden = false;
    }
}

bool Overlay::wantVisible(qint64 nowMs) const
{
    if (force == Force::Show) return true;
    if (force == Force::Hide) return false;
    if (!haveCurrent) return false;
    if (matchedHidden) return false;
    if (matchedLayout >= 0) return true;

    // Unknown screen. Once an idle screen has been taught, anything else is
    // worth showing; before that, show while the touchscreen keeps changing.
    const bool taughtIdle = std::any_of(signatures.begin(), signatures.end(),
        [this](const Signature& s) {
            const int l = findLayout(s.layout);
            return l >= 0 && layouts[l].hidden;
        });
    if (taughtIdle) return true;
    return hoverInside || (nowMs - lastChangeMs) < kUntaughtLingerMs;
}

std::vector<QRectF> Overlay::placePanels(const Layout& layout, float winW, float winH) const
{
    std::vector<QRectF> out;
    const float m = kMargin * winH;
    for (const Panel& p : layout.panels)
    {
        float h = p.height * winH;
        float w = h * (float)(p.src.width() / p.src.height());
        if (w > winW - 2 * m)
        {
            w = winW - 2 * m;
            h = w * (float)(p.src.height() / p.src.width());
        }

        const QString& a = p.anchor;
        float x, y;
        if (a.endsWith("left")) x = m;
        else if (a.endsWith("right")) x = winW - m - w;
        else x = (winW - w) * 0.5f;

        if (a.startsWith("top")) y = m;
        else if (a.startsWith("bottom")) y = winH - m - h;
        else y = (winH - h) * 0.5f;

        x += p.dx * winH;
        y += p.dy * winH;
        x = std::clamp(x, 0.f, std::max(0.f, winW - w));
        y = std::clamp(y, 0.f, std::max(0.f, winH - h));
        out.emplace_back(x, y, w, h);
    }
    return out;
}

Frame Overlay::frame(float winW, float winH, qint64 nowMs)
{
    QMutexLocker locker(&lock);
    Frame f;

    const float dt = lastFrameMs ? std::clamp((nowMs - lastFrameMs) / 1000.f, 0.f, 0.1f) : 0.f;
    lastFrameMs = nowMs;

    const bool want = wantVisible(nowMs);
    const int target = matchedLayout >= 0 && !matchedHidden ? matchedLayout : -1;

    // Switching layouts fades the old panels out before the new ones come in.
    float goal = want ? 1.f : 0.f;
    if (want && target != shownLayout && alpha > 0.02f) goal = 0.f;
    if (alpha <= 0.02f && want) shownLayout = target;

    if (alpha < goal) alpha = std::min(goal, alpha + dt * kFadeInPerSec);
    else alpha = std::max(goal, alpha - dt * kFadeOutPerSec);

    const bool cursorShown = cursorActive && (nowMs - cursorLastMs) < kCursorIdleMs;
    if (!cursorShown) cursorActive = false;
    const float cursorGoal = cursorShown && alpha > 0.3f ? 1.f : 0.f;
    cursorAlpha += (cursorGoal - cursorAlpha) * std::min(1.f, dt * 14.f);

    const bool anyPressed = pressed || (cursorShown && cursorPressed);
    const QPointF pointer = cursorShown ? cursorPos : hoverPt;
    const bool pointerInside = cursorShown || hoverInside;

    const float pressGoal = anyPressed ? 1.f : 0.f;
    pressAnim += (pressGoal - pressAnim) * std::min(1.f, dt * 25.f);

    if (alpha <= 0.001f) return f;

    const Layout& layout = activeLayout(shownLayout);
    const std::vector<QRectF> rects = placePanels(layout, winW, winH);
    const float e = easeOutCubic(alpha);
    f.visible = true;
    f.dim = layout.dim ? e : 0.f;

    for (size_t i = 0; i < rects.size(); i++)
    {
        // Small stagger so groups of buttons settle one after another.
        const float itemAlpha = easeOutCubic(std::clamp(alpha * 1.25f - (float)i * 0.06f, 0.f, 1.f));
        if (itemAlpha <= 0.f) continue;

        QRectF r = rects[i];
        const bool hovered = pointerInside && r.contains(pointer);
        const float scale = 0.95f + 0.05f * itemAlpha - (hovered ? 0.015f * pressAnim : 0.f);
        const QPointF c = r.center() + QPointF(0, (1.f - itemAlpha) * 18.f);
        r = QRectF(c.x() - r.width() * scale * 0.5, c.y() - r.height() * scale * 0.5,
                   r.width() * scale, r.height() * scale);

        DrawItem item;
        item.dst = r;
        item.src = layout.panels[i].src;
        item.radius = layout.panels[i].radius * (winH / 1080.f);
        item.alpha = itemAlpha;
        item.hover = hovered ? 1.f : 0.f;
        item.press = hovered ? pressAnim : 0.f;
        item.accent = layout.panels[i].accent;
        f.items.push_back(item);
    }

    if (cursorAlpha > 0.01f)
    {
        f.cursor = true;
        f.cursorPos = cursorPos;
        f.cursorAlpha = cursorAlpha * easeOutCubic(alpha);
        f.cursorPress = cursorPressed ? 1.f : 0.f;
    }
    return f;
}

void Overlay::stickInput(float ax, float ay, float dt, float winW, float winH, qint64 nowMs)
{
    QMutexLocker locker(&lock);
    const float mag = std::sqrt(ax * ax + ay * ay);
    if (mag < kStickDeadzone || alpha < 0.3f) return;

    if (!cursorActive || cursorPos.x() < 0)
    {
        // Start on the first panel so the cursor appears where it is useful.
        const Layout& layout = activeLayout(shownLayout);
        const std::vector<QRectF> rects = placePanels(layout, winW, winH);
        cursorPos = rects.empty() ? QPointF(winW * 0.5, winH * 0.5) : rects.front().center();
    }
    cursorActive = true;
    cursorLastMs = nowMs;
    hoverInside = false;

    // Response curve: precise near the centre, quick at full tilt.
    const float t = (mag - kStickDeadzone) / (1.f - kStickDeadzone);
    const float speed = winH * (0.25f + 1.35f * t * t); // logical px per second
    cursorPos += QPointF(ax / mag * speed * dt, ay / mag * speed * dt);
    cursorPos.setX(std::clamp(cursorPos.x(), 0.0, (double)winW));
    cursorPos.setY(std::clamp(cursorPos.y(), 0.0, (double)winH));
}

bool Overlay::cursorTarget(float winW, float winH, int& dsX, int& dsY)
{
    QMutexLocker locker(&lock);
    if (!cursorActive) return false;
    return hitTestLocked(cursorPos, winW, winH, dsX, dsY);
}

void Overlay::setCursorPressed(bool p)
{
    QMutexLocker locker(&lock);
    cursorPressed = p;
}

bool Overlay::hitTest(QPointF pt, float winW, float winH, int& dsX, int& dsY)
{
    QMutexLocker locker(&lock);
    return hitTestLocked(pt, winW, winH, dsX, dsY);
}

bool Overlay::hitTestLocked(QPointF pt, float winW, float winH, int& dsX, int& dsY)
{
    if (alpha < 0.5f) return false;
    const Layout& layout = activeLayout(shownLayout);
    const std::vector<QRectF> rects = placePanels(layout, winW, winH);
    // Later panels draw on top, so test them first.
    for (int i = (int)rects.size() - 1; i >= 0; i--)
    {
        const float bezel = std::clamp((float)std::min(rects[i].width(), rects[i].height()) * 0.035f, 3.f, 9.f);
        const QRectF r = rects[i].adjusted(bezel, bezel, -bezel, -bezel);
        if (!rects[i].contains(pt)) continue;
        const QRectF& s = layout.panels[i].src;
        const double u = (pt.x() - r.x()) / r.width();
        const double v = (pt.y() - r.y()) / r.height();
        // Taps on the bezel snap to the nearest edge of the image.
        dsX = std::clamp((int)std::floor(s.x() + std::clamp(u, 0.0, 0.999) * s.width()), 0, 255);
        dsY = std::clamp((int)std::floor(s.y() + std::clamp(v, 0.0, 0.999) * s.height()), 0, 191);
        return true;
    }
    return false;
}

void Overlay::setHover(QPointF pt, bool inside)
{
    QMutexLocker locker(&lock);
    if (inside && cursorActive && (pt - hoverPt).manhattanLength() < 3) return; // jitter
    hoverPt = pt;
    hoverInside = inside;
    if (inside) cursorActive = false; // the mouse takes over from the stick
}

void Overlay::setPressed(bool p)
{
    QMutexLocker locker(&lock);
    pressed = p;
}

void Overlay::toggleVisibility(qint64 nowMs)
{
    QMutexLocker locker(&lock);
    const bool visibleNow = alpha > 0.5f || wantVisible(nowMs);
    force = visibleNow ? Force::Hide : Force::Show;
}

void Overlay::teach(const QString& layoutId)
{
    QMutexLocker locker(&lock);
    if (!haveCurrent || findLayout(layoutId) < 0)
    {
        message = "Touch overlay: nothing to teach yet";
        return;
    }

    // Replace a near-identical screen instead of piling up duplicates.
    bool replaced = false;
    for (Signature& s : signatures)
    {
        if (distance(s.thumb, current) <= kMatchThreshold / 2)
        {
            s.layout = layoutId;
            replaced = true;
            break;
        }
    }
    if (!replaced && signatures.size() < 512)
        signatures.push_back(Signature{layoutId, current});

    saveSignatures();
    lastMatchedSig = -2;
    force = Force::None;
    snapshotRequested = true; // keep a picture of what was taught
    message = QString("Touch overlay: this screen now uses \"%1\"").arg(layouts[findLayout(layoutId)].label);
}

void Overlay::forgetAll()
{
    QMutexLocker locker(&lock);
    signatures.clear();
    saveSignatures();
    lastMatchedSig = -2;
    matchedLayout = -1;
    matchedHidden = false;
    message = "Touch overlay: forgot all taught screens";
}

void Overlay::requestSnapshot()
{
    QMutexLocker locker(&lock);
    snapshotRequested = true;
}

bool Overlay::wantsFullFrame()
{
    QMutexLocker locker(&lock);
    return snapshotRequested;
}

void Overlay::submitFullFrame(const uint32_t* bgra)
{
    QMutexLocker locker(&lock);
    snapshotRequested = false;
    if (directory.isEmpty()) return;

    QImage img(256, 192, QImage::Format_RGB32);
    for (int y = 0; y < 192; y++)
        std::copy(bgra + y * 256, bgra + (y + 1) * 256, reinterpret_cast<uint32_t*>(img.scanLine(y)));

    const QString name = QString("%1/snapshots/touchscreen-%2.png")
        .arg(directory, QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz"));
    if (img.save(name))
        message = "Touch overlay: saved " + QDir::toNativeSeparators(name);
    else
        message = "Touch overlay: could not save snapshot";
}

QString Overlay::lastMessage()
{
    QMutexLocker locker(&lock);
    QString m = message;
    message.clear();
    return m;
}

std::vector<std::pair<QString, QString>> Overlay::layoutChoices()
{
    QMutexLocker locker(&lock);
    std::vector<std::pair<QString, QString>> out;
    for (const Layout& l : layouts) out.emplace_back(l.id, l.label);
    return out;
}

QString Overlay::currentLayoutLabel()
{
    QMutexLocker locker(&lock);
    return activeLayout(matchedLayout).label;
}

} // namespace TouchOverlay
