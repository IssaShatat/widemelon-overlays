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

#include "WideMelon.h"
#include <string.h>

#include <optional>
#include <cmath>
#include <algorithm>
#include <chrono>

#include <QPaintEvent>
#include <QPainter>
#include <QContextMenuEvent>

#include <QDateTime>

#include "OpenGLSupport.h"
#include "duckstation/gl/context.h"

#include "main.h"
#include "EmuInstance.h"
#include "PhoneBridge.h"

#include "NDS.h"
#include "GPU.h"
#include "GPU3D_Soft.h"
#include "GPU3D_OpenGL.h"
#include "NDSCart.h"
#include "Platform.h"
#include "Config.h"

#include "main_shaders.h"
#include "OSD_shaders.h"
#include "TouchOverlay_shaders.h"
#include "font.h"
#include "version.h"

using namespace melonDS;

#if !defined(_WIN32) && !defined(APPLE)
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
using namespace QNativeInterface;
#else
#include <qpa/qplatformnativeinterface.h>
#endif
#endif


const u32 kOSDMargin = 6;
const int kLogoWidth = 192;


ScreenPanel::ScreenPanel(QWidget* parent) : QWidget(parent)
{
    setMouseTracking(true);
    setAttribute(Qt::WA_AcceptTouchEvents);

    QWidget* w = parent;
    for (;;)
    {
        mainWindow = qobject_cast<MainWindow*>(w);
        if (mainWindow) break;
        w = w->parentWidget();
        if (!w) break;
    }

    emuInstance = mainWindow->getEmuInstance();

    mouseHide = false;
    mouseHideDelay = 0;

    QTimer* mouseTimer = setupMouseTimer();
    connect(mouseTimer, &QTimer::timeout, [=] { if (mouseHide) setCursor(Qt::BlankCursor);});

    osdEnabled = false;
    osdID = 1;

    overlay = std::make_unique<TouchOverlay::Overlay>();
    overlay->setDirectory(emuDirectory + "/overlay");

    loadConfig();
    setFilter(mainWindow->getWindowConfig().GetBool("ScreenFilter"));

    splashLogo = QPixmap(":/melon-logo");

    strncpy(splashText[0].text, "File->Open ROM...", 256);
    splashText[0].id = 0x80000000;
    splashText[0].color = 0;
    splashText[0].rendered = false;
    splashText[0].rainbowstart = -1;

    strncpy(splashText[1].text, "to get started", 256);
    splashText[1].id = 0x80000001;
    splashText[1].color = 0;
    splashText[1].rendered = false;
    splashText[1].rainbowstart = -1;

    std::string url = MELONDS_URL;
    int urlpos = url.find("://");
    urlpos = (urlpos == std::string::npos) ? 0 : urlpos+3;
    strncpy(splashText[2].text, url.c_str() + urlpos, 256);
    splashText[2].id = 0x80000002;
    splashText[2].color = 0;
    splashText[2].rendered = false;
    splashText[2].rainbowstart = -1;
}

ScreenPanel::~ScreenPanel()
{
    mouseTimer->stop();
    delete mouseTimer;
}

void ScreenPanel::loadConfig()
{
    auto& cfg = mainWindow->getWindowConfig();
    
    screenRotation = cfg.GetInt("ScreenRotation");
    screenGap = cfg.GetInt("ScreenGap");
    screenLayout = cfg.GetInt("ScreenLayout");
    screenSwap = cfg.GetBool("ScreenSwap");
    screenSizing = cfg.GetInt("ScreenSizing");
    integerScaling = cfg.GetBool("IntegerScaling");
    screenAspectTop = cfg.GetInt("ScreenAspectTop");
    screenAspectBot = cfg.GetInt("ScreenAspectBot");
    overlayEnabled = cfg.GetBool("TouchOverlay");
    overlayStickEnabled = cfg.GetBool("TouchOverlayStick");
    zoomExploreOnly = cfg.GetBool("ZoomExploreOnly");
    if (overlay)
    {
        static const float sizes[] = {0.8f, 1.f, 1.2f, 1.4f};
        TouchOverlay::Options o;
        o.scale = sizes[std::clamp(cfg.GetInt("TouchOverlaySize"), 0, 3)];
        o.mirror = cfg.GetInt("TouchOverlaySide") == 1;
        o.battleButtons = cfg.GetBool("TouchOverlayBattle");
        overlay->setOptions(o);
    }
}

bool ScreenPanel::touchOverlayActive() const
{
    if (!overlaySupported || !overlayEnabled || !overlay) return false;
    if (mainWindow->getWindowID() != 0) return false;   // extra windows keep the normal layout
    if (screenRotation != screenRot_0Deg) return false; // panels are laid out for an upright screen
    PhoneBridgeManager* bridge = emuInstance ? emuInstance->getPhoneBridge() : nullptr;
    if (bridge && bridge->hasUsableClient()) return false; // the phone is the touchscreen
    return true;
}

void ScreenPanel::contextMenuEvent(QContextMenuEvent* event)
{
    // Right-click opens the touch overlay menu, which also works in fullscreen.
    if (!overlaySupported || mainWindow->getWindowID() != 0)
    {
        QWidget::contextMenuEvent(event);
        return;
    }
    event->accept();
    mainWindow->showTouchOverlayMenu(event->globalPos());
}

void ScreenPanel::setFilter(bool filter)
{
    this->filter = filter;
}

void ScreenPanel::setMouseHide(bool enable, int delay)
{
    mouseHide = enable;
    mouseHideDelay = delay;

    mouseTimer->setInterval(mouseHideDelay);
}

void ScreenPanel::setupScreenLayout()
{
    int w = width();
    int h = height();

    int sizing = effectiveScreenSizing();
    if (sizing == screenSizing_Auto) sizing = autoScreenSizing;

    float aspectTop, aspectBot;

    for (auto ratio : aspectRatios)
    {
        if (ratio.id == screenAspectTop)
            aspectTop = ratio.ratio;
        if (ratio.id == screenAspectBot)
            aspectBot = ratio.ratio;
    }

    if (aspectTop == 0)
        aspectTop = ((float) w / h) / (4.f / 3.f);

    if (aspectBot == 0)
        aspectBot = ((float) w / h) / (4.f / 3.f);

    if (WideMelon::Enabled())
    {
        aspectTop = WideMelon::Width() / 256.f;
        aspectBot = 1.f;
    }

    layout.Setup(w, h,
                static_cast<ScreenLayoutType>(screenLayout),
                static_cast<ScreenRotation>(screenRotation),
                static_cast<ScreenSizing>(sizing),
                screenGap,
                integerScaling != 0,
                // With the overlay, the full-window screen is always the top screen.
                screenSwap != 0 && !touchOverlayActive(),
                aspectTop,
                aspectBot);

    numScreens = layout.GetScreenTransforms(screenMatrix[0], screenKind);

    calcSplashLayout();
}

int ScreenPanel::effectiveScreenSizing() const
{
    PhoneBridgeManager* bridge = emuInstance ? emuInstance->getPhoneBridge() : nullptr;
    if (bridge && bridge->hasUsableClient()) return screenSizing_TopOnly;
    // The touch overlay draws the touchscreen itself, over a full-window top screen.
    if (touchOverlayActive()) return screenSizing_TopOnly;
    return screenSizing;
}

