// The pictures of Audio Comparison Analysis, drawn from what was measured at
// whatever size they are shown: a spectrogram, a difference over time, a
// spectrum's difference, bars over time, a stretch of waveform. A click opens
// the picture in a window of its own, where it can be made larger still.

#ifndef RTK_GUI_AUDIO_COMPARISON_PLOT_VIEW_H
#define RTK_GUI_AUDIO_COMPARISON_PLOT_VIEW_H

#include <functional>
#include <memory>
#include <vector>

#include <QString>
#include <QWidget>

#include "tools/audio_comparison_analysis/audio_comparison_analysis.h"

struct Plot {
    enum class Kind { None, Mel, Delta, Spectrum, Bars, Wave };
    Kind kind = Kind::None;
    QString title, yLabel;
    rtk::audio_comparison_analysis::Plots::Map map; // Mel, Delta
    std::vector<float> values;                      // Spectrum, Bars, Wave
    double start = 0, end = 0;                      // of what lies along the bottom: seconds, or Hz
    double top = 0;                                 // Mel, Delta: the highest frequency, in Hz
};

class PlotView : public QWidget {
  public:
    explicit PlotView(QWidget *parent = nullptr);

    // What to draw; nothing: the text instead.
    void show(std::shared_ptr<const Plot> plot, const QString &otherwise = QString());

    QSize sizeHint() const override { return {700, 320}; }

  protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

  private:
    std::shared_ptr<const Plot> plot_;
    QImage picture_; // of a map, a point a value
    QString otherwise_;
};

#endif
