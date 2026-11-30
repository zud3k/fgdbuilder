#pragma once
#include <QByteArray>
#include <QSize>

class QWidget;

class WindowGeometry {
public:
    static void restore(QWidget *window, const QByteArray &saved, const QSize &preferred);
};