QSize ScreenPanel::screenGetMinSize(int factor = 1)
{
    bool isHori = (screenRotation == screenRot_90Deg
        || screenRotation == screenRot_270Deg);
    int gap = screenGap * factor;

    int w = 256 * factor;
    int h = 192 * factor;

    const int sizing = effectiveScreenSizing();
    if (sizing == screenSizing_TopOnly
        || sizing == screenSizing_BotOnly)
    {
        return QSize(w, h);
    }

    if (screenLayout == screenLayout_Natural)
    {
        if (isHori)
            return QSize(h+gap+h, w);
        else
            return QSize(w, h+gap+h);
    }
    else if (screenLayout == screenLayout_Vertical)
    {
        if (isHori)
            return QSize(h, w+gap+w);
        else
            return QSize(w, h+gap+h);
    }
    else if (screenLayout == screenLayout_Horizontal)
    {
        if (isHori)
            return QSize(h+gap+h, w);
        else
            return QSize(w+gap+w, h);
    }
    else // hybrid
    {
        if (isHori)
            return QSize(h+gap+h, 3*w + (int)ceil((4*gap) / 3.0));
        else
            return QSize(3*w + (int)ceil((4*gap) / 3.0), h+gap+h);
    }
}

void ScreenPanel::onScreenLayoutChanged()
{
    loadConfig();

    setMinimumSize(screenGetMinSize());
    setupScreenLayout();
}

void ScreenPanel::onAutoScreenSizingChanged(int sizing)
{
    autoScreenSizing = sizing;
    if (screenSizing != screenSizing_Auto) return;

    setupScreenLayout();
}

void ScreenPanel::resizeEvent(QResizeEvent* event)
{
    setupScreenLayout();
    QWidget::resizeEvent(event);
}

void ScreenPanel::mousePressEvent(QMouseEvent* event)
{
    event->accept();
    if (!emuInstance->emuIsActive()) { touching = false; return; }
    if (event->button() != Qt::LeftButton) return;

    int x = event->pos().x();
    int y = event->pos().y();

    if (touchOverlayActive())
    {
        int dsX, dsY;
        if (overlay->hitTest(QPointF(event->pos()), width(), height(), dsX, dsY))
        {
            touching = true;
            overlayTouchEpoch = overlay->epoch();
            overlayTouching = true;
            overlay->setPressed(true, QPointF(event->pos()), QDateTime::currentMSecsSinceEpoch());
            emuInstance->touchScreen(dsX, dsY);
        }
        return;
    }

    if (layout.GetTouchCoords(x, y, false))
    {
        touching = true;
        emuInstance->touchScreen(x, y);
    }
}

void ScreenPanel::mouseReleaseEvent(QMouseEvent* event)
{
    event->accept();
    if (!emuInstance->emuIsActive()) { touching = false; return; }
    if (event->button() != Qt::LeftButton) return;

    if (touching)
    {
        touching = false;
        emuInstance->releaseScreen();
    }
    if (overlay) overlay->setPressed(false, QPointF(event->pos()), QDateTime::currentMSecsSinceEpoch());
    overlayTouching = false;
}

void ScreenPanel::mouseMoveEvent(QMouseEvent* event)
{
    event->accept();

    showCursor();

    if (touchOverlayActive())
        overlay->setHover(QPointF(event->pos()), true);

    if (!emuInstance->emuIsActive()) return;
    //if (!(event->buttons() & Qt::LeftButton)) return;
    if (!touching) return;

    if (overlayTouching)
    {
        // Dragging stays on the overlay: follow the pointer while it is on a panel.
        // If the panels changed under the pointer, the touch ends.
        if (overlay->epoch() != overlayTouchEpoch)
        {
            overlayTouching = false;
            touching = false;
            emuInstance->releaseScreen();
            return;
        }
        int dsX, dsY;
        if (overlay->hitTest(QPointF(event->pos()), width(), height(), dsX, dsY))
            emuInstance->touchScreen(dsX, dsY);
        return;
    }

    int x = event->pos().x();
    int y = event->pos().y();

    if (layout.GetTouchCoords(x, y, true))
    {
        emuInstance->touchScreen(x, y);
    }
}

void ScreenPanel::tabletEvent(QTabletEvent* event)
{
    event->accept();
    if (!emuInstance->emuIsActive()) { touching = false; return; }

    switch(event->type())
    {
    case QEvent::TabletPress:
    case QEvent::TabletMove:
        {
#if QT_VERSION_MAJOR == 6
            int x = event->position().x();
            int y = event->position().y();
#else
            int x = event->x();
            int y = event->y();
#endif

            if (layout.GetTouchCoords(x, y, event->type()==QEvent::TabletMove))
            {
                touching = true;
                emuInstance->touchScreen(x, y);
            }
        }
        break;
    case QEvent::TabletRelease:
        if (touching)
        {
            emuInstance->releaseScreen();
            touching = false;
        }
        break;
    default:
        break;
    }
}

