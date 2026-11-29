#include "inspector_pane.h"

#include <QHBoxLayout>
#include <QPalette>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>

void InspectorPane::setHeaderWidget(QWidget *widget)
{
    if (!m_headerLayout || !widget) {
        return;
    }

    widget->setParent(this);
    m_headerLayout->addWidget(widget, 0, Qt::AlignRight | Qt::AlignVCenter);
}

void InspectorPane::configureInspectorTabs()
{
    if (!m_inspectorTabs) {
        return;
    }

    auto *bar = m_inspectorTabs->tabBar();
    m_inspectorTabs->setTabPosition(QTabWidget::East);
    m_inspectorTabs->setDocumentMode(true);
    bar->setExpanding(false);
    bar->setUsesScrollButtons(true);
    bar->setIconSize(QSize(20, 20));
    bar->setDrawBase(false);

    struct TabSpec {
        const char* label;
        QStyle::StandardPixmap icon;
        const char* tooltip;
    };

    const TabSpec specs[] = {
#define JCUT_INSPECTOR_TAB(label, icon, tooltip) {label, QStyle::icon, tooltip},
#include "inspector_tab_catalog.inc"
#undef JCUT_INSPECTOR_TAB
    };

    for (const TabSpec& spec : specs) {
        const QString label = QString::fromUtf8(spec.label);
        const int index = [&]() {
            for (int i = 0; i < m_inspectorTabs->count(); ++i) {
                if (m_inspectorTabs->tabText(i) == label) {
                    return i;
                }
            }
            return -1;
        }();
        if (index < 0) {
            continue;
        }
        m_inspectorTabs->setTabIcon(index, style()->standardIcon(spec.icon));
        bar->setTabToolTip(index, QString::fromUtf8(spec.tooltip));
    }
    bar->setElideMode(Qt::ElideRight);
    QPalette palette = bar->palette();
    palette.setColor(QPalette::WindowText, Qt::white);
    palette.setColor(QPalette::ButtonText, Qt::white);
    palette.setColor(QPalette::Text, Qt::white);
    bar->setPalette(palette);

    bar->setStyleSheet(QStringLiteral(
        "QTabBar::tab {"
        " min-width: 36px;"
        " min-height: 34px;"
        " margin: 0;"
        " padding: 4px 6px;"
        " text-align: left;"
        " color: #ffffff;"
        " }"
        "QTabBar::tab:selected {"
        " background: #1f2a36;"
        " border: 1px solid #44556a;"
        " border-radius: 6px;"
        " color: #ffffff;"
        " }"
        "QTabBar::tab:hover {"
        " background: #233142;"
        " border: 1px solid #4a5c71;"
        " color: #ffffff;"
        " }"
        "QTabBar::tab:!selected {"
        " background: #121922;"
        " border: 1px solid #2e3b4a;"
        " border-radius: 6px;"
        " }"));
}
