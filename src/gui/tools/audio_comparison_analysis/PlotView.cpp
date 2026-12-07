#include "tools/audio_comparison_analysis/PlotView.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <QDialog>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace {

using Map = rtk::audio_comparison_analysis::Plots::Map;

// A colour scale by a few of its colours, the rest between them.
template <std::size_t N> QRgb colour(const std::array<std::array<int, 3>, N> &stops, double at) {
    at = std::clamp(at, 0.0, 1.0) * static_cast<double>(N - 1);
    const auto i = std::min(static_cast<std::size_t>(at), N - 2);
    const double part = at - static_cast<double>(i);
    const auto mix = [&](std::size_t c) {
        return static_cast<int>(std::lround(stops[i][c] + (stops[i + 1][c] - stops[i][c]) * part));
    };
    return qRgb(mix(0), mix(1), mix(2));
}
constexpr std::array<std::array<int, 3>, 9> kMagma = {{{0, 0, 4},
                                                       {28, 16, 68},
                                                       {79, 18, 123},
                                                       {129, 37, 129},
                                                       {181, 54, 122},
                                                       {229, 80, 100},
                                                       {251, 135, 97},
                                                       {254, 194, 135},
                                                       {252, 253, 191}}};
constexpr std::array<std::array<int, 3>, 5> kCoolWarm = {
    {{59, 76, 192}, {141, 176, 254}, {221, 221, 221}, {244, 152, 122}, {180, 4, 38}}};

QImage picture(const Plot &plot) {
    const Map &map = plot.map;
    if (map.rows == 0 || map.columns == 0) return {};
    QImage image(static_cast<int>(map.columns), static_cast<int>(map.rows), QImage::Format_RGB32);
    for (std::size_t row = 0; row < map.rows; row++) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(static_cast<int>(map.rows - 1 - row)));
        for (std::size_t c = 0; c < map.columns; c++) {
            const double value = static_cast<double>(map.values[row * map.columns + c]);
            line[c] =
                plot.kind == Plot::Kind::Mel ? colour(kMagma, (value + 80) / 80) : colour(kCoolWarm, (value + 6) / 12);
        }
    }
    return image;
}

// Round numbers from one end to the other, about as many as asked for.
std::vector<double> ticks(double low, double high, int about) {
    const double span = high - low;
    if (!(span > 0) || about < 1) return {};
    const double raw = span / about, power = std::pow(10.0, std::floor(std::log10(raw)));
    double step = power;
    for (const double m : {1.0, 2.0, 5.0, 10.0})
        if (m * power >= raw) {
            step = m * power;
            break;
        }
    std::vector<double> out;
    for (double at = std::ceil(low / step) * step; at <= high + step * 1e-6; at += step)
        out.push_back(std::fabs(at) < step * 1e-6 ? 0.0 : at);
    return out;
}

QString clock(double seconds, double span) {
    if (span < 10) return QString::number(seconds, 'f', 2) + QStringLiteral(" s");
    const int s = static_cast<int>(std::lround(seconds));
    return s >= 3600 ? QStringLiteral("%1:%2:%3")
                           .arg(s / 3600)
                           .arg(s / 60 % 60, 2, 10, QLatin1Char('0'))
                           .arg(s % 60, 2, 10, QLatin1Char('0'))
                     : QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}

double mel(double hz) { // Slaney's scale, which the rows of the spectrogram are even in
    const double f_sp = 200.0 / 3, log_from = 1000.0 / f_sp, step = std::log(6.4) / 27.0;
    return hz >= 1000.0 ? log_from + std::log(hz / 1000.0) / step : hz / f_sp;
}

