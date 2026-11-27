#pragma once

#include "core/ui_snapshot.hpp"

#include <QColor>
#include <QElapsedTimer>
#include <QFont>
#include <QOpenGLWidget>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <vector>

namespace cpp_terminal::ui {

/// Widget grafico OpenGL accelerato per la Timeline Multi-Bot (UI-03 / ARC-02)
/// Visualizza corsie virtualizzate per 100+ bot, ordinate di default per Efficienza decrescente,
/// con segmenti P&L glow, linee di attesa, bande di sospensione e navigazione temporale.
class AgentTimelineWidget final : public QOpenGLWidget {
    Q_OBJECT

public:
    explicit AgentTimelineWidget(QWidget* parent = nullptr);
    ~AgentTimelineWidget() override = default;

    /// Riceve snapshot atomico a 20-30 Hz
    void update_snapshot(const core::UiSnapshot& snap, std::int64_t server_time_msc);

    /// Modalità ordinamento (Efficienza*, P&L, Simbolo, Stato, ID)
    void set_sort_mode(core::TimelineSortMode mode);
    [[nodiscard]] core::TimelineSortMode sort_mode() const noexcept { return sort_mode_; }

    /// Filtro visivo (Tutti, Live, Demo, Attivi)
    void set_filter_mode(core::TimelineFilterMode mode);
    [[nodiscard]] core::TimelineFilterMode filter_mode() const noexcept { return filter_mode_; }

    /// Raggruppamento (Nessuno*, Simbolo, Stato)
    void set_group_mode(core::TimelineGroupMode mode);
    [[nodiscard]] core::TimelineGroupMode group_mode() const noexcept { return group_mode_; }

    /// Finestra zoom in millisecondi (es. 15m, 1h, 4h, 12h, 24h, 7d)
    void set_zoom_window_ms(std::int64_t window_ms);
    [[nodiscard]] std::int64_t zoom_window_ms() const noexcept { return zoom_window_ms_; }

    /// Abilita o disabilita scorrimento automatico al tempo corrente
    void set_live_follow(bool follow);
    [[nodiscard]] bool live_follow() const noexcept { return live_follow_; }

    /// Imposta target refresh rate (default 25-30 Hz)
    void set_target_fps(int fps);

    /// Numero totale di righe visualizzate e altezza fissa
    [[nodiscard]] int total_rows() const noexcept { return static_cast<int>(sorted_rows_.size()); }
    [[nodiscard]] static constexpr int row_height() noexcept { return kRowHeight; }

    /// Accesso alle righe ordinate (per collaudi e ispezione)
    [[nodiscard]] const std::vector<core::UiAgentRow>& sorted_rows() const noexcept { return sorted_rows_; }

signals:
    void agent_inspected(int strategy_id, std::int64_t segment_id, const QString& symbol);
    void request_historical_data(std::int64_t from_msc, std::int64_t to_msc);

protected:
    void initializeGL() override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    void apply_sorting_and_filtering();
    void render_time_axis(QPainter& p, const QRect& timeline_rect);
    void render_left_column(QPainter& p, int first_row, int last_row, int scroll_y);
    void render_timeline(QPainter& p, int first_row, int last_row, int scroll_y, const QRect& timeline_rect);
    void render_right_column(QPainter& p, int first_row, int last_row, int scroll_y, const QRect& right_rect);

    [[nodiscard]] double time_to_x(std::int64_t ts, const QRect& timeline_rect) const noexcept;
    [[nodiscard]] std::int64_t x_to_time(double x, const QRect& timeline_rect) const noexcept;

    static constexpr int kLeftColWidth = 230;
    static constexpr int kRightColWidth = 125;
    static constexpr int kRowHeight = 22;
    static constexpr int kTimeAxisHeight = 20;

    core::TimelineSortMode   sort_mode_{core::TimelineSortMode::EfficiencyDesc};
    core::TimelineFilterMode filter_mode_{core::TimelineFilterMode::All};
    core::TimelineGroupMode  group_mode_{core::TimelineGroupMode::None};

    std::int64_t zoom_window_ms_{4 * 3600 * 1000}; // default 4h
    bool         live_follow_{true};
    std::int64_t current_server_time_msc_{0};
    std::uint64_t last_rank_epoch_{0u};
    bool         is_interacting_{false};

    std::vector<core::UiAgentRow>                    raw_rows_{};
    std::vector<core::UiAgentRow>                    sorted_rows_{};
    std::vector<bot26::scheduler::BotActivitySegment> segments_{};

    int          scroll_y_{0};
    QPoint       hover_pos_{-1, -1};
    int          hovered_row_{-1};
    std::int64_t hovered_segment_id_{-1};

    QTimer       frame_timer_{};
    QElapsedTimer elapsed_{};
};

} // namespace cpp_terminal::ui
