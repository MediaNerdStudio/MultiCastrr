#include "Meter.h"
#include <QPainter>
#include <algorithm>

Meter::Meter(int channels, QWidget *parent) : QWidget(parent), channels_(channels)
{
    setMinimumSize(90, 230);
    setToolTip("Peak level in dBFS. Click to reset clip indicators.");
    clock_.start();
}

void Meter::levels(float left, float right)
{
    qint64 now = clock_.elapsed();
    float dt = std::min(0.25f, (now - last_) / 1000.f);
    last_ = now;
    float values[]{left, right};
    for (int c = 0; c < 2; ++c) {
        float value = std::clamp(values[c], -60.f, 0.f);
        db_[c] = std::max(value, db_[c] - 36 * dt);
        if (values[c] >= 0) clip_[c] = true;
        if (value >= peaks_[c]) { peaks_[c] = value; hold_[c] = now + 1500; }
        else if (now > hold_[c]) peaks_[c] = std::max(value, peaks_[c] - 20 * dt);
    }
    update();
}

void Meter::mousePressEvent(QMouseEvent *) { clip_[0] = clip_[1] = false; update(); }

void Meter::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor("#12161c"));
    int top = 22, bottom = height() - 24, h = bottom - top;
    auto y = [&](float db) { return bottom - int((std::clamp(db, -60.f, 0.f) + 60) / 60 * h); };
    QFont font = p.font(); font.setPixelSize(10); p.setFont(font);
    for (int c = 0; c < channels_; ++c) {
        int x = 14 + c * 21;
        p.fillRect(x, 5, 15, 8, clip_[c] ? QColor("#ff5364") : QColor("#343a44"));
        for (float db = -60; db < 0; db += 2) {
            QColor color = db >= -6 ? QColor("#f25160") : db >= -18 ? QColor("#e9c14d") : QColor("#44d991");
            if (db > db_[c]) color = color.darker(5);
            p.fillRect(x, y(db + 2) + 1, 15, std::max(1, y(db) - y(db + 2) - 2), color);
        }
        p.fillRect(x, y(peaks_[c]), 15, 2, QColor("#eef4ff"));
        p.setPen(QColor("#9ca9ba")); p.drawText(x, height() - 7, channels_ == 1 ? "M" : c == 0 ? "L" : "R");
    }
    p.setPen(QColor("#8692a3"));
    int scaleX = channels_ == 2 ? 57 : 37;
    for (int db : {0,-6,-12,-18,-24,-30,-40,-50,-60}) p.drawText(scaleX, y(float(db)) + 4, QString::number(db));
}