void draw(QPainter &p, const QRect &area, const Plot &plot, const QImage &image, const QPalette &palette) {
    const QFontMetrics fm = p.fontMetrics();
    const bool overMap = plot.kind == Plot::Kind::Mel || plot.kind == Plot::Kind::Delta;
    const int left = fm.horizontalAdvance(QStringLiteral("-000.00")) + 12, bottom = fm.height() * 2 + 8,
              top = fm.height() + 10, right = overMap ? fm.horizontalAdvance(QStringLiteral("-80 dB")) + 34 : 16;
    const QRect box = area.adjusted(left, top, -right, -bottom);
    if (box.width() < 40 || box.height() < 30) return;
    const QColor ink = palette.color(QPalette::Text), faint = palette.color(QPalette::Mid);
    p.setPen(ink);
    p.drawText(QRect(box.left(), area.top(), box.width(), top), Qt::AlignCenter, plot.title);

    // what lies along the side
    double low = 0, high = 1;
    if (plot.kind == Plot::Kind::Spectrum || plot.kind == Plot::Kind::Wave) {
        double most = plot.kind == Plot::Kind::Spectrum ? 1.0 : 0.01;
        for (const float v : plot.values) most = std::max(most, std::fabs(static_cast<double>(v)));
        high = most * 1.08;
        low = -high;
    } else if (plot.kind == Plot::Kind::Bars) {
        double most = 0.001;
        for (const float v : plot.values) most = std::max(most, static_cast<double>(v));
        high = most * 1.08;
    }
    const auto y = [&](double value) { return box.bottom() - (value - low) / (high - low) * box.height(); };
    const auto x = [&](double at) { return box.left() + (at - plot.start) / (plot.end - plot.start) * box.width(); };
    if (overMap) {
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(box, image);
        const bool warped = plot.kind == Plot::Kind::Mel;
        const std::vector<double> marks = warped ? std::vector<double>{100, 500, 1000, 2000, 4000, 8000, 16000}
                                                 : ticks(0, plot.top, std::max(2, box.height() / 50));
        for (const double hz : marks) {
            if (hz > plot.top) continue;
            const double share = warped ? mel(hz) / mel(plot.top) : hz / plot.top;
            const int at = box.bottom() - static_cast<int>(share * box.height());
            p.drawLine(box.left() - 4, at, box.left(), at);
            p.drawText(QRect(area.left(), at - fm.height(), left - 8, 2 * fm.height()),
                       Qt::AlignRight | Qt::AlignVCenter,
                       hz >= 1000 ? QStringLiteral("%1 kHz").arg(hz / 1000) : QStringLiteral("%1 Hz").arg(hz));
        }
        // the colours' key
        const QRect key(box.right() + 10, box.top(), 12, box.height());
        for (int i = 0; i < key.height(); i++) {
            const double at = 1.0 - static_cast<double>(i) / key.height();
            p.fillRect(key.left(), key.top() + i, key.width(), 1,
                       QColor(warped ? colour(kMagma, at) : colour(kCoolWarm, at)));
        }
        p.drawText(key.right() + 4, key.top() + fm.ascent(), warped ? QStringLiteral("0 dB") : QStringLiteral("+6 dB"));
        if (!warped) p.drawText(key.right() + 4, key.center().y() + fm.ascent() / 2, QStringLiteral("0"));
        p.drawText(key.right() + 4, key.bottom(), warped ? QStringLiteral("-80 dB") : QStringLiteral("-6 dB"));
    } else {
        for (const double value : ticks(low, high, std::max(2, box.height() / 45))) {
            const int at = static_cast<int>(y(value));
            p.setPen(faint);
            p.drawLine(box.left(), at, box.right(), at);
            p.setPen(ink);
            p.drawText(QRect(area.left(), at - fm.height(), left - 8, 2 * fm.height()),
                       Qt::AlignRight | Qt::AlignVCenter,
                       plot.kind == Plot::Kind::Bars ? QStringLiteral("%1%").arg(value * 100, 0, 'g', 3)
                                                     : QString::number(value, 'g', 3));
        }
    }

    // what lies along the bottom
    p.setPen(ink);
    const double span = plot.end - plot.start;
    const bool isTime = plot.kind != Plot::Kind::Spectrum;
    // (round numbers of seconds are not round on a clock: whole minutes when there are enough of them)
    const double unit = isTime && span > 300 ? 60.0 : 1.0;
    for (const double tick : ticks(plot.start / unit, plot.end / unit, std::max(2, box.width() / 90))) {
        const double at = tick * unit;
        const int px = static_cast<int>(x(at));
        p.drawLine(px, box.bottom(), px, box.bottom() + 4);
        p.drawText(QRect(px - 60, box.bottom() + 5, 120, fm.height()), Qt::AlignCenter,
                   isTime ? clock(at, span) : QStringLiteral("%1").arg(at / 1000));
    }
    p.drawText(QRect(box.left(), area.bottom() - fm.height(), box.width(), fm.height()), Qt::AlignCenter,
               (isTime ? QStringLiteral("Time") : QStringLiteral("Frequency (kHz)")) +
                   (plot.yLabel.isEmpty() ? QString() : QStringLiteral("    |    ") + plot.yLabel));

    p.save();
    p.setClipRect(box);
    if (plot.kind == Plot::Kind::Bars) {
        // several bars to a point of the screen: the highest
        const auto n = static_cast<double>(plot.values.size());
        for (int px = 0; px < box.width(); px++) {
            const auto from = static_cast<std::size_t>(px * n / box.width()),
                       to = std::min(plot.values.size(),
                                     std::max(from + 1, static_cast<std::size_t>((px + 1) * n / box.width())));
            float most = 0;
            for (std::size_t i = from; i < to; i++) most = std::max(most, plot.values[i]);
            if (most > 0)
                p.fillRect(QRectF(box.left() + px, y(static_cast<double>(most)), 1,
                                  box.bottom() - y(static_cast<double>(most))),
                           QColor(0xd6, 0x27, 0x28));
        }
    } else if (!overMap && !plot.values.empty()) {
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath line;
        for (std::size_t i = 0; i < plot.values.size(); i++) {
            const QPointF at(box.left() + static_cast<double>(i) /
                                              static_cast<double>(std::max<std::size_t>(plot.values.size() - 1, 1)) *
                                              box.width(),
                             y(static_cast<double>(plot.values[i])));
            i == 0 ? line.moveTo(at) : line.lineTo(at);
        }
        p.setPen(QPen(QColor(0x3d, 0x8f, 0xd1), 1.2));
        p.drawPath(line);
    }
    p.restore();
    p.setPen(faint);
    p.drawRect(box);
}

