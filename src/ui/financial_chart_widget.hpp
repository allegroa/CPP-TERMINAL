#pragma once

#include "core/types.hpp"
#include "core/ui_snapshot.hpp"
#include "market/indicators.hpp"
#include "market/market_types.hpp"
#include "protocol/messages.hpp"

#include <QElapsedTimer>
#include <QOpenGLWidget>
#include <QPointF>
#include <QRectF>
#include <QTimer>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cpp_terminal::ui {

enum class ChartSubchartMode : std::uint8_t {
    Off = 0,
    Rsi14 = 1,
    Atr14 = 2
};

// Flag configurabili di visualizzazione indicatori sul grafico centrale
struct ChartIndicatorFlags {
    bool show_sma20 = false;
    bool show_ema20 = true;
    bool show_ema50 = true;
    bool show_bollinger = false;
    bool show_vwap = false;
    bool show_rsi = true;
    ChartSubchartMode subchart_mode = ChartSubchartMode::Rsi14;
};

// Anteprima grafica ordine trascinabile (Entry / SL / TP)
struct ChartOrderPreview {
    bool active = false;
    std::string side = "BUY";
    std::string type = "MARKET";
    double entry = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    double risk_pct = 0.5;
    double calc_volume = 0.0;
    double calc_risk_ccy = 0.0;
};

// Grafico candele OpenGL hardware-accelerated sopra nucleo J.A.R.V.I.S.
class FinancialChartWidget final : public QOpenGLWidget {
    Q_OBJECT

public:
    explicit FinancialChartWidget(QWidget* parent = nullptr);

    void set_target_fps(int fps);
    void set_hud_opacity(double opacity);
    void set_engine_status(core::EngineStatus status);
    void trigger_order_pulse();

    void set_chart_visible(bool visible);
    void set_indicator_flags(const ChartIndicatorFlags& flags);
    void reset_view();

    void set_order_preview(const ChartOrderPreview& preview);
    void clear_order_preview();
    [[nodiscard]] const ChartOrderPreview& order_preview() const noexcept { return order_preview_; }
    void set_open_positions_overlay(const std::vector<core::UiPositionRow>& positions);

    // Aggiorna la serie solo se effettivamente variata (ricalcolo incrementale indicatori)
    void set_series(
        const std::string& symbol,
        market::Timeframe tf,
        std::int32_t digits,
        double point,
        const std::vector<market::Bar>& bars,
        const std::optional<protocol::TickMsg>& latest_tick);

signals:
    void previewLevelsChanged(double entry, double sl, double tp);

protected:
    void initializeGL() override;
    void paintEvent(QPaintEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private slots:
    void on_frame_tick();

private:
    enum class DragLineTarget : std::uint8_t {
        None = 0,
        Entry = 1,
        Sl = 2,
        Tp = 3
    };

    void recompute_indicators();
    [[nodiscard]] bool series_matches(
        const std::string& symbol,
        market::Timeframe tf,
        const std::vector<market::Bar>& bars) const noexcept;
    void visible_range(int& first_idx, int& last_idx) const noexcept;
    [[nodiscard]] DragLineTarget hit_test_preview_line(double y) const noexcept;
    [[nodiscard]] double y_to_clamped_price(double y) const noexcept;

    // Stato sfondo J.A.R.V.I.S.
    QTimer frame_timer_;
    QElapsedTimer elapsed_;
    double time_sec_ = 0.0;
    double pulse_intensity_ = 0.0;
    double hud_opacity_ = 0.22;
    core::EngineStatus status_ = core::EngineStatus::Ready;
    bool chart_visible_ = true;

    // Dati mercato e cache indicatori C++
    std::string symbol_ = "USTEC";
    market::Timeframe tf_ = market::Timeframe::M1;
    std::int32_t digits_ = 2;
    double point_ = 0.01;
    std::vector<market::Bar> bars_;
    std::optional<protocol::TickMsg> latest_tick_;

    ChartIndicatorFlags ind_flags_{};
    std::vector<std::optional<double>> sma20_;
    std::vector<std::optional<double>> ema20_;
    std::vector<std::optional<double>> ema50_;
    std::vector<std::optional<market::BollingerValue>> bb_;
    std::vector<std::optional<double>> vwap_;
    std::vector<std::optional<double>> rsi_;
    std::vector<std::optional<double>> atr14_;

    // Overlay posizioni & Order-Entry visivo
    std::vector<core::UiPositionRow> open_positions_;
    ChartOrderPreview order_preview_{};
    QRectF last_price_rect_;
    double last_min_p_ = 0.0;
    double last_span_p_ = 1.0;
    DragLineTarget drag_line_ = DragLineTarget::None;

    // Stato viewport e interazione mouse (pan / zoom / crosshair)
    int view_count_ = 120;
    int view_right_idx_ = 0;
    bool auto_scroll_ = true;
    bool panning_ = false;
    double pan_start_x_ = 0.0;
    int pan_start_right_idx_ = 0;
    QPointF hover_pos_{-1.0, -1.0};
    bool hover_active_ = false;
};

}  // namespace cpp_terminal::ui