void ScreenPanel::touchEvent(QTouchEvent* event)
{
#if QT_VERSION_MAJOR == 6
    if (event->device()->type() == QInputDevice::DeviceType::TouchPad)
        return;
#endif

    event->accept();
    if (!emuInstance->emuIsActive()) { touching = false; return; }

    switch(event->type())
    {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
#if QT_VERSION_MAJOR == 6
        if (event->points().length() > 0)
        {
            QPointF lastPosition = event->points().first().lastPosition();
#else
        if (event->touchPoints().length() > 0)
        {
            QPointF lastPosition = event->touchPoints().first().lastPos();
#endif
            int x = (int)lastPosition.x();
            int y = (int)lastPosition.y();

            if (layout.GetTouchCoords(x, y, event->type()==QEvent::TouchUpdate))
            {
                touching = true;
                emuInstance->touchScreen(x, y);
            }
        }
        break;
    case QEvent::TouchEnd:
        if (touching)
        {
            emuInstance->releaseScreen();
            touching = false;
        }
        break;
    default:
        break;
    }
}

bool ScreenPanel::event(QEvent* event)
{
    if (event->type() == QEvent::TouchBegin
        || event->type() == QEvent::TouchEnd
        || event->type() == QEvent::TouchUpdate)
    {
        touchEvent((QTouchEvent*)event);
        return true;
    }
    else if (event->type() == QEvent::FocusIn)
        mainWindow->onFocusIn();
    else if (event->type() == QEvent::FocusOut)
        mainWindow->onFocusOut();
    else if (event->type() == QEvent::Leave && overlay)
        overlay->setHover(QPointF(), false);

    return QWidget::event(event);
}

void ScreenPanel::showCursor()
{
    mainWindow->panel->setCursor(Qt::ArrowCursor);
    mouseTimer->start();
}

QTimer* ScreenPanel::setupMouseTimer()
{
    mouseTimer = new QTimer();
    mouseTimer->setSingleShot(true);
    mouseTimer->setInterval(mouseHideDelay);
    mouseTimer->start();

    return mouseTimer;
}

int ScreenPanel::osdFindBreakPoint(const char* text, int i)
{
    // i = character that went out of bounds

    for (int j = i; j >= 0; j--)
    {
        if (text[j] == ' ')
            return j;
    }

    return i;
}

void ScreenPanel::osdLayoutText(const char* text, int* width, int* height, int* breaks)
{
    int w = 0;
    int h = 14;
    int totalw = 0;
    int maxw = ((QWidget*)this)->width() - (kOSDMargin*2);
    int lastbreak = -1;
    int numbrk = 0;
    u16* ptr;

    memset(breaks, 0, sizeof(int)*64);

    for (int i = 0; text[i] != '\0'; )
	{
	    int glyphsize;
		if (text[i] == ' ')
		{
			glyphsize = 6;
		}
		else
        {
            u32 ch = text[i];
            if (ch < 0x10 || ch > 0x7E) ch = 0x7F;

            ptr = &::font[(ch-0x10) << 4];
            glyphsize = ptr[0];
            if (!glyphsize) glyphsize = 6;
            else            glyphsize += 2; // space around the character
        }

		w += glyphsize;
		if (w > maxw)
        {
            // wrap shit as needed
            if (text[i] == ' ')
            {
                if (numbrk >= 64) break;
                breaks[numbrk++] = i;
                i++;
            }
            else
            {
                int brk = osdFindBreakPoint(text, i);
                if (brk != lastbreak) i = brk;

                if (numbrk >= 64) break;
                breaks[numbrk++] = i;

                lastbreak = brk;
            }

            w = 0;
            h += 14;
        }
        else
            i++;

        if (w > totalw) totalw = w;
    }

    *width = totalw;
    *height = h;
}

unsigned int ScreenPanel::osdRainbowColor(int inc)
{
    // inspired from Acmlmboard

    if      (inc < 100) return 0xFFFF9B9B + (inc << 8);
    else if (inc < 200) return 0xFFFFFF9B - ((inc-100) << 16);
    else if (inc < 300) return 0xFF9BFF9B + (inc-200);
    else if (inc < 400) return 0xFF9BFFFF - ((inc-300) << 8);
    else if (inc < 500) return 0xFF9B9BFF + ((inc-400) << 16);
    else                return 0xFFFF9BFF - (inc-500);
}

void ScreenPanel::osdRenderItem(OSDItem* item)
{
    int w, h;
    int breaks[64];

    char* text = item->text;
    u32 color = item->color;

    bool rainbow = (color == 0);
    u32 rainbowinc;
    if (item->rainbowstart == -1)
    {
        u32 ticks = (u32) QDateTime::currentMSecsSinceEpoch();
        rainbowinc = ((text[0] * 17) + (ticks * 13)) % 600;
    }
    else
        rainbowinc = (u32)item->rainbowstart;

    color |= 0xFF000000;
    const u32 shadow = 0xE0000000;

    osdLayoutText(text, &w, &h, breaks);

    item->bitmap = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
    u32* bitmap = (u32*)item->bitmap.bits();
    memset(bitmap, 0, w*h*sizeof(u32));

    int x = 0, y = 1;
    u32 maxw = ((QWidget*)this)->width() - (kOSDMargin*2);
    int curline = 0;
    u16* ptr;

    for (int i = 0; text[i] != '\0'; )
	{
	    int glyphsize;
		if (text[i] == ' ')
		{
			x += 6;
		}
		else
        {
            u32 ch = text[i];
            if (ch < 0x10 || ch > 0x7E) ch = 0x7F;

            ptr = &::font[(ch-0x10) << 4];
            int glyphsize = ptr[0];
            if (!glyphsize) x += 6;
            else
            {
                x++;

                if (rainbow)
                {
                    color = osdRainbowColor(rainbowinc);
                    rainbowinc = (rainbowinc + 30) % 600;
                }

                // draw character
                for (int cy = 0; cy < 12; cy++)
                {
                    u16 val = ptr[4+cy];

                    for (int cx = 0; cx < glyphsize; cx++)
                    {
                        if (val & (1<<cx))
                            bitmap[((y+cy) * w) + x+cx] = color;
                    }
                }

                x += glyphsize;
                x++;
            }
        }

		i++;
		if (breaks[curline] && i >= breaks[curline])
        {
            i = breaks[curline++];
            if (text[i] == ' ') i++;

            x = 0;
            y += 14;
        }
    }

    // shadow
    for (y = 0; y < h; y++)
    {
        for (x = 0; x < w; x++)
        {
            u32 val;

            val = bitmap[(y * w) + x];
            if ((val >> 24) == 0xFF) continue;

            if (x > 0)   val  = bitmap[(y * w) + x-1];
            if (x < w-1) val |= bitmap[(y * w) + x+1];
            if (y > 0)
            {
                if (x > 0)   val |= bitmap[((y-1) * w) + x-1];
                val |= bitmap[((y-1) * w) + x];
                if (x < w-1) val |= bitmap[((y-1) * w) + x+1];
            }
            if (y < h-1)
            {
                if (x > 0)   val |= bitmap[((y+1) * w) + x-1];
                val |= bitmap[((y+1) * w) + x];
                if (x < w-1) val |= bitmap[((y+1) * w) + x+1];
            }

            if ((val >> 24) == 0xFF)
                bitmap[(y * w) + x] = shadow;
        }
    }

    item->rainbowend = (int)rainbowinc;
}

void ScreenPanel::osdDeleteItem(OSDItem* item)
{
}

void ScreenPanel::osdSetEnabled(bool enabled)
{
    osdMutex.lock();
    osdEnabled = enabled;
    osdMutex.unlock();
}

void ScreenPanel::osdAddMessage(unsigned int color, const char* text)
{
    if (!osdEnabled) return;

    osdMutex.lock();

    OSDItem item;

    item.id = (osdID++) & 0x7FFFFFFF;
    item.timestamp = QDateTime::currentMSecsSinceEpoch();
    strncpy(item.text, text, 255); item.text[255] = '\0';
    item.color = color;
    item.rendered = false;
    item.rainbowstart = -1;

    osdItems.push_back(item);

    osdMutex.unlock();
}

void ScreenPanel::osdUpdate()
{
    osdMutex.lock();

    qint64 tick_now = QDateTime::currentMSecsSinceEpoch();
    qint64 tick_min = tick_now - 2500;

    for (auto it = osdItems.begin(); it != osdItems.end(); )
    {
        OSDItem& item = *it;

        if ((!osdEnabled) || (item.timestamp < tick_min))
        {
            osdDeleteItem(&item);
            it = osdItems.erase(it);
            continue;
        }

        if (!item.rendered)
        {
            osdRenderItem(&item);
            item.rendered = true;
        }

        it++;
    }

    // render splashscreen text items if needed

    int rainbowinc = -1;
    bool needrecalc = false;

    for (int i = 0; i < 3; i++)
    {
        if (!splashText[i].rendered)
        {
            splashText[i].rainbowstart = rainbowinc;
            osdRenderItem(&splashText[i]);
            splashText[i].rendered = true;
            rainbowinc = splashText[i].rainbowend;
            needrecalc = true;
        }
    }

    osdMutex.unlock();

    if (needrecalc)
        calcSplashLayout();
}

void ScreenPanel::calcSplashLayout()
{
    if (!splashText[0].rendered)
        return;

    osdMutex.lock();

    int w = width();
    int h = height();

    int xlogo = (w - kLogoWidth) / 2;
    int ylogo = (h - kLogoWidth) / 2;

    // top text
    int totalwidth = splashText[0].bitmap.width() + 6 + splashText[1].bitmap.width();
    if (totalwidth >= w)
    {
        // stacked vertically
        splashPos[0].setX((width() - splashText[0].bitmap.width()) / 2);
        splashPos[1].setX((width() - splashText[1].bitmap.width()) / 2);

        int basey = ylogo / 2;
        splashPos[0].setY(basey - splashText[0].bitmap.height() - 1);
        splashPos[1].setY(basey + 1);
    }
    else
    {
        // horizontal
        splashPos[0].setX((w - totalwidth) / 2);
        splashPos[1].setX(splashPos[0].x() + splashText[0].bitmap.width() + 6);

        int basey = (ylogo - splashText[0].bitmap.height()) / 2;
        splashPos[0].setY(basey);
        splashPos[1].setY(basey);
    }

    // bottom text
    splashPos[2].setX((w - splashText[2].bitmap.width()) / 2);
    splashPos[2].setY(ylogo + kLogoWidth + ((ylogo - splashText[2].bitmap.height()) / 2));

    // logo
    splashPos[3].setX(xlogo);
    splashPos[3].setY(ylogo);

    osdMutex.unlock();
}



ScreenPanelNative::ScreenPanelNative(QWidget* parent) : ScreenPanel(parent)
{
    hasBuffers = false;

    screen[0] = QImage(256, 192, QImage::Format_RGB32);
    screen[1] = QImage(256, 192, QImage::Format_RGB32);

    screenTrans[0].reset();
    screenTrans[1].reset();
}

ScreenPanelNative::~ScreenPanelNative()
{
}

void ScreenPanelNative::setupScreenLayout()
{
    ScreenPanel::setupScreenLayout();

    for (int i = 0; i < numScreens; i++)
    {
        float* mtx = screenMatrix[i];
        screenTrans[i].setMatrix(mtx[0], mtx[1], 0.f,
                                 mtx[2], mtx[3], 0.f,
                                 mtx[4], mtx[5], 1.f);
    }
}

void ScreenPanelNative::drawScreen()
{
    auto emuThread = emuInstance->getEmuThread();
    if (!emuThread->emuIsActive())
    {
        hasBuffers = false;
        return;
    }

    auto nds = emuInstance->getNDS();
    assert(nds != nullptr);

    bufferLock.lock();
    hasBuffers = nds->GPU.GetFramebuffers(&topBuffer, &bottomBuffer);
    bufferLock.unlock();
}

void ScreenPanelNative::paintEvent(QPaintEvent* event)
{
    QPainter painter(this);

    // fill background
    painter.fillRect(event->rect(), QColor::fromRgb(0, 0, 0));

    auto emuThread = emuInstance->getEmuThread();
    
    if (emuThread->emuIsActive())
    {
        emuInstance->renderLock.lock();

        bufferLock.lock();
        if (hasBuffers)
        {
            memcpy(screen[0].scanLine(0), topBuffer, 256 * 192 * 4);
            memcpy(screen[1].scanLine(0), bottomBuffer, 256 * 192 * 4);
        }
        bufferLock.unlock();

        QRect screenrc(0, 0, 256, 192);

        for (int i = 0; i < numScreens; i++)
        {
            painter.setTransform(screenTrans[i]);
            painter.drawImage(screenrc, screen[screenKind[i]]);
        }
        emuInstance->renderLock.unlock();
    }

    osdUpdate();

    if (!emuThread->emuIsActive())
    {
        // splashscreen
        osdMutex.lock();

        painter.drawPixmap(QRect(splashPos[3], QSize(kLogoWidth, kLogoWidth)), splashLogo);

        for (int i = 0; i < 3; i++)
            painter.drawImage(splashPos[i], splashText[i].bitmap);

        osdMutex.unlock();
    }

    if (osdEnabled)
    {
        osdMutex.lock();

        u32 y = kOSDMargin;

        painter.resetTransform();

        for (auto it = osdItems.begin(); it != osdItems.end(); )
        {
            OSDItem& item = *it;

            painter.drawImage(kOSDMargin, y, item.bitmap);

            y += item.bitmap.height();
            it++;
        }

        osdMutex.unlock();
    }
}



ScreenPanelGL::ScreenPanelGL(QWidget* parent) : ScreenPanel(parent)
{
    setAutoFillBackground(false);
    setAttribute(Qt::WA_NativeWindow, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_PaintOnScreen, true);
    setAttribute(Qt::WA_KeyCompression, false);
    setFocusPolicy(Qt::StrongFocus);
    overlaySupported = true;
    setMinimumSize(screenGetMinSize());

    glInited = false;
}

ScreenPanelGL::~ScreenPanelGL()
{}

bool ScreenPanelGL::createContext()
{
    std::optional<WindowInfo> windowinfo = getWindowInfo();

    // if our parent window is parented to another window, we will
    // share our OpenGL context with that window
    MainWindow* ourwin = (MainWindow*)parentWidget();
    MainWindow* parentwin = (MainWindow*)parentWidget()->parentWidget();
    //if (parentwin)
    if (ourwin->getWindowID() != 0)
    {
        if (windowinfo.has_value())
            if ((glContext = parentwin->getOGLContext()->CreateSharedContext(*windowinfo)))
                glContext->DoneCurrent();
    }
    else
    {
        std::array<GL::Context::Version, 2> versionsToTry = {
                GL::Context::Version{GL::Context::Profile::Core, 4, 3},
                GL::Context::Version{GL::Context::Profile::Core, 3, 2}};
        if (windowinfo.has_value())
            if ((glContext = GL::Context::Create(*windowinfo, versionsToTry)))
                glContext->DoneCurrent();
    }

    return glContext != nullptr;
}

void ScreenPanelGL::setSwapInterval(int intv)
{
    if (!glContext) return;

    glContext->SetSwapInterval(intv);
}

void ScreenPanelGL::initOpenGL()
{
    if (!glContext) return;
    if (glInited) return;

    glContext->MakeCurrent();

    OpenGL::CompileVertexFragmentProgram(screenShaderProgram,
                                         kScreenVS, kScreenFS,
                                         "ScreenShader",
                                         {{"vPosition", 0}, {"vTexcoord", 1}},
                                         {{"oColor", 0}});

    glUseProgram(screenShaderProgram);
    glUniform1i(glGetUniformLocation(screenShaderProgram, "TopScreenTex"), 0);
    glUniform1i(glGetUniformLocation(screenShaderProgram, "BottomScreenTex"), 1);

    screenShaderScreenSizeULoc = glGetUniformLocation(screenShaderProgram, "uScreenSize");
    screenShaderTransformULoc = glGetUniformLocation(screenShaderProgram, "uTransform");

    const float vertices[] =
    {
        0.f,   0.f,    0.f, 0.f, 0.f,
        0.f,   192.f,  0.f, 1.f, 0.f,
        256.f, 192.f,  1.f, 1.f, 0.f,
        0.f,   0.f,    0.f, 0.f, 0.f,
        256.f, 192.f,  1.f, 1.f, 0.f,
        256.f, 0.f,    1.f, 0.f, 0.f,

        0.f,   0.f,    0.f, 0.f, 1.f,
        0.f,   192.f,  0.f, 1.f, 1.f,
        256.f, 192.f,  1.f, 1.f, 1.f,
        0.f,   0.f,    0.f, 0.f, 1.f,
        256.f, 192.f,  1.f, 1.f, 1.f,
        256.f, 0.f,    1.f, 0.f, 1.f
    };

    glGenBuffers(1, &screenVertexBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, screenVertexBuffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

    glGenVertexArrays(1, &screenVertexArray);
    glBindVertexArray(screenVertexArray);
    glEnableVertexAttribArray(0); // position
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 5*4, (void*)(0));
    glEnableVertexAttribArray(1); // texcoord
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 5*4, (void*)(2*4));

    glGenTextures(1, &screenTexture);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, screenTexture);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA, 256, 192, 2, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);

    glGenTextures(1, &phoneCaptureTexture);
    glBindTexture(GL_TEXTURE_2D, phoneCaptureTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 192, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &phoneCaptureFramebuffer);
    glGenFramebuffers(1, &phoneSourceFramebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, phoneCaptureFramebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, phoneCaptureTexture, 0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    const bool phoneCaptureComplete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glGenBuffers(2, phoneCapturePBO);
    for (GLuint pbo : phoneCapturePBO)
    {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
        glBufferData(GL_PIXEL_PACK_BUFFER, 256 * 192 * 4, nullptr, GL_STREAM_READ);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (mainWindow->getWindowID() == 0 && emuInstance->getPhoneBridge())
        emuInstance->getPhoneBridge()->setCaptureAvailable(phoneCaptureComplete,
            "OpenGL could not create the phone capture framebuffer; desktop fallback retained");


    OpenGL::CompileVertexFragmentProgram(osdShader,
                                         kScreenVS_OSD, kScreenFS_OSD,
                                         "OSDShader",
                                         {{"vPosition", 0}},
                                         {{"oColor", 0}});

    glUseProgram(osdShader);
    glUniform1i(glGetUniformLocation(osdShader, "OSDTex"), 0);

    osdScreenSizeULoc = glGetUniformLocation(osdShader, "uScreenSize");
    osdPosULoc = glGetUniformLocation(osdShader, "uOSDPos");
    osdSizeULoc = glGetUniformLocation(osdShader, "uOSDSize");
    osdScaleFactorULoc = glGetUniformLocation(osdShader, "uScaleFactor");
    osdTexScaleULoc = glGetUniformLocation(osdShader, "uTexScale");

    const float osdvertices[6*2] =
    {
        0, 0,
        1, 1,
        1, 0,
        0, 0,
        0, 1,
        1, 1
    };

    glGenBuffers(1, &osdVertexBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, osdVertexBuffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(osdvertices), osdvertices, GL_STATIC_DRAW);

    glGenVertexArrays(1, &osdVertexArray);
    glBindVertexArray(osdVertexArray);
    glEnableVertexAttribArray(0); // position
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void*)(0));

    // touch overlay
    OpenGL::CompileVertexFragmentProgram(overlayShader,
                                         kTouchOverlayVS, kTouchOverlayFS,
                                         "TouchOverlayShader",
                                         {{"vPosition", 0}},
                                         {{"oColor", 0}});
    glUseProgram(overlayShader);
    glUniform1i(glGetUniformLocation(overlayShader, "ScreenTex"), 0);
    overlayScreenSizeULoc = glGetUniformLocation(overlayShader, "uScreenSize");
    overlayRectULoc = glGetUniformLocation(overlayShader, "uRect");
    overlayBoxULoc = glGetUniformLocation(overlayShader, "uBox");
    overlaySrcULoc = glGetUniformLocation(overlayShader, "uSrc");
    overlayRadiusULoc = glGetUniformLocation(overlayShader, "uRadius");
    overlayAlphaULoc = glGetUniformLocation(overlayShader, "uAlpha");
    overlayHoverULoc = glGetUniformLocation(overlayShader, "uHover");
    overlayPressULoc = glGetUniformLocation(overlayShader, "uPress");
    overlayModeULoc = glGetUniformLocation(overlayShader, "uMode");
    overlayScaleULoc = glGetUniformLocation(overlayShader, "uScale");
    overlayRippleULoc = glGetUniformLocation(overlayShader, "uRipple");

    glGenTextures(1, &overlayFullTexture);
    glBindTexture(GL_TEXTURE_2D, overlayFullTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 192, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &overlaySourceFramebuffer);
    glGenFramebuffers(1, &overlayFullFramebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, overlayFullFramebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, overlayFullTexture, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glGenBuffers(2, overlayPBO);
    for (GLuint pbo : overlayPBO)
    {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
        glBufferData(GL_PIXEL_PACK_BUFFER, 256 * 192 * 4, nullptr, GL_STREAM_READ);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    overlayPBOPrimed = false;

    // splash logo texture
    QImage logo = splashLogo.scaled(kLogoWidth*2, kLogoWidth*2).toImage();
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, logo.width(), logo.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, logo.bits());
    logoTexture = tex;

    transferLayout();
    glInited = true;
}

