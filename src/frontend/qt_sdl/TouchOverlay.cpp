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
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QSaveFile>

namespace TouchOverlay
{

namespace
{

// Screen matching works on brightness-normalised thumbnails, so a screen that
// is fading in or out still matches its taught picture.
constexpr float kMatchThreshold = 0.40f;   // mean |z| difference
constexpr float kDuplicateThreshold = 0.18f;
constexpr int kChangeThreshold = 5;        // mean raw luma difference, 0..255
constexpr qint64 kUntaughtLingerMs = 5000;
constexpr float kFadeInPerSec = 1.f / 0.20f;
constexpr float kFadeOutPerSec = 1.f / 0.14f;
constexpr float kMargin = 0.035f;          // window edge margin, fraction of height
constexpr float kStickDeadzone = 0.22f;
constexpr qint64 kCursorIdleMs = 4000;
constexpr qint64 kRippleMs = 420;
constexpr int kMaxSignatures = 512;
constexpr int kMaxLayouts = 64;
constexpr int kMaxPanels = 16;
constexpr qint64 kMaxFileSize = 4 * 1024 * 1024;
constexpr int kLayoutFileVersion = 2;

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

bool validAnchor(const QString& a)
{
    static const char* names[] = {"bottom", "bottom-left", "bottom-right", "left", "right",
                                  "top", "top-left", "top-right", "center"};
    for (const char* n : names)
        if (a == QLatin1String(n)) return true;
    return false;
}

Panel panelFromJson(const QJsonObject& o)
{
    Panel p;
    p.name = o["name"].toString().left(32);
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
    if (!validAnchor(p.anchor)) p.anchor = "bottom";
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

QString mirroredAnchor(const QString& a)
{
    QString m = a;
    if (m.endsWith("left")) m.replace("left", "right");
    else if (m.endsWith("right")) m.replace("right", "left");
    return m;
}

// Where a panel slides in from: off the edge it is anchored to.
QPointF entranceDirection(const QString& anchor)
{
    if (anchor.endsWith("right")) return QPointF(1, 0);
    if (anchor.endsWith("left")) return QPointF(-1, 0);
    if (anchor.startsWith("top")) return QPointF(0, -1);
    return QPointF(0, 1);
}

QString sanitizeKey(const QString& s)
{
    QString out;
    for (QChar c : s)
    {
        if ((c.isLetterOrNumber() && c.unicode() < 128) || c == '-' || c == '_')
            out += c;
    }
    return out.left(32);
}

} // namespace

Overlay::Overlay()
{
    loadDefaults();
}

void Overlay::loadDefaults()
{
    layouts.clear();

    // Generic card: the whole touchscreen, for any screen not taught yet.
    // Top-right keeps it off the text box and the player's HP box.
    {
        Layout l;
        l.id = "generic";
        l.label = "Generic card";
        l.panels.push_back(makePanel("screen", QRectF(0, 0, 256, 192), "top-right",
                                     0.f, 0.f, 0.36f, 20.f, QColor("#ffffff")));
        layouts.push_back(l);
    }

    // Battle commands, stacked in the right-hand widescreen band so the HP
    // boxes stay visible. Regions follow Black 2's battle touchscreen.
    {
        Layout l;
        l.id = "battle";
        l.label = "Battle: commands";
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

    // Move selection: four moves stacked, then cancel.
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

    // Battle bag and party pages: one large card where the commands were.
    {
        Layout l;
        l.id = "battle_full";
        l.label = "Battle: bag / party";
        l.panels.push_back(makePanel("screen", QRectF(0, 0, 256, 192), "right",
                                     0.f, 0.f, 0.50f, 22.f, QColor("#ffb86b")));
        layouts.push_back(l);
    }

    // Main menu: a tall card beside the action.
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

void Overlay::writeLayoutFile(const QString& path, const std::vector<Layout>& list)
{
    QJsonArray arr;
    for (const Layout& l : list)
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
    root["version"] = kLayoutFileVersion;
    root["note"] = "Reference copy of the built-in touch overlay layouts; rewritten on every start. "
                   "To change a layout, copy its entry into overlay_layouts.json (all games) or "
                   "layouts/<GAMECODE>.json (one game). src is a region of the 256x192 touchscreen "
                   "in DS pixels; dx, dy and height are fractions of the window height.";
    root["layouts"] = arr;

    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly))
    {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
        f.commit();
    }
}

void Overlay::loadLayoutFile(const QString& path)
{
    QFile f(path);
    if (!f.exists()) return;
    if (!f.open(QIODevice::ReadOnly) || f.size() > kMaxFileSize)
    {
        message = "Touch overlay: cannot read " + QFileInfo(path).fileName();
        return;
    }

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
    {
        message = QString("Touch overlay: %1 has an error at offset %2 (%3); using defaults")
            .arg(QFileInfo(path).fileName()).arg(err.offset).arg(err.errorString());
        return;
    }

    const QJsonArray arr = doc.object()["layouts"].toArray();
    for (const QJsonValue& v : arr)
    {
        const QJsonObject o = v.toObject();
        Layout l;
        l.id = sanitizeKey(o["id"].toString());
        if (l.id.isEmpty()) continue;
        l.label = o["label"].toString(l.id).left(48);
        l.hidden = o["hidden"].toBool(false);
        l.dim = o["dim"].toBool(false);
        const QJsonArray panels = o["panels"].toArray();
        for (int i = 0; i < panels.size() && i < kMaxPanels; i++)
            l.panels.push_back(panelFromJson(panels[i].toObject()));
        if (l.panels.empty() && !l.hidden) continue;

        const int existing = findLayout(l.id);
        if (existing >= 0) layouts[existing] = l;
        else if ((int)layouts.size() < kMaxLayouts) layouts.push_back(l);
    }
}

void Overlay::setDirectory(const QString& dir)
{
    QMutexLocker locker(&lock);
    directory = dir;
    QDir().mkpath(directory);
    QDir().mkpath(directory + "/snapshots");
    QDir().mkpath(directory + "/screens");
    QDir().mkpath(directory + "/layouts");
    loadFiles();
}

void Overlay::loadFiles()
{
    loadDefaults();
    if (directory.isEmpty()) return;

    // The defaults file is only a reference, so updated defaults never fight
    // with user edits.
    writeLayoutFile(directory + "/overlay_layouts.defaults.json", layouts);
    loadLayoutFile(directory + "/overlay_layouts.json");
    if (!gameCode.isEmpty())
        loadLayoutFile(directory + "/layouts/" + gameCode + ".json");

    loadSignatures();
}

QString Overlay::signaturePath() const
{
    if (directory.isEmpty()) return QString();
    const QString key = gameKey.isEmpty() ? QString("no-game") : gameKey;
    return directory + "/screens/" + key + ".json";
}

void Overlay::loadSignatures()
{
    signatures.clear();
    lastMatchedSig = -2;
    QFile sf(signaturePath());
    if (!sf.exists()) return;
    if (!sf.open(QIODevice::ReadOnly) || sf.size() > kMaxFileSize) return;

    const QJsonArray arr = QJsonDocument::fromJson(sf.readAll()).object()["screens"].toArray();
    for (const QJsonValue& v : arr)
    {
        const QJsonObject o = v.toObject();
        const QByteArray bytes = QByteArray::fromBase64(o["thumb"].toString().toLatin1());
        if (bytes.size() != kThumbSize) continue;
        Signature s;
        s.layout = sanitizeKey(o["layout"].toString());
        if (findLayout(s.layout) < 0) continue; // layout no longer exists
        std::copy(bytes.begin(), bytes.end(), s.thumb.begin());
        s.norm = normalize(s.thumb);
        signatures.push_back(s);
        if ((int)signatures.size() >= kMaxSignatures) break;
    }
}

void Overlay::saveSignatures()
{
    const QString path = signaturePath();
    if (path.isEmpty()) return;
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
    root["game"] = gameKey;
    root["screens"] = arr;
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly))
    {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
        if (!f.commit()) message = "Touch overlay: could not save taught screens";
    }
}

