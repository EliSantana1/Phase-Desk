#include "windowscale.h"

#include <QEvent>

void WindowScale::setWindow(QWindow* window)
{
    if (m_Window == window) {
        return;
    }
    if (m_Window != nullptr) {
        m_Window->removeEventFilter(this);
        disconnect(m_Window, nullptr, this, nullptr);
    }
    m_Window = window;
    if (m_Window != nullptr) {
        m_Window->installEventFilter(this);
        connect(m_Window, &QWindow::screenChanged, this, &WindowScale::update);
    }
    emit windowChanged();
    update();
}

bool WindowScale::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_Window && (event->type() == QEvent::DevicePixelRatioChange ||
                                event->type() == QEvent::Expose)) {
        update();
    }
    return QObject::eventFilter(watched, event);
}

void WindowScale::update()
{
    const int percent = m_Window != nullptr ? qRound(m_Window->devicePixelRatio() * 100.0) : 100;
    if (percent != m_Percent) {
        m_Percent = percent;
        emit percentChanged();
    }
}
