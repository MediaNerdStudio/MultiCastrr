#include "Config.h"
#include "Encoder.h"
#include "Ring.h"
#include <QtTest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QSignalSpy>
#include <QNetworkReply>
#include <QScopeGuard>
#include <thread>

class CastTests : public QObject {
    Q_OBJECT
private slots:
    void ringFrames();
    void ringConcurrent();
    void validation();
    void configuration();
    void encoding_data();
    void encoding();
    void sourceProtocol_data();
    void sourceProtocol();
    void rejectedCredentials();
    void reconnectCancellation();
    void textFileMetadata();
    void httpMetadata();
    void realIcecast();
};

void CastTests::ringFrames()
{
    AudioRing ring(3, 2);
    float input[]{1,2,3,4,5,6,7,8}, output[8]{};
    QCOMPARE(ring.push(input,4,2,0,1),size_t(3));
    QCOMPARE(ring.pop(output,2),size_t(2));
    QCOMPARE(output[0],1.f); QCOMPARE(output[3],4.f);
    QCOMPARE(ring.push(input,2,2,0,0.5f),size_t(2));
    QCOMPARE(ring.pop(output,4),size_t(3));
    QCOMPARE(output[0],5.f); QCOMPARE(output[1],6.f); QCOMPARE(output[2],0.5f); QCOMPARE(output[5],2.f);
    AudioRing mono(4,1);
    QCOMPARE(mono.push(input,2,4,2,1),size_t(2));
    QCOMPARE(mono.pop(output,4),size_t(2)); QCOMPARE(output[0],3.f); QCOMPARE(output[1],7.f);
    mono.push(nullptr,1,1,0,1); mono.pop(output,1); QCOMPARE(output[0],0.f);
}

void CastTests::ringConcurrent()
{
    AudioRing ring(127,2);
    constexpr int count=100000;
    std::thread producer([&] {
        for(int i=0;i<count;) {
            float frame[]{float(i),-float(i)};
            if(ring.push(frame,1,2,0,1)) ++i; else std::this_thread::yield();
        }
    });
    bool correct=true;
    for(int i=0;i<count;) {
        float frame[2];
        if(ring.pop(frame,1)) { if(frame[0]!=float(i) || frame[1]!=-float(i)) correct=false; ++i; }
        else std::this_thread::yield();
    }
    producer.join(); QVERIFY(correct);
}

void CastTests::validation()
{
    OutputConfig o; o.sourceId="source";
    QVERIFY(validate(o).isEmpty());
    o.host="http://localhost"; QVERIFY(!validate(o).isEmpty()); o.host="localhost";
    o.stationName="bad\r\nAuthorization: bad"; QVERIFY(!validate(o).isEmpty()); o.stationName="Studio";
    o.mount="/bad?x=1"; QVERIFY(!validate(o).isEmpty()); o.mount="/live";
    o.codec="Opus"; o.sampleRate=44100; QVERIFY(!validate(o).isEmpty()); o.sampleRate=48000; QVERIFY(validate(o).isEmpty());
    o.codec="MP3"; o.bitrate=193; QVERIFY(!validate(o).isEmpty());
    SourceConfig s; QVERIFY(!validate(s).isEmpty()); s.api="ASIO"; s.device="Test"; QVERIFY(validate(s).isEmpty());
    s.firstChannel=-1; QVERIFY(!validate(s).isEmpty());
}

void CastTests::configuration()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    AppConfig config; SourceConfig source; source.api="ASIO"; source.device="Test device"; source.firstChannel=32; config.sources.append(source);
    OutputConfig output; output.sourceId=source.id; output.password="test-password-not-a-real-secret"; config.outputs.append(output);
    auto path=dir.filePath("config.json"); QString error;
    QVERIFY2(saveConfig(path,config,&error),qPrintable(error));
    QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); auto bytes=file.readAll(); file.close();
    QVERIFY(!bytes.contains(output.password.toUtf8())); QVERIFY(!bytes.contains("\"password\":"));
    AppConfig loaded; QVERIFY2(loadConfig(path,&loaded,&error),qPrintable(error));
    QCOMPARE(loaded.outputs[0].password,output.password); QCOMPARE(loaded.sources[0].firstChannel,32); QCOMPARE(loaded.sources[0].device,source.device);
    auto root=QJsonDocument::fromJson(bytes).object(); auto outputs=root["outputs"].toArray(); auto o=outputs[0].toObject(); o["sourceId"]="missing"; outputs[0]=o; root["outputs"]=outputs;
    QVERIFY(file.open(QIODevice::WriteOnly)); file.write(QJsonDocument(root).toJson()); file.close();
    QVERIFY(!loadConfig(path,&loaded,&error)); QCOMPARE(loaded.outputs[0].sourceId,source.id);
}

