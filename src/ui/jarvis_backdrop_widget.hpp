#pragma once

#include "core/types.hpp"

#include <QElapsedTimer>
#include <QOpenGLWidget>
#include <QRectF>
#include <QTimer>

class QPainter;

namespace cpp_terminal::ui {

// Disegna lo sfondo olografico animato J.A.R.V.I.S. in qualunque area QPainter
void paint_jarvis_scene(
    QPainter& p,
    const QRectF& bounds,
    double time_sec,
    double hud_opacity,
    core::EngineStatus status,
    double pulse_intensity);

// Sfondo olografico animato J.A.R.V.I.S. (6 anelli concentrici + bagliore blu elettrico)
class JarvisBackdropWidget final : public QOpenGLWidget {
    Q_OBJECT

public:
    explicit JarvisBackdropWidget(QWidget* parent = nullptr);

    void set_target_fps(int fps);
    void set_hud_opacity(double opacity);
    void set_engine_status(core::EngineStatus status);
    void trigger_order_pulse();

protected:
    void initializeGL() override;
    void paintEvent(QPaintEvent* event) override;

private slots:
    void on_frame_tick();

private:
    QTimer frame_timer_;
    QElapsedTimer elapsed_;
    double time_sec_ = 0.0;
    double pulse_intensity_ = 0.0;
    double hud_opacity_ = 0.22;
    core::EngineStatus status_ = core::EngineStatus::Ready;
};

}  // namespace cpp_terminal::ui