void Overlay::setOptions(const Options& o)
{
    QMutexLocker locker(&lock);
    options.scale = std::clamp(o.scale, 0.5f, 2.f);
    options.mirror = o.mirror;
}

void Overlay::setGame(const QString& key, const QString& code)
{
    QMutexLocker locker(&lock);
    const QString k = sanitizeKey(key), c = sanitizeKey(code);
    if (k == gameKey && c == gameCode) return;
    gameKey = k;
    gameCode = c;
    loadFiles();
    haveCurrent = false;
    currentBlank = false;
    matchedLayout = -1;
    matchedHidden = false;
    force = Force::None;
    shownLayout = -1;
    alpha = 0.f;
    touchEpoch++;
}

QString Overlay::game()
{
    QMutexLocker locker(&lock);
    return gameKey;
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

Normalized Overlay::normalize(const Thumb& t)
{
    float mean = 0.f;
    for (uint8_t v : t) mean += v;
    mean /= kThumbSize;
    float var = 0.f;
    for (uint8_t v : t) var += (v - mean) * (v - mean);
    const float sd = std::sqrt(var / kThumbSize);
    // Near-uniform screens keep their small variations instead of blowing
    // them up into noise.
    const float scale = 1.f / std::max(sd, 8.f);
    Normalized n;
    for (int i = 0; i < kThumbSize; i++)
        n[i] = std::clamp((t[i] - mean) * scale, -3.f, 3.f);
    return n;
}

float Overlay::distance(const Normalized& a, const Normalized& b)
{
    float sum = 0.f;
    for (int i = 0; i < kThumbSize; i++) sum += std::fabs(a[i] - b[i]);
    return sum / kThumbSize;
}

void Overlay::rematch()
{
    if (!haveCurrent) return;
    if (currentBlank)
    {
        matchedLayout = -1;
        matchedHidden = true;
        return;
    }

    int best = -1;
    float bestDist = 1e9f;
    for (size_t i = 0; i < signatures.size(); i++)
    {
        const float d = distance(currentNorm, signatures[i].norm);
        if (d < bestDist) { bestDist = d; best = (int)i; }
    }

    const int sig = (best >= 0 && bestDist <= kMatchThreshold) ? best : -1;
    const QString sigLayout = sig >= 0 ? signatures[sig].layout : QString();
    const QString lastLayout = (lastMatchedSig >= 0 && lastMatchedSig < (int)signatures.size())
        ? signatures[lastMatchedSig].layout : QString();
    // A different kind of screen cancels a manual show/hide; another example
    // of the same kind does not.
    if (sig != lastMatchedSig && (sigLayout != lastLayout || sig < 0 || lastMatchedSig < 0))
        force = Force::None;
    lastMatchedSig = sig;

    if (sig >= 0)
    {
        matchedLayout = findLayout(sigLayout);
        matchedHidden = matchedLayout >= 0 && layouts[matchedLayout].hidden;
    }
    else
    {
        matchedLayout = -1;
        matchedHidden = false;
    }
}

void Overlay::submitThumbnail(const uint32_t* bgra, qint64 nowMs)
{
    QMutexLocker locker(&lock);

    Thumb t;
    int total = 0, minV = 255, maxV = 0;
    for (int i = 0; i < kThumbSize; i++)
    {
        const uint32_t px = bgra[i];
        const int b = px & 0xFF, g = (px >> 8) & 0xFF, r = (px >> 16) & 0xFF;
        t[i] = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
        total += t[i];
        minV = std::min(minV, (int)t[i]);
        maxV = std::max(maxV, (int)t[i]);
    }

    if (!haveCurrent)
    {
        lastChangeMs = nowMs; // first sighting counts as a change
    }
    else
    {
        int diff = 0;
        for (int i = 0; i < kThumbSize; i++) diff += std::abs((int)t[i] - (int)current[i]);
        if (diff / kThumbSize > kChangeThreshold) lastChangeMs = nowMs;
    }

    current = t;
    currentNorm = normalize(t);
    haveCurrent = true;
    // Black or flat screens (fades, flashes, loading) never get a panel.
    currentBlank = total / kThumbSize < 6 || maxV - minV < 6;
    rematch();
}

bool Overlay::wantVisible(qint64 nowMs) const
{
    if (force == Force::Show) return true;
    if (force == Force::Hide) return false;
    if (!haveCurrent || currentBlank) return false;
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
        float h = p.height * winH * options.scale;
        float w = h * (float)(p.src.width() / p.src.height());
        const float maxW = std::max(1.f, winW - 2 * m), maxH = std::max(1.f, winH - 2 * m);
        if (w > maxW) { w = maxW; h = w * (float)(p.src.height() / p.src.width()); }
        if (h > maxH) { h = maxH; w = h * (float)(p.src.width() / p.src.height()); }

        const QString a = options.mirror ? mirroredAnchor(p.anchor) : p.anchor;
        float x, y;
        if (a.endsWith("left")) x = m;
        else if (a.endsWith("right")) x = winW - m - w;
        else x = (winW - w) * 0.5f;

        if (a.startsWith("top")) y = m;
        else if (a.startsWith("bottom")) y = winH - m - h;
        else y = (winH - h) * 0.5f;

        // Offsets grow with the panel size so stacks stay evenly spaced.
        x += (options.mirror ? -p.dx : p.dx) * winH * options.scale;
        y += p.dy * winH * options.scale;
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
    if (winW < 2 || winH < 2) return f;

    const float dt = lastFrameMs ? std::clamp((nowMs - lastFrameMs) / 1000.f, 0.f, 0.1f) : 0.f;
    lastFrameMs = nowMs;

    const bool want = wantVisible(nowMs);
    const int target = matchedLayout >= 0 && !matchedHidden ? matchedLayout : -1;

    // Switching layouts fades the old panels out before the new ones come in.
    float goal = want ? 1.f : 0.f;
    if (want && target != shownLayout && alpha > 0.02f) goal = 0.f;
    if (alpha <= 0.02f && want && shownLayout != target)
    {
        shownLayout = target;
        touchEpoch++;
    }

    if (alpha < goal) alpha = std::min(goal, alpha + dt * kFadeInPerSec);
    else alpha = std::max(goal, alpha - dt * kFadeOutPerSec);

    // Panels that are going away can no longer hold a touch.
    if (alpha < 0.5f && goal == 0.f)
    {
        if (epochArmed) { touchEpoch++; epochArmed = false; }
    }
    else if (alpha >= 0.5f)
    {
        epochArmed = true;
    }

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

    const float rippleT = (nowMs - rippleMs) / (float)kRippleMs;
    const float slide = winH * 0.035f;

    for (size_t i = 0; i < rects.size(); i++)
    {
        // Small stagger so groups of buttons settle one after another.
        const float itemAlpha = easeOutCubic(std::clamp(alpha * 1.3f - (float)i * 0.06f, 0.f, 1.f));
        if (itemAlpha <= 0.f) continue;

        QRectF r = rects[i];
        const bool hovered = pointerInside && r.contains(pointer);
        const float scale = 0.94f + 0.06f * itemAlpha
                          + (hovered ? 0.012f * (1.f - pressAnim) - 0.02f * pressAnim : 0.f);
        const QString anchor = options.mirror ? mirroredAnchor(layout.panels[i].anchor)
                                              : layout.panels[i].anchor;
        const QPointF c = r.center() + entranceDirection(anchor) * ((1.f - itemAlpha) * slide);
        r = QRectF(c.x() - r.width() * scale * 0.5, c.y() - r.height() * scale * 0.5,
                   r.width() * scale, r.height() * scale);

        DrawItem item;
        item.dst = r;
        item.src = layout.panels[i].src;
        item.radius = layout.panels[i].radius * (winH / 1080.f) * options.scale;
        item.alpha = itemAlpha;
        item.hover = hovered ? 1.f : 0.f;
        item.press = hovered ? pressAnim : 0.f;
        item.accent = layout.panels[i].accent;
        item.rippleT = -1.f;
        if (rippleT >= 0.f && rippleT < 1.f && rects[i].contains(ripplePt))
        {
            item.ripple = ripplePt;
            item.rippleT = rippleT;
        }
        f.items.push_back(item);
    }

    if (cursorAlpha > 0.01f)
    {
        f.cursor = true;
        f.cursorPos = cursorPos;
        f.cursorAlpha = cursorAlpha * e;
        f.cursorPress = cursorPressed ? 1.f : 0.f;
    }
    return f;
}

int Overlay::epoch()
{
    QMutexLocker locker(&lock);
    return touchEpoch;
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
        if (!rects[i].contains(pt)) continue;
        // The image sits inside the bezel; taps on the bezel snap to the image edge.
        const float bezel = std::clamp((float)std::min(rects[i].width(), rects[i].height()) * 0.035f, 3.f, 9.f);
        const QRectF r = rects[i].adjusted(bezel, bezel, -bezel, -bezel);
        const QRectF& s = layout.panels[i].src;
        const double u = std::clamp((pt.x() - r.x()) / std::max(1.0, r.width()), 0.0, 0.999);
        const double v = std::clamp((pt.y() - r.y()) / std::max(1.0, r.height()), 0.0, 0.999);
        dsX = std::clamp((int)std::floor(s.x() + u * s.width()), 0, 255);
        dsY = std::clamp((int)std::floor(s.y() + v * s.height()), 0, 191);
        return true;
    }
    return false;
}

