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
constexpr int kBlankFrames = 3;            // thumbnails in a row before a blank screen hides the panel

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

// ---- Screen checks for the automatic styles ----
//
// A cut-out style is only right for the one screen it was measured on, so it
// is tied to a check of that screen's pixels rather than to the thumbnail
// match, which is deliberately tolerant. When a check does not pass (another
// screen, or a hack that redrew this one), the ordinary styles apply, and those
// show the touchscreen whole.

constexpr qint64 kAutoHoldMs = 350;   // nothing is shown this long after a battle menu goes
constexpr qint64 kBattleMs = 30000;   // a battle is taken to go on this long after its last menu
constexpr int kAutoConfirm = 2;       // readbacks in a row before an automatic style comes up

struct Rgb { int r, g, b; };

inline Rgb pixelAt(const uint32_t* px, int x, int y)
{
    const uint32_t c = px[std::clamp(y, 0, 191) * 256 + std::clamp(x, 0, 255)];
    return Rgb{(int)((c >> 16) & 0xFF), (int)((c >> 8) & 0xFF), (int)(c & 0xFF)};
}

inline int colourGap(Rgb a, Rgb b)
{
    return std::max({std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
}

// Whether a region holds a good amount of one colour: a button's coloured
// bar, wherever exactly it sits in the button and whatever is written on it.
bool regionHasColour(const uint32_t* px, int x0, int y0, int w, int h, Rgb want)
{
    int count = 0;
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++)
            count += colourGap(pixelAt(px, x, y), want) <= 44;
    return count * 25 >= w * h; // at least 4% of the region
}

// Black 2 and White 2's command menu: the bars of BAG (yellow), RUN (blue)
// and POKEMON (green) in their buttons, and the dark FIGHT plate with its
// light outline. One bar may be lit or dimmed while it is pressed, so two of
// three are enough when the plate is certain.
bool isGen5Commands(const uint32_t* px)
{
    int bars = 0;
    bars += regionHasColour(px, 0, 145, 79, 47, Rgb{0xFB, 0xCB, 0x28});
    bars += regionHasColour(px, 88, 155, 80, 37, Rgb{0x20, 0xA2, 0xFB});
    bars += regionHasColour(px, 176, 145, 80, 47, Rgb{0x71, 0xDB, 0x30});
    if (bars < 2) return false;

    int r = 0, g = 0, b = 0;
    for (int y = 66; y < 70; y++)
        for (int x = 126; x < 130; x++)
        {
            const Rgb c = pixelAt(px, x, y);
            r += c.r; g += c.g; b += c.b;
        }
    const bool plateDark = r / 16 < 0x60 && g / 16 < 0x60 && b / 16 < 0x60;
    // The plate's outline, on its top edge or within a few rows of it.
    bool plateEdge = false;
    for (int y = 48; y <= 56 && !plateEdge; y++)
    {
        const Rgb edge = pixelAt(px, 128, y);
        plateEdge = std::min({edge.r, edge.g, edge.b}) > 0xB0;
    }
    return bars == 3 ? (plateDark || plateEdge) : (plateDark && plateEdge);
}

// The flat colour behind the move menu's buttons: the same between the two
// rows of buttons, beside them and under them. False when those places differ
// (another screen).
bool gen5MovesBackdrop(const uint32_t* px, Rgb& backdrop)
{
    static const int at[7][2] = {{64, 80}, {128, 80}, {192, 80}, {0, 80}, {255, 80}, {30, 134}, {226, 134}};
    backdrop = pixelAt(px, at[0][0], at[0][1]);
    for (const auto& a : at)
        if (colourGap(pixelAt(px, a[0], a[1]), backdrop) > 16) return false;
    return true;
}

// Black 2 and White 2's move menu (and the choice of a target, which is laid
// out the same): four buttons two by two on a flat backdrop, with the blue
// back button under them.
bool isGen5Moves(const uint32_t* px)
{
    Rgb backdrop;
    if (!gen5MovesBackdrop(px, backdrop)) return false;
    // The first move is always there; its inside is not the backdrop.
    if (colourGap(pixelAt(px, 40, 74), backdrop) < 40) return false;
    return regionHasColour(px, 176, 145, 80, 47, Rgb{0x20, 0xA2, 0xFB});
}

// Whether a region holds a button: enough of it stands out from the backdrop.
bool regionHasButton(const uint32_t* px, const QRectF& src, Rgb backdrop)
{
    const int x0 = (int)src.x(), y0 = (int)src.y();
    const int x1 = std::min(256, x0 + (int)src.width()), y1 = std::min(192, y0 + (int)src.height());
    int marked = 0, total = 0;
    for (int y = y0; y < y1; y += 2)
        for (int x = x0; x < x1; x += 2)
        {
            total++;
            marked += colourGap(pixelAt(px, x, y), backdrop) > 60;
        }
    return total > 0 && marked * 100 >= total * 12;
}

QString knownDetector(const QString& name)
{
    return (name == "gen5-commands" || name == "gen5-moves") ? name : QString();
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

    // Battle menus cut into their buttons. The pieces keep the places they
    // have on the touchscreen, so the D-pad moves the game's cursor the way it
    // looks, and sit in the bottom corner beside the message box, clear of the
    // HP boxes. Regions are Black 2 and White 2's: the FIGHT plate is x 82-173,
    // rows 50-138; BAG, RUN and POKEMON are the bars under it; the moves are
    // 127 x 44 at x 0 and 128, rows 34 and 82, with the buttons the game puts
    // under them (back, and SHIFT or the rotation arrows in those battles),
    // as the Pokemon Fulldex project documents them. Each is shown only while
    // its check passes (see isGen5Commands and isGen5Moves).
    {
        Layout l;
        l.id = "battle";
        l.label = "Battle buttons";
        l.anchor = "bottom-right";
        l.size = 0.27f;
        l.keep = true;
        l.detect = "gen5-commands";
        l.radius = 9.f;
        l.panels.push_back(makePanel("fight", QRectF(82, 50, 92, 89)));
        l.panels.push_back(makePanel("bag", QRectF(0, 145, 79, 47)));
        l.panels.push_back(makePanel("run", QRectF(88, 155, 80, 37)));
        l.panels.push_back(makePanel("pokemon", QRectF(176, 145, 80, 47)));
        layouts.push_back(l);
    }
    {
        Layout l;
        l.id = "battle_moves";
        l.label = "Move buttons";
        l.anchor = "bottom-right";
        l.size = 0.27f;
        l.keep = true;
        l.detect = "gen5-moves";
        l.radius = 9.f;
        l.panels.push_back(makePanel("move1", QRectF(0, 34, 127, 44)));
        l.panels.push_back(makePanel("move2", QRectF(128, 34, 127, 44)));
        l.panels.push_back(makePanel("move3", QRectF(0, 82, 127, 44)));
        l.panels.push_back(makePanel("move4", QRectF(128, 82, 127, 44)));
        Panel left = makePanel("below-left", QRectF(0, 145, 86, 47));
        Panel middle = makePanel("below-middle", QRectF(86, 145, 88, 47));
        Panel back = makePanel("back", QRectF(174, 145, 82, 47));
        left.optional = middle.optional = back.optional = true;
        l.panels.push_back(left);
        l.panels.push_back(middle);
        l.panels.push_back(back);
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
        o["arrange"] = l.keep ? "keep" : "column";
        if (!l.detect.isEmpty()) o["detect"] = l.detect;
        QJsonArray panels;
        for (const Panel& p : l.panels)
        {
            QJsonObject po;
            po["name"] = p.name;
            po["src"] = QJsonArray{p.src.x(), p.src.y(), p.src.width(), p.src.height()};
            if (p.optional) po["optional"] = true;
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
                   "touchscreen in DS pixels. The panels are drawn at 'anchor', stacked as a column or, "
                   "with arrange 'keep', in the places they have on the touchscreen; size is the "
                   "touchscreen's height as a fraction of the window height; dx, dy and gap are "
                   "fractions of the window height. A style with 'detect' is shown by itself, and only "
                   "while the touchscreen is checked to be showing that screen.";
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
            p.optional = po["optional"].toBool(false);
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
        // An entry that changes a built-in style keeps that style's
        // arrangement and screen check unless it says otherwise.
        if (o.contains("arrange")) l.keep = o["arrange"].toString() == "keep";
        else if (existing >= 0) l.keep = layouts[existing].keep;
        if (o.contains("detect")) l.detect = knownDetector(o["detect"].toString());
        else if (existing >= 0) l.detect = layouts[existing].detect;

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
    // Style indices change with the list.
    autoLayout = autoCandidate = presentLayout = -1;
    autoCandidateRuns = 0;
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
        const int known = findLayout(s.layout);
        if (known < 0) continue;                      // style no longer exists
        if (!layouts[known].detect.isEmpty()) continue; // automatic styles are never remembered
        s.automatic = o["auto"].toBool(false);
        // Files from before the flag existed: a screen hidden by walking is
        // the exploration screen.
        s.explore = o.contains("explore") ? o["explore"].toBool(false)
                                          : (s.automatic && layouts[known].hidden);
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
        o["explore"] = s.explore;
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
    options.battleButtons = o.battleButtons;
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
    autoLayout = autoCandidate = presentLayout = -1;
    autoCandidateRuns = 0;
    autoHoldUntilMs = 0;
    battleUntilMs = 0;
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
    lastExploring = matchedHidden && sig >= 0 && signatures[sig].explore;
}

void Overlay::submitScreen(const uint32_t* bgra, qint64 nowMs)
{
    QMutexLocker locker(&lock);

    int found = -1;
    if (options.battleButtons)
    {
        for (size_t i = 0; i < layouts.size() && found < 0; i++)
        {
            const Layout& l = layouts[i];
            if (l.detect.isEmpty() || l.panels.empty()) continue;
            if ((l.detect == "gen5-commands" && isGen5Commands(bgra)) ||
                (l.detect == "gen5-moves" && isGen5Moves(bgra)))
                found = (int)i;
        }
    }

    // A style comes up after two readbacks in a row agree, so one odd frame
    // in the middle of an animation never flashes buttons on screen.
    if (found != autoCandidate)
    {
        autoCandidate = found;
        autoCandidateRuns = 0;
    }
    if (autoCandidateRuns < kAutoConfirm) autoCandidateRuns++;

    if (found >= 0)
    {
        autoSeenMs = nowMs;
        battleUntilMs = nowMs + kBattleMs;
        if (autoCandidateRuns >= kAutoConfirm || found == autoLayout)
        {
            if (autoLayout != found) force = Force::None;
            autoLayout = found;
        }

        const Layout& l = layouts[found];
        Rgb backdrop{0, 0, 0};
        const bool flat = gen5MovesBackdrop(bgra, backdrop);
        presentLayout = found;
        panelPresent.assign(l.panels.size(), true);
        for (size_t i = 0; i < l.panels.size(); i++)
            if (l.panels[i].optional)
                panelPresent[i] = flat && regionHasButton(bgra, l.panels[i].src, backdrop);
    }
    else if (autoLayout >= 0)
    {
        // The menu went away. Between two battle menus nothing is drawn for a
        // moment, rather than the whole touchscreen flashing up.
        autoLayout = -1;
        autoHoldUntilMs = nowMs + kAutoHoldMs;
        force = Force::None;
    }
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
    const bool battleMenu = options.battleButtons && autoLayout >= 0;
    const bool known = lastMatchedSig >= 0 && lastMatchedSig < (int)signatures.size();
    // A screen hidden by hand may still be the one the player walks around
    // on; walking on it settles that, so zoom knows where it applies.
    const bool confirm = known && !battleMenu && matchedHidden && !signatures[lastMatchedSig].explore && dt > 0.f;
    if (confirm)
    {
        dt = std::min(dt, 0.1f);
        holdH = horizontal ? holdH + dt : 0.f;
        holdV = vertical ? holdV + dt : 0.f;
        if (holdH > kHoldStart) walkedH += dt;
        if (holdV > kHoldStart) walkedV += dt;
        if (walkedH >= kWalkNeeded && walkedV >= kWalkNeeded)
        {
            signatures[lastMatchedSig].explore = true;
            lastExploring = true;
            walkedH = walkedV = 0.f;
            saveSignatures();
        }
        return;
    }
    if (!haveCurrent || currentBlank || known || battleMenu || dt <= 0.f)
    {
        // Known screens need no learning; blank screens teach nothing; and
        // the D-pad on a battle menu moves its cursor, not the player.
        holdH = holdV = 0.f;
        if (known || battleMenu) { walkedH = walkedV = 0.f; haveCandidate = false; }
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

Overlay::Target Overlay::resolve(qint64 nowMs) const
{
    const int remembered = matchedLayout >= 0 && !matchedHidden ? matchedLayout : -1;
    if (force == Force::Hide) return Target{false, remembered};
    if (options.battleButtons && autoLayout >= 0) return Target{true, autoLayout};
    if (force == Force::Show) return Target{true, remembered};
    if (options.battleButtons && nowMs < autoHoldUntilMs) return Target{false, remembered};
    if (!haveCurrent || currentBlank) return Target{false, remembered};
    return Target{!matchedHidden, remembered};
}

bool Overlay::panelShown(const Layout& layout, size_t index) const
{
    if (!layout.panels[index].optional) return true;
    return presentLayout >= 0 && presentLayout < (int)layouts.size() && &layout == &layouts[presentLayout] &&
           index < panelPresent.size() && panelPresent[index];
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

    // One pixel scale for the whole style, snapped to half steps so the
    // touchscreen's pixels stay even.
    float scale = layout.size * options.scale * winH / 192.f;
    scale = std::max(1.f, std::round(scale * 2.f) / 2.f);

    // With "keep", the pieces stay where they are relative to each other, so
    // the room they need is the box around all of them (optional ones too:
    // the others must not move when one comes or goes).
    QRectF box;
    if (layout.keep)
        for (const Panel& p : layout.panels) box = box.isNull() ? p.src : box.united(p.src);

    float colW = 0.f, total = 0.f;
    auto measure = [&](float s) {
        if (layout.keep)
        {
            colW = (float)box.width() * s;
            total = (float)box.height() * s;
            return;
        }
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

    // A panel that is not shown keeps its slot as an empty rectangle, so the
    // indices still line up with the style's panels.
    float y = y0;
    for (size_t i = 0; i < layout.panels.size(); i++)
    {
        const Panel& p = layout.panels[i];
        const float w = (float)p.src.width() * scale, h = (float)p.src.height() * scale;
        QRectF r;
        if (layout.keep)
            r = QRectF(std::round(x0 + (float)(p.src.x() - box.x()) * scale),
                       std::round(y0 + (float)(p.src.y() - box.y()) * scale), w, h);
        else
        {
            r = QRectF(std::round(x0 + (colW - w) * 0.5f), std::round(y), w, h);
            y += h + gap;
        }
        if (!panelShown(layout, i)) r = QRectF();
        else out.bounds = out.bounds.isNull() ? r : out.bounds.united(r);
        out.rects.push_back(r);
    }
    if (!layout.keep) out.bounds = QRectF(x0, y0, colW, total);
    return out;
}

Frame Overlay::frame(float winW, float winH, qint64 nowMs)
{
    QMutexLocker locker(&lock);
    Frame f;
    if (winW < 2 || winH < 2) return f;

    const float dt = lastFrameMs ? std::clamp((nowMs - lastFrameMs) / 1000.f, 0.f, 0.1f) : 0.f;
    lastFrameMs = nowMs;

    const Target goalTarget = resolve(nowMs);
    const bool want = goalTarget.want;
    const int target = goalTarget.layout;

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
    f.visible = !placement.bounds.isEmpty();
    f.dim = layout.dim ? e : 0.f;

    const float unit = winH / 1080.f;
    const QPointF slide = entranceDirection(placement.anchor) * ((1.f - e) * winH * 0.03f);
    if (!layout.dim && f.visible)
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
        if (r.isEmpty()) continue;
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

bool Overlay::exploring(qint64 nowMs)
{
    QMutexLocker locker(&lock);
    // A battle is never exploring: not on its menus, and not between them,
    // whatever those screens resemble or were set to.
    if (options.battleButtons && (autoLayout >= 0 || nowMs < battleUntilMs)) return false;
    const bool knowsExplore = std::any_of(signatures.begin(), signatures.end(),
        [](const Signature& s) { return s.explore; });
    if (!knowsExplore) return true;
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
        if (r.isEmpty() || !r.contains(pt)) continue;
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
        cursorPos = QPointF(winW * 0.5, winH * 0.5);
        for (const QRectF& r : placement.rects)
            if (!r.isEmpty()) { cursorPos = r.center(); break; }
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
    const bool visibleNow = resolve(nowMs).want;
    force = visibleNow ? Force::Hide : Force::Show;
}

void Overlay::remember(const QString& layoutId, const Thumb& thumb, const Normalized& norm, bool automatic)
{
    // Replace a near-identical screen instead of piling up duplicates.
    for (Signature& s : signatures)
    {
        if (distance(s.norm, norm) <= kDuplicateThreshold)
        {
            const int l = findLayout(layoutId);
            s.layout = layoutId;
            s.automatic = automatic;
            // Still the exploration screen only while it stays hidden.
            s.explore = (s.explore || automatic) && l >= 0 && layouts[l].hidden;
            return;
        }
    }
    if ((int)signatures.size() >= kMaxSignatures) signatures.erase(signatures.begin());
    signatures.push_back(Signature{layoutId, thumb, norm, automatic, automatic});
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
    if (!layouts[layout].detect.isEmpty())
    {
        message = QString("%1 come up by themselves in battle").arg(layouts[layout].label);
        return;
    }
    if (options.battleButtons && autoLayout >= 0)
    {
        message = "Battle buttons are automatic on this screen";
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
        // Automatic styles are not a choice; step over them.
        int n = cur;
        for (size_t tries = 0; tries < layouts.size(); tries++)
        {
            n = (n + 1) % (int)layouts.size();
            if (layouts[n].detect.isEmpty()) break;
        }
        next = layouts[n].id;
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
    for (const Layout& l : layouts)
        if (l.detect.isEmpty()) out.emplace_back(l.id, l.label);
    return out;
}

bool Overlay::automaticNow()
{
    QMutexLocker locker(&lock);
    return options.battleButtons && autoLayout >= 0;
}

QString Overlay::currentStyleId()
{
    QMutexLocker locker(&lock);
    if (options.battleButtons && autoLayout >= 0) return layouts[autoLayout].id;
    if (matchedHidden && !currentBlank) return "hide";
    return activeLayout(matchedLayout).id;
}

QString Overlay::currentStyleLabel()
{
    QMutexLocker locker(&lock);
    if (options.battleButtons && autoLayout >= 0) return layouts[autoLayout].label;
    if (matchedHidden && !currentBlank)
    {
        const int l = findLayout("hide");
        return l >= 0 ? layouts[l].label : QString("Hidden");
    }
    return activeLayout(matchedLayout).label;
}

} // namespace TouchOverlay
