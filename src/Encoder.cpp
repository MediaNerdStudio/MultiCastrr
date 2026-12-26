#include "Encoder.h"
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>
#include <QFile>
#include <memory>

Encoder::Encoder(const OutputConfig &config, QObject *parent) : QObject(parent), config_(config)
{
    retry_.setSingleShot(true);
    deadline_.setSingleShot(true);
    metadataTimer_.setSingleShot(true);
    metadataTimer_.setInterval(400);
    connect(&retry_, &QTimer::timeout, this, &Encoder::attempt);
    connect(&deadline_, &QTimer::timeout, this, [this] { fail("Connection or encoder timed out."); });
    connect(&metadataTimer_, &QTimer::timeout, this, &Encoder::updateMetadata);
    titleTimer_.setInterval(config_.metadataSeconds * 1000);
    connect(&titleTimer_, &QTimer::timeout, this, &Encoder::pollTitle);
}

Encoder::~Encoder() { wanted_ = false; stopTitlePolling(); cleanup(); }
void Encoder::setStatus(const QString &status) { status_ = status; emit changed(); }

void Encoder::start(double rate, int channels, const QString &ffmpeg)
{
    if (wanted_) return;
    auto error = validate(config_);
    if (!error.isEmpty() || rate <= 0 || ffmpeg.isEmpty()) {
        setStatus(error.isEmpty() ? "Input or FFmpeg unavailable" : error); return;
    }
    inputRate_ = rate; inputChannels_ = channels; ffmpeg_ = ffmpeg;
    wanted_ = true; sent_ = 0;
    if (config_.metadataMode != "Manual") { titleTimer_.start(); pollTitle(); }
    attempt();
}

void Encoder::cleanup()
{
    deadline_.stop();
    metadataTimer_.stop();
    streaming_ = false;
    if (socket_) {
        socket_->disconnect(this); socket_->abort(); socket_->deleteLater(); socket_ = nullptr;
    }
    if (process_) {
        process_->disconnect(this); process_->kill(); process_->waitForFinished(1500); process_->deleteLater(); process_ = nullptr;
    }
}

void Encoder::stop()
{
    wanted_ = false; retry_.stop(); stopTitlePolling(); cleanup(); setStatus("Disconnected");
}

void Encoder::fail(const QString &reason)
{
    cleanup();
    emit message(config_.name + ": " + reason);
    if (wanted_ && config_.reconnect) {
        setStatus(QString("Retry in %1 s — %2").arg(config_.reconnectSeconds).arg(reason));
        retry_.start(config_.reconnectSeconds * 1000);
    } else { wanted_ = false; stopTitlePolling(); setStatus(reason); }
}

void Encoder::attempt()
{
    cleanup();
    if (!wanted_) return;
    response_.clear(); diagnostic_.clear();
    setStatus("Connecting");
    socket_ = new QSslSocket(this);
    socket_->setReadBufferSize(32768);
    auto sendHeaders = [this] {
        setStatus("Authenticating");
        QUrl url; url.setPath(config_.mount);
        QString host = config_.host.contains(':') ? "[" + config_.host + "]" : config_.host;
        QByteArray auth = (config_.username + ":" + config_.password).toUtf8().toBase64();
        QByteArray request = "PUT " + url.path(QUrl::FullyEncoded).toUtf8() + " HTTP/1.1\r\nHost: " + host.toUtf8() + ":" + QByteArray::number(config_.port)
            + "\r\nAuthorization: Basic " + auth + "\r\nExpect: 100-continue\r\nConnection: close\r\nUser-Agent: MultiCastrr/0.1\r\nContent-Type: " + contentType(config_.codec).toLatin1()
            + "\r\nIce-Name: " + config_.stationName.toUtf8() + "\r\nIce-Description: " + config_.description.toUtf8()
            + "\r\nIce-Genre: " + config_.genre.toUtf8() + "\r\nIce-Url: " + config_.website.toUtf8()
            + "\r\nIce-Public: " + (config_.publicStream ? QByteArray("1") : QByteArray("0"))
            + "\r\nIce-Audio-Info: bitrate=" + QByteArray::number(config_.bitrate) + ";samplerate=" + QByteArray::number(config_.sampleRate)
            + ";channels=" + QByteArray::number(config_.channels) + "\r\n\r\n";
        socket_->write(request);
    };
    if (config_.tls) connect(socket_, &QSslSocket::encrypted, this, sendHeaders);
    else connect(socket_, &QAbstractSocket::connected, this, sendHeaders);
    connect(socket_, &QIODevice::readyRead, this, &Encoder::readResponse);
    connect(socket_, &QAbstractSocket::disconnected, this, [this] { fail("Icecast disconnected."); });
    connect(socket_, &QAbstractSocket::errorOccurred, this, [this](QAbstractSocket::SocketError code) {
        if (socket_ && socket_->bytesAvailable() && !streaming_) { readResponse(); if (!socket_) return; }
        fail(QString("Network connection failed (code %1; check host, port and TLS certificate).").arg(int(code)));
    });
    connect(socket_, &QIODevice::bytesWritten, this, [this](qint64 bytes) { sent_ += quint64(bytes); });
    deadline_.start(15000);
    if (config_.tls) socket_->connectToHostEncrypted(config_.host, quint16(config_.port));
    else socket_->connectToHost(config_.host, quint16(config_.port));
}

