#include "Config.h"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>
#include <cmath>
#include <windows.h>
#include <wincrypt.h>

static QByteArray protect(const QByteArray &data, bool decrypt, bool *ok)
{
    DATA_BLOB input{DWORD(data.size()), reinterpret_cast<BYTE *>(const_cast<char *>(data.data()))}, output{};
    *ok = decrypt ? CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)
                  : CryptProtectData(&input, L"MultiCastrr", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
    if (!*ok) return {};
    QByteArray result(reinterpret_cast<char *>(output.pbData), output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return result;
}

QString validate(const SourceConfig &s)
{
    if (s.id.isEmpty() || s.name.trimmed().isEmpty()) return "Source needs an ID and name.";
    if (s.api.isEmpty() || s.device.isEmpty()) return "Choose an audio API and input device.";
    if (s.firstChannel < 0 || (s.channels != 1 && s.channels != 2)) return "Invalid input channel routing.";
    if (!std::isfinite(s.gainDb) || s.gainDb < -60 || s.gainDb > 20) return "Gain must be between -60 and +20 dB.";
    return {};
}

QString validate(const OutputConfig &o)
{
    if (o.id.isEmpty() || o.name.trimmed().isEmpty() || o.sourceId.isEmpty()) return "Encoder needs a name and source.";
    if (o.host.trimmed().isEmpty() || o.host.contains("://") || o.host.contains('/') || o.host.contains('@') || o.host.contains(' ') || o.port < 1 || o.port > 65535)
        return "Enter a hostname (without a protocol or path) and valid port.";
    if (!o.mount.startsWith('/') || o.mount.size() < 2 || o.mount.contains('?') || o.mount.contains('#') || o.mount.contains(' ')) return "Mount must be a path such as /live.mp3, without spaces or query parameters.";
    if (o.username.isEmpty() || o.username.contains(':')) return "A valid Icecast source username is required.";
    for (const QString &value : {o.host, o.mount, o.username, o.password, o.stationName, o.description, o.genre, o.website, o.title})
        if (value.contains('\r') || value.contains('\n') || value.contains(QChar(0))) return "Fields cannot contain control characters.";
    if (!QStringList{"MP3", "AAC", "Vorbis", "Opus"}.contains(o.codec)) return "Unsupported codec.";
    if (o.channels != 1 && o.channels != 2) return "Choose mono or stereo.";
    if (!QList<int>{32000, 44100, 48000}.contains(o.sampleRate)) return "Unsupported output sample rate.";
    if (o.codec == "Opus" && o.sampleRate != 48000) return "Opus output uses 48000 Hz.";
    if (o.bitrate < 32 || o.bitrate > 320) return "Bitrate must be 32–320 kbps.";
    if (o.codec == "MP3" && !QList<int>{32,40,48,56,64,80,96,112,128,160,192,224,256,320}.contains(o.bitrate)) return "Select a standard MP3 bitrate.";
    if (o.reconnectSeconds < 1 || o.reconnectSeconds > 300) return "Reconnect delay must be 1–300 seconds.";
    if (!QStringList{"Manual", "Text file", "HTTP text"}.contains(o.metadataMode) || o.metadataSeconds < 2 || o.metadataSeconds > 300) return "Invalid metadata source or polling interval.";
    if (o.metadataMode != "Manual" && o.metadataLocation.trimmed().isEmpty()) return "Choose a metadata file or URL.";
    if (o.metadataMode == "HTTP text") {
        QUrl url(o.metadataLocation);
        if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https") || url.host().isEmpty() || !url.userInfo().isEmpty()) return "Metadata URL must use HTTP(S), without embedded credentials.";
    }
    return {};
}

bool saveConfig(const QString &path, const AppConfig &config, QString *error)
{
    QJsonArray sources, outputs;
    for (const auto &s : config.sources)
        sources.append(QJsonObject{{"id",s.id},{"name",s.name},{"api",s.api},{"device",s.device},{"firstChannel",s.firstChannel},{"channels",s.channels},{"gainDb",s.gainDb},{"muted",s.muted}});
    for (const auto &o : config.outputs) {
        bool ok = true;
        QByteArray secret = o.password.isEmpty() ? QByteArray{} : protect(o.password.toUtf8(), false, &ok);
        if (!ok) { *error = "Windows could not protect the encoder password."; return false; }
        outputs.append(QJsonObject{{"id",o.id},{"name",o.name},{"sourceId",o.sourceId},{"host",o.host},{"port",o.port},{"tls",o.tls},{"mount",o.mount},{"username",o.username},{"passwordDpapi",QString::fromLatin1(secret.toBase64())},{"codec",o.codec},{"bitrate",o.bitrate},{"sampleRate",o.sampleRate},{"channels",o.channels},{"reconnect",o.reconnect},{"reconnectSeconds",o.reconnectSeconds},{"stationName",o.stationName},{"description",o.description},{"genre",o.genre},{"website",o.website},{"title",o.title},{"public",o.publicStream},{"metadataMode",o.metadataMode},{"metadataLocation",o.metadataLocation},{"metadataSeconds",o.metadataSeconds}});
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(QJsonObject{{"version",1},{"ffmpeg",config.ffmpeg},{"sources",sources},{"outputs",outputs}}).toJson()) < 0 || !file.commit()) {
        *error = file.errorString(); return false;
    }
    return true;
}