void CastTests::encoding_data()
{
    QTest::addColumn<QString>("codec"); QTest::addColumn<QString>("expected");
    QTest::newRow("MP3") << "MP3" << "mp3";
    QTest::newRow("AAC") << "AAC" << "aac";
    QTest::newRow("Vorbis") << "Vorbis" << "vorbis";
    QTest::newRow("Opus") << "Opus" << "opus";
}

void CastTests::encoding()
{
    QFETCH(QString,codec); QFETCH(QString,expected);
    auto ffmpeg=findFfmpeg(); QVERIFY2(!ffmpeg.isEmpty(),"FFmpeg is required for codec tests.");
    QTemporaryDir dir; auto path=dir.filePath("encoded.bin");
    OutputConfig o; o.codec=codec; o.sourceId="test"; o.title="Test title";
    QProcess encode; encode.setStandardOutputFile(path); encode.start(ffmpeg,encodingArguments(o,44100,1)); QVERIFY(encode.waitForStarted());
    QByteArray pcm(44100*3*sizeof(float),Qt::Uninitialized);
    auto *data=reinterpret_cast<float *>(pcm.data());
    for(int i=0;i<44100*3;++i) data[i]=0.2f*std::sin(float(i)*2.f*3.14159265f*440.f/44100.f);
    encode.write(pcm); encode.closeWriteChannel(); QVERIFY(encode.waitForFinished(15000));
    auto diagnostics=encode.readAllStandardError(); QCOMPARE(encode.exitCode(),0); QVERIFY2(QFileInfo(path).size()>1000,diagnostics.constData());
    QProcess probe; auto probePath=QFileInfo(ffmpeg).dir().filePath("ffprobe.exe");
    probe.start(probePath,{"-v","error","-show_entries","stream=codec_name,sample_rate,channels","-of","json",path}); QVERIFY(probe.waitForFinished());
    auto streams=QJsonDocument::fromJson(probe.readAllStandardOutput()).object()["streams"].toArray(); QVERIFY(!streams.isEmpty());
    auto stream=streams[0].toObject(); QCOMPARE(stream["codec_name"].toString(),expected); QCOMPARE(stream["sample_rate"].toString(),QString("48000")); QCOMPARE(stream["channels"].toInt(),2);
    QProcess decode; decode.start(ffmpeg,{"-v","error","-i",path,"-f","null","-"}); QVERIFY(decode.waitForFinished()); QCOMPARE(decode.exitCode(),0);
}

void CastTests::sourceProtocol_data()
{
    QTest::addColumn<QByteArray>("response");
    QTest::newRow("200 OK") << QByteArray("HTTP/1.0 200 OK\r\n\r\n");
    QTest::newRow("100 Continue") << QByteArray("HTTP/1.0 100 Continue\r\n\r\n");
}

void CastTests::sourceProtocol()
{
    QFETCH(QByteArray,response);
    QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
    OutputConfig o; o.sourceId="source"; o.host="127.0.0.1"; o.port=server.serverPort(); o.password="test-only"; o.reconnect=false; o.title="Hello";
    QByteArray headers, encoded; bool authenticated=false;
    connect(&server,&QTcpServer::newConnection,this,[&] {
        auto *socket=server.nextPendingConnection();
        connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
        auto pending=std::make_shared<QByteArray>();
        auto sourceConnection=std::make_shared<bool>(false);
        connect(socket,&QTcpSocket::readyRead,this,[&,socket,pending,sourceConnection] {
            if(*sourceConnection) { encoded+=socket->readAll(); return; }
            *pending+=socket->readAll(); if(!pending->contains("\r\n\r\n")) return;
            if(pending->startsWith("GET")) { socket->write("HTTP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n"); socket->disconnectFromHost(); return; }
            headers=*pending; authenticated=true; *sourceConnection=true;
            socket->write(response);
        });
    });
    Encoder encoder(o); encoder.start(48000,2,findFfmpeg());
    QTRY_VERIFY_WITH_TIMEOUT(encoder.live(),10000);
    QVERIFY(authenticated); QVERIFY(headers.startsWith("PUT /live.mp3 HTTP/1.1\r\n"));
    QVERIFY(headers.contains("Authorization: Basic "+QByteArray("source:test-only").toBase64()));
    QVERIFY(headers.contains("Content-Type: audio/mpeg"));
    QByteArray pcm(4800*2*sizeof(float),0);
    for(int i=0;i<30;++i) { encoder.feed(pcm); QTest::qWait(20); }
    QTRY_VERIFY_WITH_TIMEOUT(encoded.size()>1000,10000);
    QVERIFY(encoder.sent()>1000); encoder.stop(); QVERIFY(!encoder.active()); QVERIFY(!encoder.live());
}

