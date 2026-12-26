#pragma once
#include <QJsonObject>
#include <QString>
#include <QVector>
#include <QUuid>

inline QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
struct SourceConfig {
    QString id = newId(), name = "Studio", api, device;
    int firstChannel = 0, channels = 2;
    double gainDb = 0;
    bool muted = false;
};
struct OutputConfig {
    QString id = newId(), name = "Icecast", sourceId;
    QString host = "localhost", mount = "/live.mp3", username = "source", password;
    int port = 8000;
    bool tls = false;
    QString codec = "MP3";
    int bitrate = 192, sampleRate = 48000, channels = 2;
    bool reconnect = true;
    int reconnectSeconds = 5;
    QString stationName = "MultiCastrr", description, genre, website, title;
    bool publicStream = false;
    QString metadataMode = "Manual", metadataLocation;
    int metadataSeconds = 5;
};
struct AppConfig {
    QVector<SourceConfig> sources;
    QVector<OutputConfig> outputs;
    QString ffmpeg;
};
QString validate(const SourceConfig &source);
QString validate(const OutputConfig &output);
bool saveConfig(const QString &path, const AppConfig &config, QString *error);
bool loadConfig(const QString &path, AppConfig *config, QString *error);
QString findFfmpeg(const QString &configured = {});
QStringList encodingArguments(const OutputConfig &config, double inputRate, int inputChannels);
QString contentType(const QString &codec);
