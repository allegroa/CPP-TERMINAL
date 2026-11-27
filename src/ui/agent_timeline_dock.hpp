#pragma once

#include "core/ui_snapshot.hpp"
#include "ui/agent_timeline_widget.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QDockWidget>
#include <QLabel>
#include <QPushButton>

namespace cpp_terminal::ui {

/// Dock panel Qt 6.8.3 per l'orchestrazione e timeline multi-bot (UI-03 / ARC-02)
/// Integra controlli di zoom, live follow, filtri, ordinamento per efficienza,
/// barra di saturazione valuta G8 e badge per lo stato del cluster AI-Link e sentiment.
class AgentTimelineDock final : public QDockWidget {
    Q_OBJECT

public:
    explicit AgentTimelineDock(QWidget* parent = nullptr);
    ~AgentTimelineDock() override = default;

    /// Riceve snapshot a 20-30 Hz
    void update_snapshot(const core::UiSnapshot& snap, std::int64_t server_time_msc = 0);

    /// Accesso al widget timeline interno
    [[nodiscard]] AgentTimelineWidget* timeline_widget() const noexcept { return timeline_widget_; }

signals:
    void agent_inspected(int strategy_id, std::int64_t segment_id, const QString& symbol);
    void promote_to_live_requested(int strategy_id);
    void agent_action_requested(int strategy_id, const QString& action);
    void reconcile_lease_requested(int strategy_id);
    void close_position_requested(int strategy_id);
    void sentiment_toggle_requested(int strategy_id, bool enabled);

private slots:
    void on_filter_changed(int index);
    void on_sort_changed(int index);
    void on_group_changed(int index);
    void on_zoom_button_clicked(int id);
    void on_live_follow_toggled(bool checked);
    void show_context_menu(const QPoint& pos);

private:
    void setup_ui();
    void update_header(const core::UiSnapshot& snap);
    void update_ccy_bar(const core::UiSnapshot& snap);
    void update_badges(const core::UiSnapshot& snap);

    AgentTimelineWidget* timeline_widget_{nullptr};

    // Header Toolbar widgets
    QLabel*       pool_label_{nullptr};
    QLabel*       slot_label_{nullptr};
    QLabel*       capital_label_{nullptr};
    QLabel*       counters_label_{nullptr};
    QButtonGroup* zoom_group_{nullptr};
    QPushButton*  live_follow_btn_{nullptr};
    QComboBox*    filter_combo_{nullptr};
    QComboBox*    sort_combo_{nullptr};
    QComboBox*    group_combo_{nullptr};
    QLabel*       ai_node_badge_{nullptr};
    QLabel*       sentiment_badge_{nullptr};

    // G8 Exposure Bar
    QLabel*       ccy_exposure_label_{nullptr};
};

} // namespace cpp_terminal::ui