void Overlay::setHover(QPointF pt, bool inside)
{
    QMutexLocker locker(&lock);
    if (inside && cursorActive && (pt - hoverPt).manhattanLength() < 3) return; // mouse jitter
    hoverPt = pt;
    hoverInside = inside;
    if (inside) cursorActive = false; // the mouse takes over from the stick
}

void Overlay::setPressed(bool p, QPointF pt, qint64 nowMs)
{
    QMutexLocker locker(&lock);
    if (p && !pressed)
    {
        ripplePt = pt;
        rippleMs = nowMs;
    }
    pressed = p;
}

void Overlay::stickInput(float ax, float ay, float dt, float winW, float winH, qint64 nowMs)
{
    QMutexLocker locker(&lock);
    if (!std::isfinite(ax) || !std::isfinite(ay) || winW < 2 || winH < 2) return;
    const float mag = std::sqrt(ax * ax + ay * ay);
    if (mag < kStickDeadzone || alpha < 0.3f) return;

    if (!cursorActive || cursorPos.x() < 0 || cursorPos.x() > winW || cursorPos.y() > winH)
    {
        // Start on the first panel so the cursor appears where it is useful.
        const std::vector<QRectF> rects = placePanels(activeLayout(shownLayout), winW, winH);
        cursorPos = rects.empty() ? QPointF(winW * 0.5, winH * 0.5) : rects.front().center();
    }
    cursorActive = true;
    cursorLastMs = nowMs;
    hoverInside = false;

    // Response curve: precise near the centre, quick at full tilt.
    const float t = std::min(1.f, (mag - kStickDeadzone) / (1.f - kStickDeadzone));
    const float speed = winH * (0.25f + 1.35f * t * t); // logical px per second
    cursorPos += QPointF(ax / mag, ay / mag) * (speed * dt);
    cursorPos.setX(std::clamp(cursorPos.x(), 0.0, (double)winW));
    cursorPos.setY(std::clamp(cursorPos.y(), 0.0, (double)winH));
}

