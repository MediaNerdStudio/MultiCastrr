#pragma once
#include <QWidget>
#include <QElapsedTimer>

class Meter : public QWidget {
public:
    explicit Meter(int channels, QWidget *parent = nullptr);
    void levels(float left, float right);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
private:
    int channels_;
    float db_[2]{-60,-60}, peaks_[2]{-60,-60};
    bool clip_[2]{};
    QElapsedTimer clock_;
    qint64 hold_[2]{}, last_ = 0;
};