void ScreenPanelGL::deinitOpenGL()
{
    if (!glContext) return;
    if (!glInited) return;

    glContext->MakeCurrent();

    glDeleteTextures(1, &screenTexture);
    if (mainWindow->getWindowID() == 0 && emuInstance->getPhoneBridge())
        emuInstance->getPhoneBridge()->setCaptureAvailable(false);
    glDeleteBuffers(2, phoneCapturePBO);
    glDeleteFramebuffers(1, &phoneSourceFramebuffer);
    glDeleteFramebuffers(1, &phoneCaptureFramebuffer);
    glDeleteTextures(1, &phoneCaptureTexture);
    phoneSourceFramebuffer = phoneCaptureFramebuffer = phoneCaptureTexture = 0;
    phoneCapturePBO[0] = phoneCapturePBO[1] = 0;
    phoneCapturePrimed = false;
    phoneCaptureMapWarned = false;
    phoneFramePacer.reset();

    glDeleteVertexArrays(1, &screenVertexArray);
    glDeleteBuffers(1, &screenVertexBuffer);

    glDeleteProgram(screenShaderProgram);


    for (const auto& [key, tex] : osdTextures)
    {
        glDeleteTextures(1, &tex);
    }
    osdTextures.clear();

    glDeleteVertexArrays(1, &osdVertexArray);
    glDeleteBuffers(1, &osdVertexBuffer);

    glDeleteTextures(1, &logoTexture);

    glDeleteProgram(osdShader);

    glDeleteProgram(overlayShader);
    glDeleteFramebuffers(1, &overlaySourceFramebuffer);
    glDeleteFramebuffers(1, &overlayFullFramebuffer);
    glDeleteTextures(1, &overlayFullTexture);
    glDeleteBuffers(2, overlayPBO);
    overlayShader = overlaySourceFramebuffer = overlayFullFramebuffer = overlayFullTexture = 0;
    overlayPBO[0] = overlayPBO[1] = 0;
    overlayPBOPrimed = false;


    glContext->DoneCurrent();

    lastScreenWidth = lastScreenHeight = -1;
    glInited = false;
}

