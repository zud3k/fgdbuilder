#include "WindowGeometry.h"
#include <QGuiApplication>
#include <QScreen>
#include <QWidget>

static const QSize FRAME_AND_GAP(40, 80);

static QScreen *homeScreen(const QWidget *window) {
    const QWidget *anchor = window->parentWidget() ? window->parentWidget()->window() : window;
    QScreen *screen = anchor->screen();
    return screen ? screen : QGuiApplication::primaryScreen();
}

static QSize limitFor(const QScreen *screen) {
    return screen->availableGeometry().size() - FRAME_AND_GAP;
}

void WindowGeometry::restore(QWidget *window, const QByteArray &saved, const QSize &preferred) {
    QScreen *home = homeScreen(window);
    window->resize(preferred.boundedTo(limitFor(home)));
    if (saved.isEmpty() || !window->restoreGeometry(saved)) return;
    if (window->isMaximized() || window->isFullScreen()) return;

    QScreen *screen = QGuiApplication::screenAt(window->geometry().center());
    const QSize limit = limitFor(screen ? screen : home);
    if (window->width() <= limit.width() && window->height() <= limit.height()) return;

    window->resize(preferred.boundedTo(limit));
    window->setAttribute(Qt::WA_Moved, false);
}