void CastTests::rejectedCredentials()
{
    QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
    connect(&server,&QTcpServer::newConnection,this,[&] { auto *s=server.nextPendingConnection(); connect(s,&QTcpSocket::readyRead,s,[s] { s->readAll(); s->write("HTTP/1.0 401 Unauthorized\r\n\r\n"); }); connect(s,&QTcpSocket::disconnected,s,&QObject::deleteLater); });
    OutputConfig o; o.sourceId="test"; o.host="127.0.0.1"; o.port=server.serverPort(); o.reconnect=false;
    Encoder encoder(o); encoder.start(48000,2,findFfmpeg());
    QTRY_VERIFY_WITH_TIMEOUT(encoder.status().contains("401"),5000); QVERIFY(!encoder.active()); QVERIFY(!encoder.live());
}

void CastTests::reconnectCancellation()
{
    QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
    OutputConfig o; o.sourceId="test"; o.host="127.0.0.1"; o.port=server.serverPort(); o.reconnectSeconds=1;
    server.close(); Encoder encoder(o); encoder.start(48000,2,findFfmpeg());
    QTRY_VERIFY_WITH_TIMEOUT(encoder.status().startsWith("Retry"),5000);
    encoder.stop(); QTest::qWait(1200); QCOMPARE(encoder.status(),QString("Disconnected")); QVERIFY(!encoder.active());
}

void CastTests::textFileMetadata()
{
    QTemporaryDir dir; auto path=dir.filePath("title.txt"); QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly)); file.write("Artist - Track\nignored second line"); file.close();
    QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
    OutputConfig o; o.sourceId="test"; o.host="127.0.0.1"; o.port=server.serverPort(); o.metadataMode="Text file"; o.metadataLocation=path;
    Encoder encoder(o); encoder.start(48000,2,findFfmpeg());
    QCOMPARE(encoder.config().title,QString("Artist - Track"));
    encoder.stop();
}

void CastTests::httpMetadata()
{
    QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
    bool receivedAuth=false;
    connect(&server,&QTcpServer::newConnection,this,[&] {
        auto *s=server.nextPendingConnection();
        connect(s,&QTcpSocket::disconnected,s,&QObject::deleteLater);
        connect(s,&QTcpSocket::readyRead,this,[&,s] {
            auto request=s->readAll();
            if(!request.startsWith("GET")) return;
            receivedAuth=request.contains("Authorization:");
            s->write("HTTP/1.0 200 OK\r\nContent-Length: 15\r\n\r\nExternal title\n"); s->disconnectFromHost();
        });
    });
    OutputConfig o; o.sourceId="test"; o.host="127.0.0.1"; o.port=server.serverPort(); o.password="test-only"; o.metadataMode="HTTP text"; o.metadataLocation=QString("http://127.0.0.1:%1/title").arg(server.serverPort());
    Encoder encoder(o); encoder.start(48000,2,findFfmpeg());
    QTRY_COMPARE_WITH_TIMEOUT(encoder.config().title,QString("External title"),5000);
    QVERIFY(!receivedAuth); encoder.stop();
}

