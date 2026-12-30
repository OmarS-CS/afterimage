#pragma once

#include <QApplication>

#include <functional>

class QPaintEvent;

namespace afterimage::frontend {
    // The test harness observes actual Qt paints after QWidget::paintEvent has
    // returned. It does not render on behalf of the view or replace its input.
    class StudyApplication final : public QApplication {
    public:
        using QApplication::QApplication;
        bool notify(QObject* receiver, QEvent* event) override;
        std::function<void(QObject*, QPaintEvent*)> painted;
    };

    int runProductionNativeStudy(StudyApplication&, const QStringList&);
}