// The picture in a window of its own: as large as the window, or larger by the buttons and Ctrl + wheel.
class PlotWindow : public QDialog {
  public:
    PlotWindow(std::shared_ptr<const Plot> plot, QWidget *parent) : QDialog(parent) {
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowFlag(Qt::Window, true);
        setWindowTitle(plot->title);
        auto *layout = new QVBoxLayout(this);
        auto *bar = new QHBoxLayout;
        const auto button = [&](const QString &text, const QString &tip, double factor) {
            auto *made = new QPushButton(text);
            made->setFixedWidth(60);
            made->setToolTip(tip);
            connect(made, &QPushButton::clicked, this, [this, factor] { zoom(factor); });
            bar->addWidget(made);
        };
        button(QStringLiteral("-"), QStringLiteral("Smaller"), 1 / 1.5);
        button(QStringLiteral("+"), QStringLiteral("Larger (or Ctrl + mouse wheel)"), 1.5);
        button(QStringLiteral("Fit"), QStringLiteral("As large as the window"), 0);
        bar->addStretch(1);
        layout->addLayout(bar);
        scroll_ = new QScrollArea;
        view_ = new PlotView;
        view_->setToolTip(plot->title);
        view_->show(std::move(plot));
        scroll_->setWidget(view_);
        layout->addWidget(scroll_, 1);
        resize(1300, 760);
    }

  protected:
    void resizeEvent(QResizeEvent *event) override {
        QDialog::resizeEvent(event);
        apply();
    }
    void showEvent(QShowEvent *event) override {
        QDialog::showEvent(event);
        apply();
    }
    void wheelEvent(QWheelEvent *event) override {
        if (!(event->modifiers() & Qt::ControlModifier)) return QDialog::wheelEvent(event);
        zoom(event->angleDelta().y() > 0 ? 1.2 : 1 / 1.2);
        event->accept();
    }

  private:
    void zoom(double factor) {
        scale_ = factor == 0 ? 1.0 : std::clamp(scale_ * factor, 1.0, 12.0);
        apply();
    }
    // wider than it is higher: it is time that there is too much of
    void apply() {
        const QSize room = scroll_->viewport()->size();
        view_->resize(static_cast<int>(room.width() * scale_), static_cast<int>(room.height() * std::sqrt(scale_)));
    }
    QScrollArea *scroll_ = nullptr;
    PlotView *view_ = nullptr;
    double scale_ = 1.0;
};

} // namespace

PlotView::PlotView(QWidget *parent) : QWidget(parent) {
    setMinimumSize(200, 160);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void PlotView::show(std::shared_ptr<const Plot> plot, const QString &otherwise) {
    plot_ = plot && plot->kind != Plot::Kind::None ? std::move(plot) : nullptr;
    otherwise_ = otherwise;
    picture_ = plot_ ? picture(*plot_) : QImage();
    setCursor(plot_ && !qobject_cast<QDialog *>(window()) ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void PlotView::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    if (plot_)
        draw(p, rect().adjusted(4, 4, -4, -4), *plot_, picture_, palette());
    else
        p.drawText(rect().adjusted(20, 20, -20, -20),
                   static_cast<int>(Qt::AlignCenter) | static_cast<int>(Qt::TextWordWrap), otherwise_);
}

void PlotView::mouseReleaseEvent(QMouseEvent *event) {
    if (plot_ && event->button() == Qt::LeftButton && !qobject_cast<QDialog *>(window()))
        (new PlotWindow(plot_, this))->QDialog::show();
    QWidget::mouseReleaseEvent(event);
}