void Encoder::readResponse()
{
    if (streaming_) { socket_->readAll(); return; }
    response_ += socket_->readAll();
    if (response_.size() > 16384) { fail("Oversized Icecast response."); return; }
    int end = response_.indexOf("\r\n\r\n");
    if (end < 0) return;
    auto line = response_.left(response_.indexOf("\r\n"));
    auto parts = line.split(' ');
    int code = parts.size() > 1 ? parts[1].toInt() : 0;
    if (code != 100 && code != 200) { fail(QString("Icecast rejected source (HTTP %1). Check credentials and mount availability.").arg(code)); return; }
    response_.clear();
    deadline_.stop();
    launch();
}

void Encoder::launch()
{
    process_ = new QProcess(this);
    process_->setProgram(ffmpeg_);
    process_->setArguments(encodingArguments(config_, inputRate_, inputChannels_));
    connect(process_, &QProcess::started, this, [this] {
        streaming_ = true; elapsed_.start(); setStatus("Streaming");
        deadline_.start(15000);
        metadataTimer_.start();
    });
    connect(process_, &QProcess::readyReadStandardOutput, this, [this] {
        auto bytes = process_->readAllStandardOutput();
        if (!socket_ || socket_->bytesToWrite() + bytes.size() > 512 * 1024) { fail("Network cannot keep up; stream restarted to avoid stale audio."); return; }
        if (socket_->write(bytes) < 0) { fail("Unable to send encoded audio."); return; }
        deadline_.start(15000);
    });
    connect(process_, &QProcess::readyReadStandardError, this, [this] {
        diagnostic_ += process_->readAllStandardError();
        diagnostic_ = diagnostic_.right(2048);
    });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) { fail("FFmpeg process failed. Check executable and codec availability."); });
    connect(process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this](int code, QProcess::ExitStatus) {
        QString detail = QString::fromUtf8(diagnostic_).trimmed().left(400);
        if (!config_.password.isEmpty()) detail.replace(config_.password, "[redacted]");
        fail(QString("Encoder exited (%1). %2").arg(code).arg(detail));
    });
    deadline_.start(15000);
    process_->start();
}

void Encoder::feed(const QByteArray &pcm)
{
    if (!streaming_ || !process_) return;
    if (process_->bytesToWrite() + pcm.size() > 256 * 1024) { fail("Encoder cannot keep up with capture."); return; }
    process_->write(pcm);
}

void Encoder::setTitle(const QString &title)
{
    QString safe = title.left(1024);
    safe.remove('\r'); safe.remove('\n'); safe.remove(QChar(0));
    if (safe == config_.title) return;
    config_.title = safe;
    emit changed();
    if (streaming_) metadataTimer_.start();
}

void Encoder::stopTitlePolling()
{
    titleTimer_.stop();
    if (titleReply_) { titleReply_->disconnect(this); titleReply_->abort(); titleReply_->deleteLater(); titleReply_ = nullptr; }
}

void Encoder::pollTitle()
{
    if (!wanted_ || titleReply_) return;
    auto accept = [this](const QByteArray &bytes, bool ok) {
        if (!ok) {
            if (!titleError_) emit message(config_.name + ": could not read metadata source (UTF-8 text, at most 64 KiB).");
            titleError_ = true; return;
        }
        titleError_ = false;
        auto text = QString::fromUtf8(bytes);
        if (text.startsWith(QChar(0xfeff))) text.remove(0, 1);
        setTitle(text.section('\n', 0, 0).trimmed());
    };
    if (config_.metadataMode == "Text file") {
        QFile file(config_.metadataLocation);
        bool ok = file.open(QIODevice::ReadOnly) && file.size() <= 65536;
        accept(ok ? file.read(65536) : QByteArray{}, ok);
    } else if (config_.metadataMode == "HTTP text") {
        QNetworkRequest request{QUrl(config_.metadataLocation)};
        request.setTransferTimeout(5000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        auto *reply = network_.get(request); titleReply_ = reply;
        reply->setReadBufferSize(65537);
        auto bytes = std::make_shared<QByteArray>();
        connect(reply, &QIODevice::readyRead, this, [reply, bytes] {
            *bytes += reply->readAll();
            if (bytes->size() > 65536) reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, bytes, accept] {
            *bytes += reply->readAll();
            accept(*bytes, bytes->size() <= 65536 && reply->error() == QNetworkReply::NoError && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200);
            titleReply_ = nullptr; reply->deleteLater();
        });
    }
}

void Encoder::updateMetadata()
{
    if (!streaming_) return;
    QUrl url;
    url.setScheme(config_.tls ? "https" : "http"); url.setHost(config_.host); url.setPort(config_.port); url.setPath("/admin/metadata");
    QUrlQuery query;
    query.addQueryItem("mount", config_.mount); query.addQueryItem("mode", "updinfo"); query.addQueryItem("song", config_.title);
    url.setQuery(query);
    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Basic " + (config_.username + ":" + config_.password).toUtf8().toBase64());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(5000);
    auto *reply = network_.get(request);
    reply->setReadBufferSize(16384);
    connect(reply, &QIODevice::readyRead, reply, [reply] { reply->readAll(); });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (reply->error() != QNetworkReply::NoError || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
            emit message(config_.name + ": metadata update failed or is unsupported by the server for this format.");
        reply->deleteLater();
    });
}