bool loadConfig(const QString &path, AppConfig *config, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { *error = file.errorString(); return false; }
    if (file.size() > 4 * 1024 * 1024) { *error = "Configuration is too large."; return false; }
    QJsonParseError parse;
    auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
    auto root = doc.object();
    if (parse.error != QJsonParseError::NoError || !doc.isObject() || root["version"].toInt() != 1 || !root["sources"].isArray() || !root["outputs"].isArray()) {
        *error = "Invalid or unsupported MultiCastrr configuration."; return false;
    }
    AppConfig next;
    next.ffmpeg = root["ffmpeg"].toString();
    QSet<QString> ids;
    for (auto value : root["sources"].toArray()) {
        auto j = value.toObject(); SourceConfig s;
        s.id=j["id"].toString(); s.name=j["name"].toString(); s.api=j["api"].toString(); s.device=j["device"].toString();
        s.firstChannel=j["firstChannel"].toInt(-1); s.channels=j["channels"].toInt(); s.gainDb=j["gainDb"].toDouble(); s.muted=j["muted"].toBool();
        *error = validate(s);
        if (!error->isEmpty()) return false;
        if (ids.contains(s.id)) { *error="Duplicate source ID."; return false; }
        ids.insert(s.id); next.sources.append(s);
    }
    QSet<QString> outputIds;
    for (auto value : root["outputs"].toArray()) {
        auto j=value.toObject(); OutputConfig o;
        o.id=j["id"].toString(); o.name=j["name"].toString(); o.sourceId=j["sourceId"].toString(); o.host=j["host"].toString(); o.port=j["port"].toInt(); o.tls=j["tls"].toBool();
        o.mount=j["mount"].toString(); o.username=j["username"].toString();
        auto secret=QByteArray::fromBase64(j["passwordDpapi"].toString().toLatin1());
        bool ok=true;
        if (!secret.isEmpty()) o.password=QString::fromUtf8(protect(secret, true, &ok));
        if (!ok) { *error="Cannot decrypt a password. Open this configuration with the Windows account and machine that saved it."; return false; }
        o.codec=j["codec"].toString(); o.bitrate=j["bitrate"].toInt(); o.sampleRate=j["sampleRate"].toInt(); o.channels=j["channels"].toInt(); o.reconnect=j["reconnect"].toBool(); o.reconnectSeconds=j["reconnectSeconds"].toInt();
        o.stationName=j["stationName"].toString(); o.description=j["description"].toString(); o.genre=j["genre"].toString(); o.website=j["website"].toString(); o.title=j["title"].toString(); o.publicStream=j["public"].toBool();
        o.metadataMode=j["metadataMode"].toString("Manual"); o.metadataLocation=j["metadataLocation"].toString(); o.metadataSeconds=j["metadataSeconds"].toInt(5);
        *error=validate(o);
        if (!error->isEmpty()) return false;
        if (!ids.contains(o.sourceId) || outputIds.contains(o.id)) { *error="Missing source or duplicate encoder ID."; return false; }
        outputIds.insert(o.id); next.outputs.append(o);
    }
    *config=next;
    return true;
}

QString findFfmpeg(const QString &configured)
{
    if (!configured.isEmpty()) return QFileInfo(configured).isExecutable() ? configured : QString{};
    for (const QString &path : {QCoreApplication::applicationDirPath()+"/ffmpeg/ffmpeg.exe", QCoreApplication::applicationDirPath()+"/ffmpeg.exe", QStandardPaths::findExecutable("ffmpeg"), QString("C:/ffmpeg/bin/ffmpeg.exe")})
        if (!path.isEmpty() && QFileInfo(path).isExecutable()) return path;
    return {};
}

QString contentType(const QString &codec)
{
    if (codec == "MP3") return "audio/mpeg";
    if (codec == "AAC") return "audio/aac";
    return "application/ogg";
}

QStringList encodingArguments(const OutputConfig &o, double inputRate, int inputChannels)
{
    QString codec = o.codec=="MP3" ? "libmp3lame" : o.codec=="AAC" ? "aac" : o.codec=="Vorbis" ? "libvorbis" : "libopus";
    QString format = o.codec=="MP3" ? "mp3" : o.codec=="AAC" ? "adts" : "ogg";
    QStringList args{"-hide_banner","-loglevel","error","-f","f32le","-ar",QString::number(qRound(inputRate)),"-ac",QString::number(inputChannels),"-i","pipe:0","-vn","-c:a",codec,"-b:a",QString::number(o.bitrate)+"k","-ar",QString::number(o.sampleRate),"-ac",QString::number(o.channels)};
    if (o.codec=="MP3") args << "-write_xing" << "0" << "-id3v2_version" << "0";
    if (o.codec=="AAC") args << "-profile:a" << "aac_low";
    if (o.codec=="Opus" || o.codec=="Vorbis") args << "-page_duration" << "200000";
    args << "-metadata" << "title="+o.title << "-flush_packets" << "1" << "-f" << format << "pipe:1";
    return args;
}
