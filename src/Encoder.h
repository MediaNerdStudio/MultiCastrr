#pragma once
#include "Config.h"
#include <QObject>
#include <QProcess>
#include <QSslSocket>
#include <QTimer>
#include <QElapsedTimer>
#include <QNetworkAccessManager>

class Encoder : public QObject {
    Q_OBJECT
public:
    explicit Encoder(const OutputConfig &config, QObject *parent = nullptr);
    ~Encoder();
    const OutputConfig &config() const { return config_; }
    void start(double inputRate, int inputChannels, const QString &ffmpeg);
    void stop();
    void feed(const QByteArray &pcm);
    void setTitle(const QString &title);
    bool active() const { return wanted_; }
    bool live() const { return streaming_; }
    QString status() const { return status_; }
    quint64 sent() const { return sent_; }
    qint64 elapsedSeconds() const { return streaming_ ? elapsed_.elapsed() / 1000 : 0; }
signals:
    void changed();
    void message(const QString &text);
private:
    void attempt();
    void cleanup();
    void fail(const QString &reason);
    void setStatus(const QString &status);
    void readResponse();
    void launch();
    void updateMetadata();
    void pollTitle();
    void stopTitlePolling();
    OutputConfig config_;
    QSslSocket *socket_ = nullptr;
    QProcess *process_ = nullptr;
    QNetworkAccessManager network_;
    QTimer retry_, deadline_, metadataTimer_, titleTimer_;
    QNetworkReply *titleReply_ = nullptr;
    bool titleError_ = false;
    QElapsedTimer elapsed_;
    QByteArray response_, diagnostic_;
    QString status_ = "Disconnected", ffmpeg_;
    double inputRate_ = 0;
    int inputChannels_ = 2;
    bool wanted_ = false, streaming_ = false;
    quint64 sent_ = 0;
};
