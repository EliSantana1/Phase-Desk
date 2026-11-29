#pragma once

#include <QObject>
#include <QPointer>
#include <QWindow>

// The scaling the system gives a window, in percent, kept current (QML: WindowScale).
//
// This is the screen's scaling as the system's display settings set it: on Wayland the window's
// fractional scale (the screen's own value is rounded up to a whole number there for older
// apps), on Windows the monitor's DPI scale. It changes when the window moves to another screen
// or the setting changes, and a window only learns its fractional scale once it is shown, so it
// is followed rather than read once.
class WindowScale : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QWindow* window READ window WRITE setWindow NOTIFY windowChanged)
    Q_PROPERTY(int percent READ percent NOTIFY percentChanged)

public:
    explicit WindowScale(QObject* parent = nullptr) : QObject(parent) {}

    QWindow* window() const { return m_Window; }
    void setWindow(QWindow* window);
    int percent() const { return m_Percent; }

signals:
    void windowChanged();
    void percentChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void update();

    QPointer<QWindow> m_Window;
    int m_Percent = 100;
};