void ScreenPanelGL::makeCurrentGL()
{
    if (!glContext) return;

    glContext->MakeCurrent();
}

void ScreenPanelGL::releaseGL()
{
    if (!glContext) return;

    glContext->DoneCurrent();
}

void ScreenPanelGL::osdRenderItem(OSDItem* item)
{
    ScreenPanel::osdRenderItem(item);

    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, item->bitmap.width(), item->bitmap.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, item->bitmap.bits());

    osdTextures[item->id] = tex;
}

void ScreenPanelGL::osdDeleteItem(OSDItem* item)
{
    if (osdTextures.count(item->id))
    {
        GLuint tex = osdTextures[item->id];
        glDeleteTextures(1, &tex);
        osdTextures.erase(item->id);
    }

    ScreenPanel::osdDeleteItem(item);
}

void ScreenPanelGL::drawScreen()
{
    if (!glContext) return;

    auto emuThread = emuInstance->getEmuThread();

    glContext->MakeCurrent();

    int w = windowInfo.surface_width;
    int h = windowInfo.surface_height;
    float factor = windowInfo.surface_scale;

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    glViewport(0, 0, w, h);

    if (emuThread->emuIsActive())
    {
        auto nds = emuInstance->getNDS();

        glUseProgram(screenShaderProgram);
        glUniform2f(screenShaderScreenSizeULoc, w / factor, h / factor);

        void* topbuf; void* bottombuf;
        const bool ramFramebuffers = nds->GPU.GetFramebuffers(&topbuf, &bottombuf);
        GLuint phoneSourceTexture = 0;
        int phoneSourceWidth = 256;
        int phoneSourceHeight = 192;
        if (ramFramebuffers)
        {
            // if we're doing a regular render, use the provided framebuffers
            // otherwise, GetFramebuffers() will set up the required state

            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D_ARRAY, screenTexture);

            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 256, 192, 1, GL_BGRA,
                            GL_UNSIGNED_BYTE, topbuf);
            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 1, 256, 192, 1, GL_BGRA,
                            GL_UNSIGNED_BYTE, bottombuf);
            phoneSourceTexture = screenTexture;
        }
        else
        {
            GLuint texid = *(GLuint*)topbuf;

            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D_ARRAY, texid);
            phoneSourceTexture = texid;
            const int renderScale = std::clamp(mainWindow->getEmuInstance()->getGlobalConfig().GetInt("3D.GL.ScaleFactor"), 1, 8);
            phoneSourceWidth = WideMelon::Width() * renderScale;
            phoneSourceHeight = 192 * renderScale;
        }

        capturePhoneFrame(phoneSourceTexture, phoneSourceWidth, phoneSourceHeight);

        screenSettingsLock.lock();

        GLint filter = this->filter ? GL_LINEAR : GL_NEAREST;
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, filter);

        glBindBuffer(GL_ARRAY_BUFFER, screenVertexBuffer);
        glBindVertexArray(screenVertexArray);

        for (int i = 0; i < numScreens; i++)
        {
            glUniformMatrix2x3fv(screenShaderTransformULoc, 1, GL_TRUE, screenMatrix[i]);
            glDrawArrays(GL_TRIANGLES, screenKind[i] == 0 ? 0 : 2 * 3, 2 * 3);
        }

        screenSettingsLock.unlock();

        if (touchOverlayActive() && phoneSourceTexture != 0)
            drawTouchOverlay(phoneSourceTexture, phoneSourceWidth, phoneSourceHeight,
                             w / factor, h / factor);
        else if (mainWindow->getWindowID() == 0)
            emuInstance->zoomAllowed.store(true, std::memory_order_relaxed);
    }

    osdUpdate();

    if (!emuThread->emuIsActive())
    {
        // splashscreen
        osdMutex.lock();

        glUseProgram(osdShader);

        glUniform2f(osdScreenSizeULoc, w, h);
        glUniform1f(osdScaleFactorULoc, factor);
        glUniform1f(osdTexScaleULoc, 2.0);

        glBindBuffer(GL_ARRAY_BUFFER, osdVertexBuffer);
        glBindVertexArray(osdVertexArray);

        glActiveTexture(GL_TEXTURE0);

        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        glBindTexture(GL_TEXTURE_2D, logoTexture);
        glUniform2i(osdPosULoc, splashPos[3].x(), splashPos[3].y());
        glUniform2i(osdSizeULoc, kLogoWidth, kLogoWidth);
        glDrawArrays(GL_TRIANGLES, 0, 2*3);

        glUniform1f(osdTexScaleULoc, 1.0);

        for (int i = 0; i < 3; i++)
        {
            OSDItem& item = splashText[i];

            if (!osdTextures.count(item.id))
                continue;

            glBindTexture(GL_TEXTURE_2D, osdTextures[item.id]);
            glUniform2i(osdPosULoc, splashPos[i].x(), splashPos[i].y());
            glUniform2i(osdSizeULoc, item.bitmap.width(), item.bitmap.height());
            glDrawArrays(GL_TRIANGLES, 0, 2*3);
        }

        glDisable(GL_BLEND);
        glUseProgram(0);

        osdMutex.unlock();
    }

    if (osdEnabled)
    {
        osdMutex.lock();

        u32 y = kOSDMargin;

        glUseProgram(osdShader);

        glUniform2f(osdScreenSizeULoc, w, h);
        glUniform1f(osdScaleFactorULoc, factor);
        glUniform1f(osdTexScaleULoc, 1.0);

        glBindBuffer(GL_ARRAY_BUFFER, osdVertexBuffer);
        glBindVertexArray(osdVertexArray);

        glActiveTexture(GL_TEXTURE0);

        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        for (auto it = osdItems.begin(); it != osdItems.end(); )
        {
            OSDItem& item = *it;

            if (!osdTextures.count(item.id))
                continue;

            glBindTexture(GL_TEXTURE_2D, osdTextures[item.id]);
            glUniform2i(osdPosULoc, kOSDMargin, y);
            glUniform2i(osdSizeULoc, item.bitmap.width(), item.bitmap.height());
            glDrawArrays(GL_TRIANGLES, 0, 2*3);

            y += item.bitmap.height();
            it++;
        }

        glDisable(GL_BLEND);
        glUseProgram(0);

        osdMutex.unlock();
    }

    glContext->SwapBuffers();
}