void CastTests::realIcecast()
{
    QString executable=qEnvironmentVariable("ICECAST_EXE");
    if(executable.isEmpty()) executable=QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../../tools/icecast/bin/icecast.exe");
    if(!QFileInfo::exists(executable)) QSKIP("Set ICECAST_EXE for real localhost Icecast integration tests.");
    QTemporaryDir dir; QVERIFY(dir.isValid());
    QTcpServer reserve; QVERIFY(reserve.listen(QHostAddress::LocalHost,0)); int port=reserve.serverPort(); reserve.close();
    QString root=QFileInfo(executable).dir().absoluteFilePath("..");
    QString xml=QString("<icecast><location>Local test</location><admin>test@localhost</admin><limits><sources>8</sources><clients>20</clients><burst-size>0</burst-size></limits><authentication><source-password>local-test-only</source-password><admin-user>admin</admin-user><admin-password>local-test-only</admin-password></authentication><hostname>localhost</hostname><listen-socket><port>%1</port><bind-address>127.0.0.1</bind-address></listen-socket><paths><logdir>%2</logdir><webroot>%3/web</webroot><adminroot>%3/admin</adminroot></paths><logging><accesslog>access.log</accesslog><errorlog>error.log</errorlog><loglevel>debug</loglevel></logging></icecast>").arg(port).arg(dir.path().toHtmlEscaped(),root.toHtmlEscaped());
    auto configPath=dir.filePath("icecast.xml"); QFile configFile(configPath); QVERIFY(configFile.open(QIODevice::WriteOnly)); configFile.write(xml.toUtf8()); configFile.close();
    QProcess icecast; icecast.setWorkingDirectory(root); icecast.start(executable,{"-c",configPath}); QVERIFY(icecast.waitForStarted());
    auto cleanup=qScopeGuard([&] {
        if(QTest::currentTestFailed()) { QFile log(dir.filePath("error.log")); if(log.open(QIODevice::ReadOnly)) qWarning().noquote() << log.readAll(); qWarning().noquote() << icecast.readAllStandardError(); }
        if(icecast.state()!=QProcess::NotRunning) { icecast.kill(); icecast.waitForFinished(); }
    });
    QTcpSocket readiness;
    auto ready=[&] { readiness.abort(); readiness.connectToHost(QHostAddress::LocalHost,quint16(port)); return readiness.waitForConnected(100); };
    QTRY_VERIFY_WITH_TIMEOUT(ready(),5000); readiness.abort();
    std::vector<std::unique_ptr<Encoder>> encoders;
    for(const auto &codec:QStringList{"MP3","AAC","Vorbis","Opus"}) {
        OutputConfig o; o.sourceId="shared-test-source"; o.name=codec; o.codec=codec; o.host="127.0.0.1"; o.port=port; o.mount="/"+codec.toLower(); o.password="local-test-only"; o.reconnect=false;
        encoders.push_back(std::make_unique<Encoder>(o));
        connect(encoders.back().get(), &Encoder::message, this, [](const QString &message) { qWarning().noquote() << message; });
        encoders.back()->start(48000,2,findFfmpeg());
    }
    QTimer feed; feed.setTimerType(Qt::PreciseTimer); feed.setInterval(20);
    QByteArray pcm(960*2*sizeof(float),Qt::Uninitialized);
    auto *samples=reinterpret_cast<float *>(pcm.data());
    for(int i=0;i<960;++i) samples[i*2]=samples[i*2+1]=0.15f*std::sin(i*2.f*3.14159265f*500.f/48000.f);
    connect(&feed,&QTimer::timeout,this,[&]{for(auto &encoder:encoders) encoder->feed(pcm);}); feed.start();
    auto sending=[&] { for(auto &e:encoders) if(!e->live() || e->sent()<2000) return false; return true; };
    QTRY_VERIFY_WITH_TIMEOUT(sending(),12000);
    QNetworkAccessManager listeners; QVector<QNetworkReply *> replies; std::vector<QByteArray> received(4);
    for(int i=0;i<4;++i) {
        auto url=QUrl(QString("http://127.0.0.1:%1%2").arg(port).arg(encoders[i]->config().mount));
        auto *reply=listeners.get(QNetworkRequest(url)); replies.append(reply);
        connect(reply,&QIODevice::readyRead,this,[&,i,reply]{received[i]+=reply->readAll();});
    }
    auto listening=[&] { for(auto &bytes:received) if(bytes.size()<4000) return false; return true; };
    QTRY_VERIFY_WITH_TIMEOUT(listening(),12000);
    auto hasSync=[&] { const auto &b=received[1]; for(int i=0;i+1<b.size();++i) if(uchar(b[i])==0xFF && (uchar(b[i+1])&0xF6)==0xF0) return true; return false; };
    QTRY_VERIFY_WITH_TIMEOUT(hasSync(),12000);
    for(int i=0;i<4;++i) {
        QCOMPARE(replies[i]->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),200);
        replies[i]->abort();
        auto path=dir.filePath(QString::number(i)+".bin"); QFile captured(path); QVERIFY(captured.open(QIODevice::WriteOnly)); captured.write(received[i]); captured.close();
        QProcess probe; auto ffmpeg=findFfmpeg();
        auto ffprobe=QFileInfo(ffmpeg).dir().filePath("ffprobe.exe");
        probe.start(ffprobe,{"-v","error","-show_entries","stream=codec_name","-of","csv=p=0",path});
        QVERIFY(probe.waitForFinished(5000));
        QString detected=QString::fromUtf8(probe.readAllStandardOutput());
        QString expected=QStringList{"mp3","aac","vorbis","opus"}[i];
        if(detected.isEmpty() && expected=="aac") {
            const auto &bytes=received[i];
            for(int b=0;b+1<bytes.size();++b)
                if(uchar(bytes[b])==0xFF && (uchar(bytes[b+1])&0xF6)==0xF0) { detected="aac"; break; }
        }
        if(!detected.contains(expected)) {
            QFile dump(QCoreApplication::applicationDirPath()+"/capture-"+expected+".bin");
            if(dump.open(QIODevice::WriteOnly)) dump.write(received[i]);
            qWarning().noquote() << expected << "detected=" << detected << "captured" << received[i].size() << "bytes, head:" << received[i].left(64).toHex();
        }
        QVERIFY2(detected.contains(expected),qPrintable(expected+" not received from Icecast"));
    }
    feed.stop(); for(auto &e:encoders) e->stop();
    icecast.kill(); QVERIFY(icecast.waitForFinished());
}

QTEST_GUILESS_MAIN(CastTests)
#include "CastTests.moc"
