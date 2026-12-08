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
// is fading in or out still matches its remembered picture.
constexpr float kMatchThreshold = 0.40f;   // mean |z| difference
constexpr float kDuplicateThreshold = 0.18f;
constexpr float kFadeInPerSec = 1.f / 0.16f;
constexpr float kFadeOutPerSec = 1.f / 0.12f;
constexpr float kMargin = 0.03f;           // window edge margin, fraction of height
constexpr float kStickDeadzone = 0.22f;
constexpr qint64 kCursorIdleMs = 4000;
constexpr qint64 kRippleMs = 380;
constexpr int kMaxSignatures = 512;
constexpr int kMaxAutomatic = 6;
constexpr int kMaxLayouts = 64;
constexpr int kMaxPanels = 16;
constexpr qint64 kMaxFileSize = 4 * 1024 * 1024;
constexpr int kLayoutFileVersion = 3;
constexpr int kBlankFrames = 2;            // thumbnails in a row before a blank screen hides the panel

// Walking: a direction held for kHoldStart counts; once both axes have
// kWalkNeeded seconds on the same screen, that screen is the exploration screen.
constexpr float kHoldStart = 0.5f;
constexpr float kWalkNeeded = 2.0f;

const char* kDefaultStyle = "panel";

bool validAnchor(const QString& a)
{
    static const char* names[] = {"bottom", "bottom-left", "bottom-right", "left", "right",
                                  "top", "top-left", "top-right", "center"};
    for (const char* n : names)
        if (a == QLatin1String(n)) return true;
    return false;
}

QRectF srcFromJson(const QJsonValue& v)
{
    const QJsonArray s = v.toArray();
    if (s.size() != 4) return QRectF(0, 0, 256, 192);
    // Clamp to the 256x192 touchscreen; file contents are untrusted.
    const double x = std::clamp(s[0].toDouble(), 0.0, 255.0);
    const double y = std::clamp(s[1].toDouble(), 0.0, 191.0);
    const double w = std::clamp(s[2].toDouble(), 1.0, 256.0 - x);
    const double h = std::clamp(s[3].toDouble(), 1.0, 192.0 - y);
    return QRectF(x, y, w, h);
}

