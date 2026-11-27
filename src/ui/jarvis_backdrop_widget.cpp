#include "ui/jarvis_backdrop_widget.hpp"

#include <QColor>
#include <QFont>
#include <QFontMetricsF>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QRadialGradient>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <vector>

namespace cpp_terminal::ui {

namespace {

struct PaletteColors {
    QColor core_glow;
    QColor primary;
    QColor secondary;
    QString status_label;
};

struct StarParticle {
    double angle_rad = 0.0;
    double radius_norm = 0.0;
    double speed_rad_s = 0.0;
    double size_px = 1.5;
    double alpha = 0.35;
};

const std::vector<StarParticle>& star_particles() {
    static const std::vector<StarParticle> kParticles = []() {
        std::vector<StarParticle> v;
        v.reserve(48);
        for (int i = 0; i < 48; ++i) {
            const double frac = static_cast<double>(i) / 48.0;
            StarParticle sp;
            sp.angle_rad = frac * 6.283185307179586;
            sp.radius_norm = 0.28 + 0.65 * std::fmod(frac * 7.13, 1.0);
            sp.speed_rad_s = (i % 2 == 0 ? 1.0 : -1.0) * (0.04 + 0.08 * std::fmod(frac * 3.7, 1.0));
            sp.size_px = 1.2 + 1.8 * std::fmod(frac * 5.3, 1.0);
            sp.alpha = 0.22 + 0.35 * std::fmod(frac * 2.9, 1.0);
            v.push_back(sp);
        }
        return v;
    }();
    return kParticles;
}

PaletteColors palette_for_status(core::EngineStatus status, double pulse) {
    switch (status) {
        case core::EngineStatus::OrderPulse:
            return {QColor(51, 246, 255), QColor(0, 229, 255), QColor(0, 150, 255), QStringLiteral("EXECUTION PULSE")};
        case core::EngineStatus::Degraded:
            return {QColor(255, 195, 40), QColor(255, 176, 0), QColor(180, 100, 0), QStringLiteral("BRIDGE DEGRADED")};
        case core::EngineStatus::KillSwitch:
            return {QColor(255, 70, 95), QColor(255, 34, 68), QColor(170, 10, 35), QStringLiteral("KILL SWITCH")};
        case core::EngineStatus::Booting:
        case core::EngineStatus::Ready:
        default: {
            const int boost = static_cast<int>(std::clamp(pulse, 0.0, 1.0) * 60.0);
            return {
                QColor(std::min(255, 25 + boost), std::min(255, 232 + boost / 3), 255),
                QColor(0, 200, 255),
                QColor(0, 136, 255),
                QStringLiteral("CORE READY")};
        }
    }
}

void draw_glow_arc(QPainter& p,
                   const QRectF& rect,
                   double start_deg,
                   double span_deg,
                   const QColor& color,
                   double core_width,
                   double alpha_scale) {
    const int start16 = static_cast<int>(std::lround(start_deg * 16.0));
    const int span16 = static_cast<int>(std::lround(span_deg * 16.0));

    QColor halo = color;
    halo.setAlphaF(std::clamp(0.24 * alpha_scale, 0.0, 1.0));
    p.setPen(QPen(halo, core_width + 5.0, Qt::SolidLine, Qt::FlatCap));
    p.drawArc(rect, start16, span16);

    QColor line = color;
    line.setAlphaF(std::clamp(0.88 * alpha_scale, 0.0, 1.0));
    p.setPen(QPen(line, core_width, Qt::SolidLine, Qt::FlatCap));
    p.drawArc(rect, start16, span16);
}

}  // namespace

void paint_jarvis_scene(
    QPainter& p,
    const QRectF& bounds,
    double time_sec,
    double hud_opacity,
    core::EngineStatus status,
    double pulse_intensity) {
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const double w = std::max(1.0, bounds.width());
    const double h = std::max(1.0, bounds.height());
    const QPointF center = bounds.center();
    const double min_dim = std::min(w, h);
    const double max_r = std::max(80.0, min_dim * 0.37);

    const auto pal = palette_for_status(status, pulse_intensity);

    // 1. Sfondo nero ossidiana con sfumatura radiale blu elettrico profondo
    QRadialGradient bg_grad(center, std::max(w, h) * 0.72);
    bg_grad.setColorAt(0.00, QColor(9, 34, 68));
    bg_grad.setColorAt(0.38, QColor(5, 16, 36));
    bg_grad.setColorAt(0.75, QColor(2, 7, 16));
    bg_grad.setColorAt(1.00, QColor(2, 4, 8));
    p.fillRect(bounds, bg_grad);

    // 2. Griglia tattica periferica leggera
    QColor grid_col(0, 155, 255, static_cast<int>(18.0 * (0.4 + hud_opacity * 0.6)));
    p.setPen(QPen(grid_col, 1.0));
    const double step = 48.0;
    for (double x = bounds.left() + std::fmod(center.x() - bounds.left(), step); x < bounds.right(); x += step) {
        p.drawLine(QPointF(x, bounds.top()), QPointF(x, bounds.bottom()));
    }
    for (double y = bounds.top() + std::fmod(center.y() - bounds.top(), step); y < bounds.bottom(); y += step) {
        p.drawLine(QPointF(bounds.left(), y), QPointF(bounds.right(), y));
    }

    // 3. Particelle orbitali blu elettrico/ciano
    p.setPen(Qt::NoPen);
    for (const auto& sp : star_particles()) {
        const double ang = sp.angle_rad + time_sec * sp.speed_rad_s;
        const double rad = max_r * sp.radius_norm * 1.45;
        const QPointF pt(center.x() + std::cos(ang) * rad, center.y() + std::sin(ang) * rad);
        QColor c = pal.primary;
        c.setAlphaF(std::clamp(sp.alpha * (0.35 + 0.65 * hud_opacity), 0.0, 1.0));
        p.setBrush(c);
        p.drawEllipse(pt, sp.size_px, sp.size_px);
    }

    const double hud_alpha = std::clamp(0.18 + hud_opacity * 0.82, 0.18, 1.0);

    // 4. Alone centrale pulsante del nucleo J.A.R.V.I.S.
    const double breath = 0.88 + 0.12 * std::sin(time_sec * 2.2) + 0.15 * pulse_intensity;
    QRadialGradient core_grad(center, max_r * 0.56 * breath);
    QColor c0 = pal.core_glow;
    c0.setAlphaF(std::clamp(0.45 * hud_alpha, 0.0, 1.0));
    QColor c1 = pal.secondary;
    c1.setAlphaF(std::clamp(0.16 * hud_alpha, 0.0, 1.0));
    core_grad.setColorAt(0.0, c0);
    core_grad.setColorAt(0.45, c1);
    core_grad.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.setBrush(core_grad);
    p.drawEllipse(center, max_r * 0.58 * breath, max_r * 0.58 * breath);

    // 5. Sei anelli concentrici animati
    {
        p.save();
        p.translate(center);
        p.rotate(time_sec * 4.5);
        const double r6 = max_r * 0.98;
        QColor base_col = pal.secondary;
        base_col.setAlphaF(0.32 * hud_alpha);
        p.setPen(QPen(base_col, 1.0));
        p.drawEllipse(QPointF(0.0, 0.0), r6, r6);

        for (int deg = 0; deg < 360; deg += 3) {
            const bool major = (deg % 30 == 0);
            const bool medium = (deg % 15 == 0);
            const double len = major ? 12.0 : (medium ? 7.0 : 4.0);
            const double rad = qDegreesToRadians(static_cast<double>(deg));
            const double cs = std::cos(rad);
            const double sn = std::sin(rad);
            QColor tick_col = major ? pal.primary : pal.secondary;
            tick_col.setAlphaF((major ? 0.85 : 0.40) * hud_alpha);
            p.setPen(QPen(tick_col, major ? 1.8 : 1.0));
            p.drawLine(QPointF(cs * (r6 - len), sn * (r6 - len)), QPointF(cs * r6, sn * r6));
        }
        p.restore();
    }

    {
        const double r5 = max_r * 0.84;
        const QRectF rect5(center.x() - r5, center.y() - r5, r5 * 2.0, r5 * 2.0);
        const double rot5 = -time_sec * 11.0;
        draw_glow_arc(p, rect5, rot5 + 15.0, 72.0, pal.secondary, 3.0, hud_alpha);
        draw_glow_arc(p, rect5, rot5 + 125.0, 55.0, pal.primary, 2.5, hud_alpha);
        draw_glow_arc(p, rect5, rot5 + 215.0, 80.0, pal.secondary, 3.0, hud_alpha);
        draw_glow_arc(p, rect5, rot5 + 320.0, 28.0, pal.core_glow, 2.2, hud_alpha);
    }

    {
        const double r4 = max_r * 0.71;
        const QRectF rect4(center.x() - r4, center.y() - r4, r4 * 2.0, r4 * 2.0);
        QColor dash_col = pal.primary;
        dash_col.setAlphaF(0.30 * hud_alpha);
        p.setPen(QPen(dash_col, 1.2, Qt::DashLine));
        p.drawEllipse(center, r4, r4);

        const double rot4 = time_sec * 18.0;
        for (int k = 0; k < 4; ++k) {
            draw_glow_arc(p, rect4, rot4 + static_cast<double>(k) * 90.0, 42.0, pal.primary, 2.2, hud_alpha);
        }
    }

    {
        const double r3 = max_r * 0.58;
        const QRectF rect3(center.x() - r3, center.y() - r3, r3 * 2.0, r3 * 2.0);
        const double rot3 = -time_sec * 26.0;
        for (int k = 0; k < 8; ++k) {
            draw_glow_arc(p, rect3, rot3 + static_cast<double>(k) * 45.0, 18.0, pal.secondary, 1.6, hud_alpha * 0.9);
        }
    }

    {
        const double r2 = max_r * 0.43;
        const QRectF rect2(center.x() - r2, center.y() - r2, r2 * 2.0, r2 * 2.0);
        const double rot2 = time_sec * 38.0;
        draw_glow_arc(p, rect2, rot2, 84.0, pal.core_glow, 3.2, hud_alpha);
        draw_glow_arc(p, rect2, rot2 + 120.0, 74.0, pal.primary, 2.8, hud_alpha);
        draw_glow_arc(p, rect2, rot2 + 240.0, 88.0, pal.secondary, 3.2, hud_alpha);
    }

    // 6. Anello interno + testo J.A.R.V.I.S. auto-adattato senza tagli sui bordi
    {
        const double r1 = max_r * 0.27;
        QColor ring1 = pal.core_glow;
        ring1.setAlphaF(0.75 * hud_alpha);
        p.setPen(QPen(ring1, 1.8));
        p.setBrush(QColor(2, 10, 22, static_cast<int>(150.0 * hud_alpha)));
        p.drawEllipse(center, r1, r1);

        const QString title_txt = QStringLiteral("J.A.R.V.I.S.");
        QFont title_font(QStringLiteral("Consolas"));
        title_font.setBold(true);
        double title_pt = std::max(7.5, max_r * 0.056);
        double spacing = std::max(0.6, max_r * 0.010);
        while (title_pt > 6.0) {
            title_font.setPointSizeF(title_pt);
            title_font.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
            if (QFontMetricsF(title_font).horizontalAdvance(title_txt) <= r1 * 1.64) {
                break;
            }
            title_pt -= 0.5;
            spacing = std::max(0.2, spacing * 0.85);
        }
        p.setFont(title_font);
        QColor text_col = pal.core_glow;
        text_col.setAlphaF(std::clamp(0.95 * hud_alpha, 0.0, 1.0));
        p.setPen(text_col);
        const QFontMetricsF tfm(title_font);
        p.drawText(
            QRectF(center.x() - r1 * 0.94, center.y() - tfm.height() * 0.90, r1 * 1.88, tfm.height() + 4.0),
            Qt::AlignCenter,
            title_txt);

        QFont sub_font(QStringLiteral("Consolas"));
        double sub_pt = std::max(5.5, max_r * 0.032);
        while (sub_pt > 5.0) {
            sub_font.setPointSizeF(sub_pt);
            if (QFontMetricsF(sub_font).horizontalAdvance(pal.status_label) <= r1 * 1.62) {
                break;
            }
            sub_pt -= 0.5;
        }
        p.setFont(sub_font);
        QColor sub_col = pal.primary;
        sub_col.setAlphaF(std::clamp(0.85 * hud_alpha, 0.0, 1.0));
        p.setPen(sub_col);
        const QFontMetricsF sfm(sub_font);
        p.drawText(
            QRectF(center.x() - r1 * 0.92, center.y() + 2.0, r1 * 1.84, sfm.height() + 4.0),
            Qt::AlignCenter,
            pal.status_label);
    }
}

JarvisBackdropWidget::JarvisBackdropWidget(QWidget* parent)
    : QOpenGLWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAutoFillBackground(false);

