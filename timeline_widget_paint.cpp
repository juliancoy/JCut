#include "timeline_widget.h"
#include "timeline_renderer.h"

void TimelineWidget::paintEvent(QPaintEvent*) {
    if (!m_renderer) {
        return;
    }
    QPainter painter(this);
    m_renderer->paint(&painter);
}