void ScreenPanelGL::blitTouchscreen(GLuint sourceTexture, int sourceWidth, int sourceHeight)
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, overlaySourceFramebuffer);
    glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, sourceTexture, 0, 1);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, overlayFullFramebuffer);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);

    // Same native-region crop as the phone capture: the touchscreen is the
    // centred 4:3 part of the (possibly wider, possibly upscaled) layer.
    const int scale = std::max(1, sourceHeight / 192);
    const int nativeWidth = std::min(sourceWidth, 256 * scale);
    const int sourceX = std::max(0, (sourceWidth - nativeWidth) / 2);
    glBlitFramebuffer(sourceX, 0, sourceX + nativeWidth, sourceHeight,
                      0, 0, 256, 192, GL_COLOR_BUFFER_BIT, GL_NEAREST);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, overlayFullFramebuffer);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
}

void ScreenPanelGL::updateOverlayGame()
{
    // Taught screens are stored per game: game code plus header CRC, so a ROM
    // hack (different code or header) never shares them with its base game.
    QString key, code;
    auto nds = emuInstance->getNDS();
    if (nds)
    {
        if (const melonDS::NDSCart::CartCommon* cart = nds->GetNDSCart())
        {
            const melonDS::NDSHeader& header = cart->GetHeader();
            code = QString::fromLatin1(header.GameCode, 4);
            key = QString("%1-%2").arg(code).arg(header.HeaderCRC16, 4, 16, QChar('0')).toUpper();
        }
    }
    if (key != overlayGameKey)
    {
        overlayGameKey = key;
        overlay->setGame(key, code);
        overlayPBOPrimed = false;
    }
}

void ScreenPanelGL::pollOverlayController(float logicalWidth, float logicalHeight, qint64 now)
{
    // Right stick drives an on-screen cursor; the "tap at cursor" hotkey touches.
    // This runs on the emulator thread, which also owns the SDL joystick.
    const float dt = overlayLastStickMs ? std::clamp((now - overlayLastStickMs) / 1000.f, 0.f, 0.1f) : 0.f;
    overlayLastStickMs = now;

    // Held directions tell the overlay when the player is walking around, so
    // it can learn which screen to keep out of the way. DS keys are active low.
    const melonDS::u32 keys = emuInstance->getInputMask();
    overlay->noteMovement((keys & 0x030) != 0x030, (keys & 0x0C0) != 0x0C0, dt);

    emuInstance->zoomAllowed.store(!zoomExploreOnly || overlay->exploring(now), std::memory_order_relaxed);

    if (overlayStickEnabled)
    {
        float ax = 0.f, ay = 0.f;
        bool haveStick = false;
        if (SDL_GameController* pad = emuInstance->getController())
        {
            // Game controller mapping: the right stick is the right stick on
            // any supported pad (DualShock, DualSense, Xbox, Switch Pro...).
            ax = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX) / 32767.f;
            ay = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY) / 32767.f;
            haveStick = true;
        }
        else if (SDL_Joystick* joy = emuInstance->getJoystick())
        {
            // Unmapped joystick: axes 2 and 3 are the usual right stick.
            if (SDL_JoystickNumAxes(joy) > 3)
            {
                ax = SDL_JoystickGetAxis(joy, 2) / 32767.f;
                ay = SDL_JoystickGetAxis(joy, 3) / 32767.f;
                haveStick = true;
            }
        }
        if (haveStick) overlay->stickInput(ax, ay, dt, logicalWidth, logicalHeight, now);
    }

    const bool tapDown = emuInstance->inputHotkeyDown(HK_TouchOverlayTap);
    int dsX, dsY;
    const int epoch = overlay->epoch();
    if (overlayStickTouching && epoch != overlayStickEpoch)
    {
        // The panel under the cursor went away: end the touch, and require a
        // fresh press before touching again.
        emuInstance->releaseScreen();
        overlayStickTouching = false;
    }
    else if (tapDown && (overlayStickTouching || !overlayTapWasDown)
             && overlay->cursorTarget(logicalWidth, logicalHeight, dsX, dsY))
    {
        // A touch starts only on a fresh press, then follows the cursor
        // (so dragging works) until release.
        if (!overlayStickTouching) overlayStickEpoch = epoch;
        emuInstance->touchScreen(dsX, dsY);
        overlayStickTouching = true;
    }
    else if (overlayStickTouching)
    {
        emuInstance->releaseScreen();
        overlayStickTouching = false;
    }
    overlay->setCursorPressed(tapDown, now);
    overlayTapWasDown = tapDown;

    // A mouse touch whose panels went away is released here too, so it does
    // not stay held until the mouse moves.
    if (overlayTouching && overlay->epoch() != overlayTouchEpoch)
    {
        overlayTouching = false;
        emuInstance->releaseScreen();
    }
}

