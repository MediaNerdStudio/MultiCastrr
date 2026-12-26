#pragma once
#include "Config.h"
#include "Ring.h"
#include <QObject>
#include <QTimer>
#include <QElapsedTimer>
#include <portaudio.h>
#include <pa_asio.h>
#include <memory>
#include <vector>

struct InputDevice { int index; QString api, name; int channels; };
class AudioEngine : public QObject {
    Q_OBJECT
public:
    explicit AudioEngine(QObject *parent = nullptr);
    ~AudioEngine();
    QVector<InputDevice> devices() const;
    bool start(const QVector<SourceConfig> &sources, QString *error);
    void stop();
    bool running() const { return !groups_.empty(); }
    double rate(const QString &id) const;
    void setGain(const QString &id, double db, bool muted);
signals:
    void audio(const QString &id, const QByteArray &pcm);
    void levels(const QString &id, float left, float right);
    void warning(const QString &message);
private:
    struct Source {
        SourceConfig config;
        AudioRing ring;
        std::atomic<float> gain;
        std::atomic<quint64> dropped{0};
        double rate = 0;
        QElapsedTimer lastAudio;
        bool stalled = false;
        explicit Source(const SourceConfig &s) : config(s), ring(262144, s.channels), gain(s.muted ? 0 : float(std::pow(10, s.gainDb / 20))) { lastAudio.start(); }
    };
    struct Group {
        PaStream *stream = nullptr;
        int channels = 0, base = 0, outputChannels = 0;
        std::vector<Source *> sources;
        std::vector<int> selectors;
        PaAsioStreamInfo asio{};
        std::atomic<quint64> overflows{0};
        ~Group();
    };
    static int callback(const void *, void *, unsigned long, const PaStreamCallbackTimeInfo *, PaStreamCallbackFlags, void *);
    bool open(Group &group, int device, QString *error);
    void pump();
    bool initialized_ = false;
    QString initError_;
    QTimer timer_;
    std::vector<std::unique_ptr<Source>> sources_;
    std::vector<std::unique_ptr<Group>> groups_;
};
