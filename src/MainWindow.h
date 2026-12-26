#pragma once
#include "Config.h"
#include <QMainWindow>
#include <QMap>
class AudioEngine;
class Encoder;
class Meter;
class QHBoxLayout;
class QTableWidget;
class QPlainTextEdit;
class QLabel;
class QPushButton;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow();
protected:
    void closeEvent(QCloseEvent *) override;
private:
    void rebuild();
    void editSource(int index = -1);
    void editOutput(int index = -1);
    void removeSource();
    void removeOutput();
    void duplicateOutput();
    void toggleMonitor();
    void connectOutput(int index);
    void disconnectAll();
    bool structuralEditAllowed();
    bool anyActive() const;
    bool confirmDiscard();
    bool save(bool choosePath = false);
    void open();
    void markDirty();
    void log(const QString &message);
    int selectedOutput() const;
    void refreshStatus();
    AppConfig config_;
    QString path_;
    bool dirty_ = false;
    AudioEngine *engine_;
    QMap<QString, Encoder *> encoders_;
    QMap<QString, Meter *> meters_;
    QHBoxLayout *strips_;
    QTableWidget *outputs_;
    QPlainTextEdit *log_;
    QLabel *summary_;
    QPushButton *monitor_;
};