void ScreenPanelGL::drawTouchOverlay(GLuint sourceTexture, int sourceWidth, int sourceHeight,
                                     float logicalWidth, float logicalHeight)
{
    if (!overlay || !overlayShader) return;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if ((overlayFrameCounter % 30) == 0) updateOverlayGame();

    GLint oldReadFramebuffer = 0, oldDrawFramebuffer = 0, oldReadBuffer = 0, oldDrawBuffer = 0;
    GLint oldPackBuffer = 0, oldPackAlignment = 0;

    // Look at the current touchscreen every other frame, so battle buttons
    // follow their menus closely. The readback goes through two PBOs, so it
    // never stalls the frame; a snapshot reads synchronously for an exact
    // picture.
    const bool snapshot = overlay->wantsFullFrame();
    if ((overlayFrameCounter++ % 2) == 0 || snapshot)
    {
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &oldReadFramebuffer);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oldDrawFramebuffer);
        glGetIntegerv(GL_READ_BUFFER, &oldReadBuffer);
        glGetIntegerv(GL_DRAW_BUFFER, &oldDrawBuffer);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &oldPackBuffer);
        glGetIntegerv(GL_PACK_ALIGNMENT, &oldPackAlignment);

        blitTouchscreen(sourceTexture, sourceWidth, sourceHeight);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);

        static thread_local std::vector<uint32_t> pixels(256 * 192);
        bool havePixels = false;
        if (snapshot)
        {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            glReadPixels(0, 0, 256, 192, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
            havePixels = true;
        }
        else
        {
            const int writeIndex = overlayPBOIndex;
            glBindBuffer(GL_PIXEL_PACK_BUFFER, overlayPBO[writeIndex]);
            glReadPixels(0, 0, 256, 192, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
            if (overlayPBOPrimed)
            {
                glBindBuffer(GL_PIXEL_PACK_BUFFER, overlayPBO[writeIndex ^ 1]);
                if (void* data = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, 256 * 192 * 4, GL_MAP_READ_BIT))
                {
                    memcpy(pixels.data(), data, 256 * 192 * 4);
                    glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
                    havePixels = true;
                }
            }
            overlayPBOPrimed = true;
            overlayPBOIndex ^= 1;
        }

        glBindBuffer(GL_PIXEL_PACK_BUFFER, oldPackBuffer);
        glPixelStorei(GL_PACK_ALIGNMENT, oldPackAlignment);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, oldReadFramebuffer);
        glReadBuffer(oldReadBuffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, oldDrawFramebuffer);
        glDrawBuffer(oldDrawBuffer);

        if (havePixels)
        {
            uint32_t thumb[TouchOverlay::kThumbSize];
            constexpr int bx = 256 / TouchOverlay::kThumbW, by = 192 / TouchOverlay::kThumbH;
            for (int ty = 0; ty < TouchOverlay::kThumbH; ty++)
            {
                for (int tx = 0; tx < TouchOverlay::kThumbW; tx++)
                {
                    unsigned r = 0, g = 0, b = 0;
                    for (int y = 0; y < by; y++)
                    {
                        const uint32_t* row = &pixels[(ty * by + y) * 256 + tx * bx];
                        for (int x = 0; x < bx; x++)
                        {
                            b += row[x] & 0xFF;
                            g += (row[x] >> 8) & 0xFF;
                            r += (row[x] >> 16) & 0xFF;
                        }
                    }
                    const unsigned n = bx * by;
                    thumb[ty * TouchOverlay::kThumbW + tx] = 0xFF000000u | ((r / n) << 16) | ((g / n) << 8) | (b / n);
                }
            }
            overlay->submitScreen(pixels.data(), now);
            overlay->submitThumbnail(thumb, now);
            if (snapshot) overlay->submitFullFrame(pixels.data());
        }
    }

    pollOverlayController(logicalWidth, logicalHeight, now);

    const QString message = overlay->lastMessage();
    if (!message.isEmpty())
        emuInstance->osdAddMessage(0, "%s", message.toUtf8().constData());

    const TouchOverlay::Frame frame = overlay->frame(logicalWidth, logicalHeight, now);
    if (!frame.visible) return;

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glUseProgram(overlayShader);
    glUniform2f(overlayScreenSizeULoc, logicalWidth, logicalHeight);
    glUniform1f(overlayScaleULoc, std::max(0.4f, logicalHeight / 1080.f));
    glUniform3f(overlayRippleULoc, 0.f, 0.f, -1.f);

    glBindBuffer(GL_ARRAY_BUFFER, osdVertexBuffer);
    glBindVertexArray(osdVertexArray);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, sourceTexture);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    if (frame.dim > 0.f)
    {
        glUniform1i(overlayModeULoc, 2);
        glUniform1f(overlayAlphaULoc, frame.dim);
        glUniform4f(overlayRectULoc, 0.f, 0.f, logicalWidth, logicalHeight);
        glDrawArrays(GL_TRIANGLES, 0, 2 * 3);
    }

    if (frame.backdropAlpha > 0.f)
    {
        const QRectF& b = frame.backdrop;
        const float spread = 60.f * std::max(0.4f, logicalHeight / 1080.f);
        glUniform1i(overlayModeULoc, 4);
        glUniform1f(overlayAlphaULoc, frame.backdropAlpha);
        glUniform1f(overlayRadiusULoc, frame.backdropRadius);
        glUniform4f(overlayBoxULoc, b.x(), b.y(), b.width(), b.height());
        glUniform4f(overlayRectULoc, b.x() - spread, b.y() - spread,
                    b.width() + 2 * spread, b.height() + 2 * spread);
        glDrawArrays(GL_TRIANGLES, 0, 2 * 3);
    }

    const float pad = 32.f * std::max(0.4f, logicalHeight / 1080.f);
    for (const TouchOverlay::DrawItem& item : frame.items)
    {
        const QRectF& d = item.dst;
        glUniform4f(overlayBoxULoc, d.x(), d.y(), d.width(), d.height());
        glUniform4f(overlaySrcULoc, item.src.x(), item.src.y(), item.src.width(), item.src.height());
        glUniform1f(overlayRadiusULoc, item.radius);
        glUniform1f(overlayAlphaULoc, item.alpha);
        glUniform1f(overlayHoverULoc, item.hover);
        glUniform1f(overlayPressULoc, item.press);
        glUniform3f(overlayRippleULoc, item.ripple.x(), item.ripple.y(), item.rippleT);

        // Shadow and glow extend past the panel.
        glUniform1i(overlayModeULoc, 0);
        glUniform4f(overlayRectULoc, d.x() - pad, d.y() - pad, d.width() + 2 * pad, d.height() + 2 * pad);
        glDrawArrays(GL_TRIANGLES, 0, 2 * 3);

        glUniform1i(overlayModeULoc, 1);
        glUniform4f(overlayRectULoc, d.x(), d.y(), d.width(), d.height());
        glDrawArrays(GL_TRIANGLES, 0, 2 * 3);
    }

    if (frame.cursor)
    {
        const float size = std::max(28.f, logicalHeight * 0.045f);
        const QPointF c = frame.cursorPos;
        glUniform1i(overlayModeULoc, 3);
        glUniform4f(overlayBoxULoc, c.x() - size, c.y() - size, size * 2, size * 2);
        glUniform4f(overlayRectULoc, c.x() - size, c.y() - size, size * 2, size * 2);
        glUniform1f(overlayAlphaULoc, frame.cursorAlpha);
        glUniform1f(overlayPressULoc, frame.cursorPress);
        glDrawArrays(GL_TRIANGLES, 0, 2 * 3);
    }

    glDisable(GL_BLEND);
    const GLint filter = this->filter ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, filter);
    glUseProgram(0);
}