    elapsed_.start();
    connect(&frame_timer_, &QTimer::timeout, this, &JarvisBackdropWidget::on_frame_tick);
    set_target_fps(30);
}

void JarvisBackdropWidget::set_target_fps(int fps) {
    const int clamped = std::clamp(fps, 1, 120);
    const int interval_ms = std::max(8, 1000 / clamped);
    frame_timer_.start(interval_ms);
}

void JarvisBackdropWidget::set_hud_opacity(double opacity) {
    hud_opacity_ = std::clamp(opacity, 0.05, 1.0);
    update();
}

void JarvisBackdropWidget::set_engine_status(core::EngineStatus status) {
    if (status_ == status && status != core::EngineStatus::OrderPulse) {
        return;
    }
    status_ = status;
    if (status == core::EngineStatus::OrderPulse) {
        pulse_intensity_ = 1.0;
    }
    update();
}

void JarvisBackdropWidget::trigger_order_pulse() {
    pulse_intensity_ = 1.0;
    update();
}

void JarvisBackdropWidget::initializeGL() {
}

void JarvisBackdropWidget::on_frame_tick() {
    if (!isVisible()) {
        return;
    }
    const double now_sec = static_cast<double>(elapsed_.elapsed()) * 0.001;
    const double dt = std::clamp(now_sec - time_sec_, 0.0, 0.1);
    time_sec_ = now_sec;
    if (pulse_intensity_ > 0.0) {
        pulse_intensity_ = std::max(0.0, pulse_intensity_ - dt * 1.4);
    }
    update();
}

void JarvisBackdropWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    paint_jarvis_scene(
        p,
        QRectF(0.0, 0.0, static_cast<double>(width()), static_cast<double>(height())),
        time_sec_,
        hud_opacity_,
        status_,
        pulse_intensity_);
}

}  // namespace cpp_terminal::ui
