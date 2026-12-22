#pragma once

#include "imaging/rgb_histogram.hpp"

#include <QWidget>

namespace afterimage::frontend {

    class PhotoHistogramView final : public QWidget {
    public:
        explicit PhotoHistogramView(QWidget* parent);

        void showHistogram(const imaging::RgbHistogram& histogram);
        [[nodiscard]] const imaging::RgbHistogram& histogram() const noexcept;

    protected:
        void paintEvent(QPaintEvent* event) override;

    private:
        imaging::RgbHistogram histogram_;
    };

} // namespace afterimage::frontend