void ScreenPanelGL::capturePhoneFrame(GLuint sourceTexture, int sourceWidth, int sourceHeight)
{
    PhoneBridgeManager* bridge = emuInstance->getPhoneBridge();
    if (!bridge || !bridge->hasUsableClient() || bridge->testPatternEnabled()
        || mainWindow->getWindowID() != 0 || sourceTexture == 0)
    {
        // Reconnecting or leaving the test pattern must not publish a PBO
        // captured during the preceding phone session.
        phoneCapturePrimed = false;
        phoneFramePacer.reset();
        return;
    }

    const qint64 now = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (!phoneFramePacer.due(now)) return;

    GLint oldReadFramebuffer = 0, oldDrawFramebuffer = 0;
    GLint oldReadBuffer = 0, oldDrawBuffer = 0, oldPackBuffer = 0, oldPackAlignment = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &oldReadFramebuffer);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oldDrawFramebuffer);
    glGetIntegerv(GL_READ_BUFFER, &oldReadBuffer);
    glGetIntegerv(GL_DRAW_BUFFER, &oldDrawBuffer);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &oldPackBuffer);
    glGetIntegerv(GL_PACK_ALIGNMENT, &oldPackAlignment);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, phoneSourceFramebuffer);
    glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, sourceTexture, 0, 1);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, phoneCaptureFramebuffer);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);

    const int scale = std::max(1, sourceHeight / 192);
    const int nativeWidth = std::min(sourceWidth, 256 * scale);
    const int sourceX = std::max(0, (sourceWidth - nativeWidth) / 2);
    // The final-pass texture is already vertically arranged for OpenGL
    // readback. Reversing the destination here would double-flip it when the
    // PBO bytes are interpreted as a top-down QImage.
    glBlitFramebuffer(sourceX, 0, sourceX + nativeWidth, sourceHeight,
                      0, 0, 256, 192, GL_COLOR_BUFFER_BIT, GL_NEAREST);

    QImage frame(256, 192, QImage::Format_RGB32);
    bool haveFrame = false;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, phoneCaptureFramebuffer);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);

    if (bridge->settings().synchronousCapture)
    {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glReadPixels(0, 0, 256, 192, GL_BGRA, GL_UNSIGNED_BYTE, frame.bits());
        haveFrame = true;
    }
    else
    {
        const int writeIndex = phoneCapturePBOIndex;
        const int readIndex = writeIndex ^ 1;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, phoneCapturePBO[writeIndex]);
        glBufferData(GL_PIXEL_PACK_BUFFER, 256 * 192 * 4, nullptr, GL_STREAM_READ);
        glReadPixels(0, 0, 256, 192, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
        if (phoneCapturePrimed)
        {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, phoneCapturePBO[readIndex]);
            void* data = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, 256 * 192 * 4, GL_MAP_READ_BIT);
            if (data)
            {
                memcpy(frame.bits(), data, 256 * 192 * 4);
                glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
                haveFrame = true;
                phoneCaptureMapWarned = false;
            }
            else if (!phoneCaptureMapWarned)
            {
                bridge->reportCaptureDrop("Asynchronous PBO mapping failed; frame dropped (try synchronous diagnostic capture)");
                phoneCaptureMapWarned = true;
            }
        }
        phoneCapturePrimed = true;
        phoneCapturePBOIndex ^= 1;
    }

    glBindBuffer(GL_PIXEL_PACK_BUFFER, oldPackBuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, oldPackAlignment);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, oldReadFramebuffer);
    glReadBuffer(oldReadBuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, oldDrawFramebuffer);
    glDrawBuffer(oldDrawBuffer);

    if (haveFrame)
    {
        const qint64 captureEnd = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        bridge->submitFrame(frame, (captureEnd - now) / 1000000.0);
    }
}

qreal ScreenPanelGL::devicePixelRatioFromScreen() const
{
    const QScreen* screen_for_ratio = window()->windowHandle()->screen();
    if (!screen_for_ratio)
        screen_for_ratio = QGuiApplication::primaryScreen();

    return screen_for_ratio ? screen_for_ratio->devicePixelRatio() : static_cast<qreal>(1);
}

int ScreenPanelGL::scaledWindowWidth() const
{
  return std::max(static_cast<int>(std::ceil(static_cast<qreal>(width()) * devicePixelRatioFromScreen())), 1);
}

int ScreenPanelGL::scaledWindowHeight() const
{
  return std::max(static_cast<int>(std::ceil(static_cast<qreal>(height()) * devicePixelRatioFromScreen())), 1);
}

std::optional<WindowInfo> ScreenPanelGL::getWindowInfo()
{
    WindowInfo wi;

    // Windows and Apple are easy here since there's no display connection.
    #if defined(_WIN32)
    wi.type = WindowInfo::Type::Win32;
    wi.window_handle = reinterpret_cast<void*>(winId());
    #elif defined(__APPLE__)
    wi.type = WindowInfo::Type::MacOS;
    wi.window_handle = reinterpret_cast<void*>(winId());
    #else
    const QString platform_name = QGuiApplication::platformName();

    #if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (platform_name == QStringLiteral("xcb"))
    {
        wi.type = WindowInfo::Type::X11;
        const QX11Application* x11 = qApp->nativeInterface<QX11Application>();
        wi.display_connection = x11->display();
        wi.window_handle = reinterpret_cast<void*>(winId());
    }
    #if defined(WAYLAND_ENABLED)
    else if (platform_name == QStringLiteral("wayland"))
    {
        wi.type = WindowInfo::Type::Wayland;
        const QWaylandApplication* wl = qApp->nativeInterface<QWaylandApplication>();
        wi.display_connection = wl->display();
        wi.window_handle = reinterpret_cast<void*>(winId());
    }
    #endif
    #else
    QPlatformNativeInterface* pni = QGuiApplication::platformNativeInterface();
    if (platform_name == QStringLiteral("xcb"))
    {
        wi.type = WindowInfo::Type::X11;
        wi.display_connection = pni->nativeResourceForWindow("display", windowHandle());
        wi.window_handle = reinterpret_cast<void*>(winId());
    }
    else if (platform_name == QStringLiteral("wayland"))
    {
        wi.type = WindowInfo::Type::Wayland;
        QWindow* handle = windowHandle();
        if (handle == nullptr)
            return std::nullopt;

        wi.display_connection = pni->nativeResourceForWindow("display", handle);
        wi.window_handle = pni->nativeResourceForWindow("surface", handle);
    }
    #endif
    else
    {
        Platform::Log(Platform::LogLevel::Error, "Unknown PNI platform %s\n", platform_name.toStdString().c_str());
        return std::nullopt;
    }
    #endif

    wi.surface_width = static_cast<u32>(scaledWindowWidth());
    wi.surface_height = static_cast<u32>(scaledWindowHeight());
    wi.surface_scale = static_cast<float>(devicePixelRatioFromScreen());

    return wi;
}


QPaintEngine* ScreenPanelGL::paintEngine() const
{
  return nullptr;
}

void ScreenPanelGL::setupScreenLayout()
{
    ScreenPanel::setupScreenLayout();
    transferLayout();
}

void ScreenPanelGL::transferLayout()
{
    std::optional<WindowInfo> windowInfo = getWindowInfo();
    if (windowInfo.has_value())
    {
        screenSettingsLock.lock();

        if (lastScreenWidth != windowInfo->surface_width || lastScreenHeight != windowInfo->surface_height)
        {
            if (glContext)
                glContext->ResizeSurface(windowInfo->surface_width, windowInfo->surface_height);
            lastScreenWidth = windowInfo->surface_width;
            lastScreenHeight = windowInfo->surface_height;
        }

        this->windowInfo = *windowInfo;

        screenSettingsLock.unlock();
    }
}
