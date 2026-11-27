#pragma once

#include <QFrame>
#include <QString>

class QLabel;
class QVBoxLayout;
class QWidget;

namespace cpp_terminal::ui {

// Pannello vetro scuro traslucido con corner brackets luminosi stile HUD J.A.R.V.I.S.
class HudFrame final : public QFrame {
    Q_OBJECT

public:
    explicit HudFrame(const QString& title, QWidget* content, QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QLabel* title_label_ = nullptr;
    QVBoxLayout* layout_ = nullptr;
};

}  // namespace cpp_terminal::ui