Panel makePanel(const char* name, QRectF src)
{
    Panel p;
    p.name = name;
    p.src = src;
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

// Where a column slides in from: off the edge it is anchored to.
QPointF entranceDirection(const QString& anchor)
{
    if (anchor.endsWith("right")) return QPointF(1, 0);
    if (anchor.endsWith("left")) return QPointF(-1, 0);
    if (anchor.startsWith("top")) return QPointF(0, -1);
    if (anchor.startsWith("bottom")) return QPointF(0, 1);
    return QPointF(0, 0.6);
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

// Styles from earlier versions map onto the current set.
QString currentStyleName(const QString& id)
{
    if (id == "generic" || id == "menu" || id == "pokedex" || id == "battle_full") return "panel";
    if (id == "keyboard") return "center";
    return id;
}

} // namespace

Overlay::Overlay()
{
    loadDefaults();
}

void Overlay::loadDefaults()
{
    layouts.clear();

    // The whole touchscreen beside the action. The default for every screen.
    {
        Layout l;
        l.id = "panel";
        l.label = "Side panel";
        l.anchor = "right";
        l.size = 0.36f;
        l.panels.push_back(makePanel("screen", QRectF(0, 0, 256, 192)));
        layouts.push_back(l);
    }
    {
        Layout l;
        l.id = "corner";
        l.label = "Small corner";
        l.anchor = "bottom-right";
        l.size = 0.26f;
        l.panels.push_back(makePanel("screen", QRectF(0, 0, 256, 192)));
        layouts.push_back(l);
    }

    // Battle commands as separate buttons, stacked in the widescreen side band
    // so the HP boxes stay visible. Regions follow Black 2's battle touchscreen.
    {
        Layout l;
        l.id = "battle";
        l.label = "Battle buttons";
        l.anchor = "right";
        l.size = 0.27f;
        l.panels.push_back(makePanel("fight", QRectF(40, 26, 176, 104)));
        l.panels.push_back(makePanel("pokemon", QRectF(170, 146, 82, 44)));
        l.panels.push_back(makePanel("bag", QRectF(4, 146, 82, 44)));
        l.panels.push_back(makePanel("run", QRectF(94, 152, 68, 38)));
        layouts.push_back(l);
    }
    {
        Layout l;
        l.id = "battle_moves";
        l.label = "Move buttons";
        l.anchor = "right";
        l.size = 0.27f;
        l.gap = 0.008f;
        l.panels.push_back(makePanel("move1", QRectF(2, 22, 124, 56)));
        l.panels.push_back(makePanel("move2", QRectF(130, 22, 124, 56)));
        l.panels.push_back(makePanel("move3", QRectF(2, 82, 124, 56)));
        l.panels.push_back(makePanel("move4", QRectF(130, 82, 124, 56)));
        l.panels.push_back(makePanel("cancel", QRectF(88, 150, 80, 40)));
        layouts.push_back(l);
    }

    // Naming screens and anything that needs room: large and centred, with
    // the game dimmed behind.
    {
        Layout l;
        l.id = "center";
        l.label = "Large, centred";
        l.anchor = "center";
        l.size = 0.60f;
        l.dim = true;
        l.radius = 14.f;
        l.panels.push_back(makePanel("screen", QRectF(0, 0, 256, 192)));
        layouts.push_back(l);
    }

    {
        Layout l;
        l.id = "hide";
        l.label = "Hidden";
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
        o["anchor"] = l.anchor;
        // Three decimals keep the file easy to read and edit by hand.
        const auto tidy = [](float v) { return std::round((double)v * 1000.0) / 1000.0; };
        o["dx"] = tidy(l.dx);
        o["dy"] = tidy(l.dy);
        o["size"] = tidy(l.size);
        o["gap"] = tidy(l.gap);
        o["radius"] = tidy(l.radius);
        QJsonArray panels;
        for (const Panel& p : l.panels)
        {
            QJsonObject po;
            po["name"] = p.name;
            po["src"] = QJsonArray{p.src.x(), p.src.y(), p.src.width(), p.src.height()};
            panels.append(po);
        }
        o["panels"] = panels;
        arr.append(o);
    }
    QJsonObject root;
    root["version"] = kLayoutFileVersion;
    root["note"] = "Reference copy of the built-in touch screen styles; rewritten on every start. "
                   "To change one, copy its entry into overlay_layouts.json (all games) or "
                   "layouts/<GAMECODE>.json (one game). Each panel's src is a region of the 256x192 "
                   "touchscreen in DS pixels. The panels are drawn as one column at 'anchor'; size is "
                   "the touchscreen's height as a fraction of the window height; dx, dy and gap are "
                   "fractions of the window height.";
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
        message = "Touch screen: cannot read " + QFileInfo(path).fileName();
        return;
    }

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
    {
        message = QString("Touch screen: %1 has an error at offset %2 (%3); using defaults")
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
        const QJsonObject first = panels.isEmpty() ? QJsonObject() : panels[0].toObject();
        for (int i = 0; i < panels.size() && i < kMaxPanels; i++)
        {
            const QJsonObject po = panels[i].toObject();
            Panel p;
            p.name = po["name"].toString().left(32);
            p.src = srcFromJson(po["src"]);
            l.panels.push_back(p);
        }
        if (l.panels.empty() && !l.hidden) continue;

        // Files written for earlier versions placed each panel on its own;
        // the first panel's values stand in for the column.
        l.anchor = o["anchor"].toString(first["anchor"].toString("right"));
        if (!validAnchor(l.anchor)) l.anchor = "right";
        l.dx = std::clamp((float)o["dx"].toDouble(0.0), -2.f, 2.f);
        l.dy = std::clamp((float)o["dy"].toDouble(0.0), -2.f, 2.f);
        double size = o["size"].toDouble(0.0);
        if (size <= 0.0 && !l.panels.empty() && first.contains("height"))
            size = first["height"].toDouble(0.3) * 192.0 / l.panels[0].src.height();
        l.size = std::clamp((float)(size > 0.0 ? size : 0.36), 0.08f, 1.f);
        l.gap = std::clamp((float)o["gap"].toDouble(0.012), 0.f, 0.2f);
        l.radius = std::clamp((float)o["radius"].toDouble(10.0), 0.f, 64.f);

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
        s.layout = currentStyleName(sanitizeKey(o["layout"].toString()));
        if (findLayout(s.layout) < 0) continue; // style no longer exists
        s.automatic = o["auto"].toBool(false);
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
        if (s.automatic) o["auto"] = true;
        o["thumb"] = QString::fromLatin1(
            QByteArray(reinterpret_cast<const char*>(s.thumb.data()), (int)s.thumb.size()).toBase64());
        arr.append(o);
    }
    QJsonObject root;
    root["version"] = 2;
    root["game"] = gameKey;
    root["screens"] = arr;
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly))
    {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
        if (!f.commit()) message = "Touch screen: could not save remembered screens";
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
    haveCandidate = false;
    holdH = holdV = walkedH = walkedV = 0.f;
    matchedLayout = -1;
    matchedHidden = false;
    lastExploring = true;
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

int Overlay::defaultLayout() const
{
    const int l = findLayout(kDefaultStyle);
    return l >= 0 ? l : 0;
}

const Layout& Overlay::activeLayout(int index) const
{
    if (index >= 0 && index < (int)layouts.size()) return layouts[index];
    return layouts[defaultLayout()];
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
    lastExploring = matchedHidden;
}

void Overlay::submitThumbnail(const uint32_t* bgra, qint64 nowMs)
{
    Q_UNUSED(nowMs);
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

    // Black or flat screens (fades, flashes, loading) never get a panel. One
    // blank thumbnail is ignored, so a single flash frame does not make the
    // panel blink.
    const bool blankNow = total / kThumbSize < 6 || maxV - minV < 6;
    static_assert(kBlankFrames >= 1);
    if (blankNow)
    {
        if (blankRun < kBlankFrames) blankRun++;
        if (blankRun < kBlankFrames && haveCurrent) return; // keep the last real screen
    }
    else
    {
        blankRun = 0;
    }

    current = t;
    currentNorm = normalize(t);
    haveCurrent = true;
    currentBlank = blankNow;
    rematch();
}

void Overlay::noteMovement(bool horizontal, bool vertical, float dt)
{
    QMutexLocker locker(&lock);
    if (!haveCurrent || currentBlank || lastMatchedSig >= 0 || dt <= 0.f)
    {
        // Known screens need no learning; blank screens teach nothing.
        holdH = holdV = 0.f;
        if (lastMatchedSig >= 0) { walkedH = walkedV = 0.f; haveCandidate = false; }
        return;
    }

    if (!haveCandidate || distance(currentNorm, candidateNorm) > kMatchThreshold)
    {
        candidate = current;
        candidateNorm = currentNorm;
        haveCandidate = true;
        walkedH = walkedV = 0.f;
    }

    dt = std::min(dt, 0.1f);
    holdH = horizontal ? holdH + dt : 0.f;
    holdV = vertical ? holdV + dt : 0.f;
    if (holdH > kHoldStart) walkedH += dt;
    if (holdV > kHoldStart) walkedV += dt;

    if (walkedH < kWalkNeeded || walkedV < kWalkNeeded) return;

    const int automatic = (int)std::count_if(signatures.begin(), signatures.end(),
        [](const Signature& s) { return s.automatic; });
    walkedH = walkedV = 0.f;
    haveCandidate = false;
    if (automatic >= kMaxAutomatic || findLayout("hide") < 0) return;

    remember("hide", candidate, candidateNorm, true);
    saveSignatures();
    lastMatchedSig = -2;
    rematch();
    message = "Touch screen hidden while you explore (right-click the game to change)";
}

bool Overlay::wantVisible() const
{
    if (force == Force::Show) return true;
    if (force == Force::Hide) return false;
    if (!haveCurrent || currentBlank) return false;
    return !matchedHidden;
}

Overlay::Placement Overlay::place(const Layout& layout, float winW, float winH) const
{
    Placement out;
    out.anchor = options.mirror ? mirroredAnchor(layout.anchor) : layout.anchor;
    out.radius = layout.radius * (winH / 1080.f);
    if (layout.panels.empty()) return out;

    const float m = std::round(kMargin * winH);
    const float gap = std::round(layout.gap * winH);
    const float maxW = std::max(1.f, winW - 2 * m), maxH = std::max(1.f, winH - 2 * m);

    // One pixel scale for the whole column, snapped to half steps so the
    // touchscreen's pixels stay even.
    float scale = layout.size * options.scale * winH / 192.f;
    scale = std::max(1.f, std::round(scale * 2.f) / 2.f);

    float colW = 0.f, total = 0.f;
    auto measure = [&](float s) {
        colW = 0.f;
        total = gap * (float)(layout.panels.size() - 1);
        for (const Panel& p : layout.panels)
        {
            colW = std::max(colW, (float)p.src.width() * s);
            total += (float)p.src.height() * s;
        }
    };
    measure(scale);
    while ((colW > maxW || total > maxH) && scale > 1.f)
    {
        scale -= 0.5f;
        measure(scale);
    }
    if (colW > maxW || total > maxH)
    {
        // Smaller than 1:1 only when the window leaves no other choice.
        scale *= std::min(maxW / colW, maxH / total);
        measure(scale);
    }

    const QString& a = out.anchor;
    float x0, y0;
    if (a.endsWith("left")) x0 = m;
    else if (a.endsWith("right")) x0 = winW - m - colW;
    else x0 = (winW - colW) * 0.5f;

    if (a.startsWith("top")) y0 = m;
    else if (a.startsWith("bottom")) y0 = winH - m - total;
    else y0 = (winH - total) * 0.5f;

    x0 += (options.mirror ? -layout.dx : layout.dx) * winH;
    y0 += layout.dy * winH;
    x0 = std::round(std::clamp(x0, 0.f, std::max(0.f, winW - colW)));
    y0 = std::round(std::clamp(y0, 0.f, std::max(0.f, winH - total)));

    float y = y0;
    for (const Panel& p : layout.panels)
    {
        const float w = (float)p.src.width() * scale, h = (float)p.src.height() * scale;
        out.rects.emplace_back(std::round(x0 + (colW - w) * 0.5f), std::round(y), w, h);
        y += h + gap;
    }
    out.bounds = QRectF(x0, y0, colW, total);
    return out;
}

Frame Overlay::frame(float winW, float winH, qint64 nowMs)
{
    QMutexLocker locker(&lock);
    Frame f;
    if (winW < 2 || winH < 2) return f;

    const float dt = lastFrameMs ? std::clamp((nowMs - lastFrameMs) / 1000.f, 0.f, 0.1f) : 0.f;
    lastFrameMs = nowMs;

    const bool want = wantVisible();
    const int target = matchedLayout >= 0 && !matchedHidden ? matchedLayout : -1;

    // Switching styles fades the old panels out before the new ones come in.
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
    const Placement placement = place(layout, winW, winH);
    const float e = easeOutCubic(alpha);
    f.visible = !placement.rects.empty();
    f.dim = layout.dim ? e : 0.f;

    const float unit = winH / 1080.f;
    const QPointF slide = entranceDirection(placement.anchor) * ((1.f - e) * winH * 0.03f);
    if (!layout.dim)
    {
        const float grow = 16.f * unit;
        f.backdrop = placement.bounds.adjusted(-grow, -grow, grow, grow).translated(slide);
        f.backdropAlpha = e;
        f.backdropRadius = placement.radius + grow;
    }

    const float rippleT = (nowMs - rippleMs) / (float)kRippleMs;
    for (size_t i = 0; i < placement.rects.size(); i++)
    {
        QRectF r = placement.rects[i];
        const bool hovered = pointerInside && r.contains(pointer);
        // A held button sinks slightly; nothing else changes size, so the
        // pixels stay on their grid.
        const float scale = 1.f - (hovered ? 0.02f * pressAnim : 0.f);
        const QPointF c = r.center() + slide;
        r = QRectF(c.x() - r.width() * scale * 0.5, c.y() - r.height() * scale * 0.5,
                   r.width() * scale, r.height() * scale);

        DrawItem item;
        item.dst = r;
        item.src = layout.panels[i].src;
        item.radius = placement.radius;
        item.alpha = e;
        item.hover = hovered ? 1.f : 0.f;
        item.press = hovered ? pressAnim : 0.f;
        item.rippleT = -1.f;
        if (rippleT >= 0.f && rippleT < 1.f && placement.rects[i].contains(ripplePt))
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

bool Overlay::exploring()
{
    QMutexLocker locker(&lock);
    const bool knowsHidden = std::any_of(signatures.begin(), signatures.end(),
        [this](const Signature& s) {
            const int l = findLayout(s.layout);
            return l >= 0 && layouts[l].hidden;
        });
    if (!knowsHidden) return true;
    // Blank screens leave lastExploring alone, so a fade or flash keeps
    // whatever was true before it.
    return lastExploring;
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
    const Placement placement = place(layout, winW, winH);
    // Later panels draw on top, so test them first.
    for (int i = (int)placement.rects.size() - 1; i >= 0; i--)
    {
        const QRectF& r = placement.rects[i];
        if (!r.contains(pt)) continue;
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
        const Placement placement = place(activeLayout(shownLayout), winW, winH);
        cursorPos = placement.rects.empty() ? QPointF(winW * 0.5, winH * 0.5)
                                            : placement.rects.front().center();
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
    Q_UNUSED(nowMs);
    QMutexLocker locker(&lock);
    const bool visibleNow = force == Force::Show || (force == Force::None && wantVisible());
    force = visibleNow ? Force::Hide : Force::Show;
}

void Overlay::remember(const QString& layoutId, const Thumb& thumb, const Normalized& norm, bool automatic)
{
    // Replace a near-identical screen instead of piling up duplicates.
    for (Signature& s : signatures)
    {
        if (distance(s.norm, norm) <= kDuplicateThreshold)
        {
            s.layout = layoutId;
            s.automatic = automatic;
            return;
        }
    }
    if ((int)signatures.size() >= kMaxSignatures) signatures.erase(signatures.begin());
    signatures.push_back(Signature{layoutId, thumb, norm, automatic});
}

void Overlay::setStyle(const QString& layoutId)
{
    QMutexLocker locker(&lock);
    const int layout = findLayout(layoutId);
    if (layout < 0)
    {
        message = "Touch screen: unknown style";
        return;
    }
    if (!haveCurrent || currentBlank)
    {
        message = "Touch screen: nothing is showing on it right now";
        return;
    }

    remember(layoutId, current, currentNorm, false);
    saveSignatures();
    lastMatchedSig = -2;
    force = Force::None;
    haveCandidate = false;
    walkedH = walkedV = 0.f;
    rematch();
    snapshotRequested = true; // keep a picture of the screen for layout tuning
    message = QString("Touch screen on this screen: %1").arg(layouts[layout].label);
}

void Overlay::cycleStyle()
{
    QString next;
    {
        QMutexLocker locker(&lock);
        if (layouts.empty()) return;
        int cur = matchedHidden ? findLayout("hide") : matchedLayout;
        if (cur < 0) cur = defaultLayout();
        next = layouts[(cur + 1) % (int)layouts.size()].id;
    }
    setStyle(next);
}

void Overlay::forgetAll()
{
    QMutexLocker locker(&lock);
    signatures.clear();
    saveSignatures();
    lastMatchedSig = -2;
    matchedLayout = -1;
    matchedHidden = false;
    lastExploring = true;
    haveCandidate = false;
    walkedH = walkedV = 0.f;
    force = Force::None;
    message = "Touch screen: forgot every remembered screen for this game";
}

void Overlay::requestSnapshot()
{
    QMutexLocker locker(&lock);
    snapshotRequested = true;
    announceSnapshot = true;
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
    const bool announce = announceSnapshot;
    announceSnapshot = false;
    if (directory.isEmpty()) return;

    QImage img(256, 192, QImage::Format_RGB32);
    for (int y = 0; y < 192; y++)
        std::copy(bgra + y * 256, bgra + (y + 1) * 256, reinterpret_cast<uint32_t*>(img.scanLine(y)));

    const QString prefix = gameKey.isEmpty() ? QString("touchscreen") : gameKey;
    const QString name = QString("%1/snapshots/%2-%3.png")
        .arg(directory, prefix, QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz"));
    const bool saved = img.save(name);
    if (!saved) message = "Touch screen: could not save snapshot";
    else if (announce) message = "Saved " + QDir::toNativeSeparators(name);
}

QString Overlay::lastMessage()
{
    QMutexLocker locker(&lock);
    QString m = message;
    message.clear();
    return m;
}

std::vector<std::pair<QString, QString>> Overlay::styles()
{
    QMutexLocker locker(&lock);
    std::vector<std::pair<QString, QString>> out;
    for (const Layout& l : layouts) out.emplace_back(l.id, l.label);
    return out;
}

QString Overlay::currentStyleId()
{
    QMutexLocker locker(&lock);
    if (matchedHidden && !currentBlank) return "hide";
    return activeLayout(matchedLayout).id;
}

QString Overlay::currentStyleLabel()
{
    QMutexLocker locker(&lock);
    if (matchedHidden && !currentBlank)
    {
        const int l = findLayout("hide");
        return l >= 0 ? layouts[l].label : QString("Hidden");
    }
    return activeLayout(matchedLayout).label;
}

} // namespace TouchOverlay