bool Overlay::cursorTarget(float winW, float winH, int& dsX, int& dsY)
{
    QMutexLocker locker(&lock);
    if (!cursorActive) return false;
    return hitTestLocked(cursorPos, winW, winH, dsX, dsY);
}

void Overlay::setCursorPressed(bool p, qint64 nowMs)
{
    QMutexLocker locker(&lock);
    if (p && !cursorPressed && cursorActive)
    {
        ripplePt = cursorPos;
        rippleMs = nowMs;
        cursorLastMs = nowMs; // pressing keeps the cursor awake
    }
    cursorPressed = p;
}

void Overlay::toggleVisibility(qint64 nowMs)
{
    QMutexLocker locker(&lock);
    const bool visibleNow = force == Force::Show || (force == Force::None && wantVisible(nowMs));
    force = visibleNow ? Force::Hide : Force::Show;
}

void Overlay::teach(const QString& layoutId)
{
    QMutexLocker locker(&lock);
    const int layout = findLayout(layoutId);
    if (layout < 0)
    {
        message = "Touch overlay: unknown layout";
        return;
    }
    if (!haveCurrent || currentBlank)
    {
        message = "Touch overlay: the touchscreen is blank; teach it while the screen is showing";
        return;
    }

    // Replace a near-identical screen instead of piling up duplicates.
    bool replaced = false;
    for (Signature& s : signatures)
    {
        if (distance(s.norm, currentNorm) <= kDuplicateThreshold)
        {
            s.layout = layoutId;
            replaced = true;
            break;
        }
    }
    if (!replaced)
    {
        if ((int)signatures.size() >= kMaxSignatures) signatures.erase(signatures.begin());
        signatures.push_back(Signature{layoutId, current, currentNorm});
    }

    saveSignatures();
    lastMatchedSig = -2;
    force = Force::None;
    rematch();
    snapshotRequested = true; // keep a picture of what was taught
    message = QString("Touch overlay: this screen now uses \"%1\"").arg(layouts[layout].label);
}

void Overlay::forgetAll()
{
    QMutexLocker locker(&lock);
    signatures.clear();
    saveSignatures();
    lastMatchedSig = -2;
    matchedLayout = -1;
    matchedHidden = false;
    force = Force::None;
    message = "Touch overlay: forgot all taught screens for this game";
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

    const QString prefix = gameKey.isEmpty() ? QString("touchscreen") : gameKey;
    const QString name = QString("%1/snapshots/%2-%3.png")
        .arg(directory, prefix, QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz"));
    if (img.save(name))
    {
        if (message.isEmpty()) message = "Touch overlay: saved " + QDir::toNativeSeparators(name);
    }
    else
    {
        message = "Touch overlay: could not save snapshot";
    }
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
    if (matchedHidden) return "Hidden";
    return activeLayout(matchedLayout).label;
}

} // namespace TouchOverlay
